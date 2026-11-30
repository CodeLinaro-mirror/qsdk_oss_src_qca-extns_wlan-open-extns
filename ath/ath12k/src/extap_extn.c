// SPDX-License-Identifier: BSD-3-Clause-Clear
/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include <linux/if_bridge.h>
#include <linux/netdevice.h>
#include <linux/rcupdate.h>
#include <linux/skbuff.h>
#include <net/cfg80211.h>
#include <net/ndisc.h>

#include "../core.h"
#include "../debug.h"
#include "../dp_tx.h"
#include "../dp_peer.h"
#include "extap_db.h"
#include "extap_extn.h"

#ifdef CPTCFG_QCN_EXTN

/**
 * __extap_peer_flag_set() - set DP_PEER_FEATURE_EXTAP on a peer
 */
static void __extap_peer_flag_set(struct ath12k_dp_peer *peer, void *data)
{
	peer->dp_peer_flags |= DP_PEER_FEATURE_EXTAP;
}

/**
 * __extap_peer_flag_clear() - clear DP_PEER_FEATURE_EXTAP from a peer
 */
static void __extap_peer_flag_clear(struct ath12k_dp_peer *peer, void *data)
{
	peer->dp_peer_flags &= ~DP_PEER_FEATURE_EXTAP;
}

/**
 * extap_parse_ndisc() - Parse NDP options and dispatch handlers
 * @ee: per-VAP ExtAP context
 * @skb: inbound IPv6 frame
 * @nd_msg: Pointer to ND message (NS/NA)
 * @len: Total ICMP payload length
 */
int extap_parse_ndisc(struct extap_extn *ee, struct sk_buff *skb,
		const struct extap_ndisc_opts opts[])
{
	struct icmp6hdr *icmp6h = (struct icmp6hdr *)skb_transport_header(skb);
	u8 *tail = skb_tail_pointer(skb);
	struct nd_opt_hdr *noh;
	int next_opt = 0;
	size_t opt_off;
	u8 *p;

#define NDISC_OPT_SZ sizeof(struct nd_opt_hdr)

	/*
	 * NDP options start at a different offset for each message type.
	 * Using the NS/NA layout for an RA/RS/Redirect would parse the
	 * message body as options, so select the base offset by type.
	 */
	switch (icmp6h->icmp6_type) {
	case NDISC_ROUTER_SOLICITATION:
		opt_off = sizeof(struct rs_msg);
		break;
	case NDISC_ROUTER_ADVERTISEMENT:
		opt_off = sizeof(struct ra_msg);
		break;
	case NDISC_NEIGHBOUR_SOLICITATION:
	case NDISC_NEIGHBOUR_ADVERTISEMENT:
		opt_off = sizeof(struct nd_msg);
		break;
	case NDISC_REDIRECT:
		opt_off = sizeof(struct rd_msg);
		break;
	default:
		return 0;
	}

	for (p = (u8 *)icmp6h + opt_off; (p + NDISC_OPT_SZ) < tail; p += next_opt) {
		int (*proc)(struct extap_extn *, struct sk_buff *, void *);
		int err = 0;
		int type;

		/* The next offset should be non-zero */
		noh = (struct nd_opt_hdr *)p;
		next_opt = noh->nd_opt_len << 3; /* Bytes */
		if (!next_opt)
			break;

		/* Check if the next_opt is within the range */
		if ((p + next_opt) > tail)
			break;

		/* Skip unhandled types */
		type = noh->nd_opt_type;
		if (type >= __ND_OPT_ARRAY_MAX)
			continue;

		/*
		 * Search if the option has process function
		 */
		proc = opts[type].proc;
		if (!proc)
			continue;

		/*
		 * Call the process handler, break if the function
		 * returns an error
		 */
		err = proc(ee, skb, noh);
		if (err < 0)
			return err;

	}

	return 0;
}

/**
 * extap_learn() - add an IP->MAC mapping to the per-VAP table
 * @ee:       per-VAP ExtAP context
 * @k:        lookup key carrying the client IP and MAC address
 *
 * Skips the VAP's own MAC to avoid learning it. Stats are incremented
 * by mac_db_entry_add() in extap_db.c.
 *
 * Return: 0 on success (entry added or already exists), -ENODATA if skipped,
 *         -ENOMEM if table full
 */
int extap_learn(struct extap_extn *ee, struct mac_hash_key *k)
{
	int ret;
	u8 skip_learn = 0;

	skip_learn += ether_addr_equal(k->mac_addr, ee->my_mac);
	skip_learn += is_zero_ether_addr(k->mac_addr);
	skip_learn += is_multicast_ether_addr(k->mac_addr);
	if (skip_learn)
		return -ENODATA;

	ret = mac_db_entry_add(extap_get_db(ee), k->mac_addr, k);

	/* -EEXIST means already learned — not an error for TX */
	return (ret == -EEXIST) ? 0 : ret;
}

int extap_xlate_dmac(struct extap_extn *ee, struct sk_buff *skb)
{
	struct iphdr *iph = ip_hdr(skb);
	struct mac_db_entry *me;
	struct mac_hash_key k;

	/* Caller must hold rcu_read_lock_bh() */
	RCU_LOCKDEP_WARN(!rcu_read_lock_bh_held(),
			 "extap_xlate_dmac called without rcu_read_lock_bh");

	switch (iph->version) {
	case 4:
		mac_hash_v4_keygen(skb, &k, true);
		break;
	case 6:
		mac_hash_v6_keygen(skb, &k, true);
		break;
	default:
		return -EINVAL;
	}

	me = mac_db_entry_get(extap_get_db(ee), &k);
	if (!me) {
		atomic_inc(&ee->stats.rx_misses);
		return -ENOENT;
	}

	ether_addr_copy(eth_hdr(skb)->h_dest, me->mac_addr);
	mac_db_entry_deref(me);

	return 0;
}

/**
 * extap_fdb_event() - bridge FDB delete notifier callback
 * @nb:     notifier block embedded in struct extap_extn
 * @event:  BR_FDB_EVENT_ADD or BR_FDB_EVENT_DEL
 * @ptr:    pointer to struct br_fdb_event
 *
 * Called when the bridge ages out a client MAC. Evicts the corresponding
 * IP->MAC entry from the per-VAP table so stale rewrites are not made for
 * a client that is no longer reachable.
 *
 * Return: NOTIFY_OK if the event was handled, NOTIFY_DONE otherwise.
 */
static int extap_fdb_event(struct notifier_block *nb, unsigned long event,
			   void *ptr)
{
	struct extap_extn *ee = container_of(nb, struct extap_extn, fdb_nb);
	const struct br_fdb_event *info = ptr;
	struct mac_db *db;
	u8 skip_mac = 0;

	if (event != BR_FDB_EVENT_DEL)
		return NOTIFY_DONE;

	/* Skip infrastructure MACs: multicast, broadcast, locally-administered */
	skip_mac += is_multicast_ether_addr(info->addr);
	skip_mac += is_zero_ether_addr(info->addr);
	if (skip_mac)
		return NOTIFY_DONE;

	rcu_read_lock();
	db = rcu_dereference(ee->db);
	if (db)
		mac_db_entry_del(db, (u8 *)info->addr);
	rcu_read_unlock();

	return NOTIFY_OK;
}

/**
 * ath12k_vif_has_extap() - check if ExtAP is enabled for a VAP
 * @ahvif: ath12k VIF context
 *
 * Return: true if ExtAP is enabled for this VAP, false otherwise
 */
bool ath12k_vif_has_extap(struct ath12k_vif *ahvif)
{
	struct extap_extn *ee = &ahvif->dp_vif.dp_extn.extap;

	return ee->enabled;
}
EXPORT_SYMBOL(ath12k_vif_has_extap);

/**
 * ath12k_extap_deinit() - tear down ExtAP for a STA VAP
 * @ahvif: ath12k VIF context
 */
void ath12k_extap_deinit(struct ath12k_vif *ahvif)
{
	struct ath12k_dp_vif_extn *dp_extn = &ahvif->dp_vif.dp_extn;
	struct extap_extn *ee = &dp_extn->extap;
	struct mac_db *db;

	db = mac_db_ref(rcu_dereference_protected(ee->db, true));
	if (!db)
		return;

	/* Unregister bridge FDB notifier */
	br_fdb_unregister_notify(&ee->fdb_nb);

	/* Mark ExtAP as disabled for this VAP before cleanup */
	ee->enabled = false;

	ahvif->dp_vif.dp_features &= ~DP_FEATURE_EXTAP;

	/* Clear the peer flag so the RX fast-path no longer calls extap_rx */
	ath12k_dp_peer_iterate_by_vif(&ahvif->ah->dp_hw, ahvif->vif,
				      __extap_peer_flag_clear, NULL);

	/* Clear pointers to prevent new operations */
	RCU_INIT_POINTER(ee->db, NULL);

	/* Wait for RCU readers to finish before flushing entries */
	synchronize_rcu();

	/* Flush all entries */
	mac_db_entry_flush(db);

	mac_db_deref(db);
}
EXPORT_SYMBOL(ath12k_extap_deinit);

/**
 * ath12k_extap_init() - initialise ExtAP for a STA VAP
 * @ahvif: ath12k VIF context
 * @max_clients: IP-MAC table capacity; 0 selects the default
 *
 * Return: 0 on success, negative error code on failure
 */
int ath12k_extap_init(struct ath12k_vif *ahvif, u16 max_clients)
{
	struct ath12k_dp_vif_extn *dp_extn = &ahvif->dp_vif.dp_extn;
	struct extap_extn *ee = &dp_extn->extap;
	struct mac_db *db;

	/* Existing context: refresh stale state */
	db = rcu_dereference_protected(ee->db, true);
	if (db) {
		mac_db_entry_flush(db);
		goto setup;
	}

	db = mac_db_alloc_ref(max_clients);
	if (!db)
		return -ENOMEM;

	/*
	 * Register for bridge notification events for the VAP
	 */
	ee->fdb_nb.notifier_call = extap_fdb_event;
	br_fdb_register_notify(&ee->fdb_nb);

	/* Reset stats for this init cycle */
	memset(&ee->stats, 0, sizeof(ee->stats));

	ee->ab = ath12k_ah_to_ar(ahvif->ah, 0)->ab;

	rcu_assign_pointer(ee->db, db);

setup:
	ether_addr_copy(ee->my_mac, ahvif->vif->addr);

	ahvif->dp_vif.dp_features |= DP_FEATURE_EXTAP;

	/* Mark ExtAP as enabled for this VAP after all initialization is complete */
	ee->enabled = true;

	/* Stamp the flag on any peers that were created before extap_init was called */
	ath12k_dp_peer_iterate_by_vif(&ahvif->ah->dp_hw, ahvif->vif,
				      __extap_peer_flag_set, NULL);

	return 0;
}
EXPORT_SYMBOL(ath12k_extap_init);

/**
 * ath12k_extap_info_dump() - print the IP->MAC table to dmesg
 * @ahvif: ath12k VIF context
 *
 * Iterates every active entry in the per-VAP MAC database and prints
 * the IP address, MAC address, entry type (Unicast/Multicast) and the
 * number of successful DMAC rewrites for each entry.
 */
void ath12k_extap_info_dump(struct ath12k_vif *ahvif)
{
	struct extap_extn *ee = &ahvif->dp_vif.dp_extn.extap;
	DECLARE_BITMAP(snapshot, MAC_DB_ENTRIES);
	struct mac_db *db;
	unsigned long bit;

	rcu_read_lock();
	db = rcu_dereference(ee->db);
	if (!db) {
		rcu_read_unlock();
		pr_info("EXTAP Info Dump: ExtAP not active on %pM\n",
				ahvif->vif->addr);
		return;
	}

	pr_info("EXTAP Info Dump: %pM\n", ahvif->vif->addr);
	pr_info("%-45s %-24s %s\n", "IP Address", "MAC Address", "Hits");

	/* Snapshot bitmap under the db lock to get a consistent view */
	spin_lock_bh(&db->lock);
	bitmap_copy(snapshot, db->data_bmap, MAC_DB_ENTRIES);
	spin_unlock_bh(&db->lock);

	for_each_set_bit(bit, snapshot, db->max_entries) {
		struct mac_db_entry *me = mac_db_entry_ref(db, (u16)bit);

		if (!me)
			continue;

		if (me->key.is_v6)
			pr_info("%-45pI6 %-24pM %lld\n",
					&me->key.ip.v6, me->mac_addr,
					atomic64_read(&me->hits));
		else
			pr_info("%-45pI4 %-24pM %lld\n",
					&me->key.ip.v4, me->mac_addr,
					atomic64_read(&me->hits));

		mac_db_entry_deref(me);
	}

	pr_info("Total RX Hits: %lld\n", atomic64_read(&db->stats.matched));

	rcu_read_unlock();
}
EXPORT_SYMBOL(ath12k_extap_info_dump);

/**
 * ath12k_extap_stats_dump() - print aggregate ExtAP counters to dmesg
 * @ahvif: ath12k VIF context
 */
void ath12k_extap_stats_dump(struct ath12k_vif *ahvif)
{
	struct extap_extn *ee = &ahvif->dp_vif.dp_extn.extap;
	struct extap_stats *s = &ee->stats;
	struct mac_db *db;

	pr_info("EXTAP Stats: %pM\n", ahvif->vif->addr);
	pr_info("TX Packets :           %d\n", atomic_read(&s->tx_pkts));
	pr_info("TX Converted :         %d\n", atomic_read(&s->tx_conv));
	pr_info("Tx DB learn errors :   %d\n", atomic_read(&s->tx_learn_error));
	pr_info("RX Packets :           %d\n", atomic_read(&s->rx_pkts));
	pr_info("RX Converted :         %d\n", atomic_read(&s->rx_conv));
	pr_info("Rx DB Lookup Miss :    %d\n", atomic_read(&s->rx_misses));
	pr_info("Unhandled protocol :   %d\n", atomic_read(&s->rx_unhandled));

	rcu_read_lock_bh();
	db = extap_get_db(ee);
	if (db) {
		pr_info("DB Entries Created :   %lld\n",
			atomic64_read(&db->stats.created));
		pr_info("DB Entries Deleted :   %lld\n",
			atomic64_read(&db->stats.deleted));
		pr_info("DB Add Failures :      %lld\n",
			atomic64_read(&db->stats.failed));
	}
	rcu_read_unlock_bh();
}
EXPORT_SYMBOL(ath12k_extap_stats_dump);

#endif /* CPTCFG_QCN_EXTN */
