/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#ifndef __ATH12K_WIFI8_EXTNS_DP_IPA_H__
#define __ATH12K_WIFI8_EXTNS_DP_IPA_H__

#include "../../../core.h"
#include "../../dp.h"
#include "../../hal.h"
#include "../../../qcn_extns/ipa/dp_ipa.h"

#include <linux/ipa_wdi3.h>
#include <linux/percpu.h>

#define ath12k_wifi8_get_ipa_dp(__dp_wifi8) ((__dp_wifi8)->extn.ipa)

#define ATH12K_DP_WIFI8_IPA_REO2SW5_IDX		4
#define ATH12K_DP_WIFI8_REO2SW5_RDI		5

/* WiFi8: single cumac ipa_ctx handles 3 SoCs × 16 ifaces each */
#define ATH12K_IPA_MAX_IFACE_WIFI8          (3 * MAX_IPA_IFACE)

/**
 * enum ath12k_dp_wifi8_ipa2wbm_ring_e - IPA to WBM ring types
 * @ATH12K_DP_WIFI8_IPA2WBM_IPA: ring given to IPA for refill
 * @ATH12K_DP_WIFI8_IPA2WBM_HOST: ring used by HOST to refill err pkts
 * @ATH12K_DP_WIFI8_IPA2WBM_MAX: Maximum number of ring types
 */
enum ath12k_dp_wifi8_ipa2wbm_ring_e {
	ATH12K_DP_WIFI8_IPA2WBM_IPA,
	ATH12K_DP_WIFI8_IPA2WBM_HOST,
	ATH12K_DP_WIFI8_IPA2WBM_MAX,
};

/**
 * struct ath12k_dp_wifi8_ipa_napi - NAPI context for tqm2sw6 ring polling
 * @ndev: Dummy netdev anchoring the NAPI instance
 * @napi: NAPI struct for ring polling
 */
struct ath12k_dp_wifi8_ipa_napi {
	struct net_device ndev;
	struct napi_struct napi;
};

/**
 * struct ath12k_dp_wifi8_ipa_tqm2sw6_stats - Per-ring stats for tqm2sw6 poller
 *
 * All counters are cumulative since poller_start (reset on "reset" write).
 *
 * @poller_start_cnt:    Number of times poller_start succeeded
 * @poller_stop_cnt:     Number of times poller_stop was called
 * @timer_fires:         Timer callback invocations (== napi_schedule calls)
 * @napi_polls:          NAPI poll function invocations
 * @napi_empty_polls:    Polls where the ring had no valid entries
 * @napi_complete_cnt:   Times napi_complete was called (budget not exhausted)
 * @entries_processed:   Total ring entries drained across all polls
 * @max_entries_per_poll: Peak entries processed in a single poll call
 * @last_poll_count:     Entry count from the most recent poll (0 if empty)
 * @failed_refill:       Buffers which are not refilled back or failed in TQM_CMD
 * @cookie:              TX_DESC buffer cookie
 * @rbm:                 Return Buffer Manager value
 */
struct ath12k_dp_wifi8_ipa_tqm2sw6_stats {
	u64 poller_start_cnt;
	u64 poller_stop_cnt;
	u64 timer_fires;
	u64 napi_polls;
	u64 napi_empty_polls;
	u64 napi_complete_cnt;
	u64 entries_processed;
	u64 max_entries_per_poll;
	u32 last_poll_count;
	u32 failed_refill;
	u32 cookie;
	u8  rbm;
};

/**
 * struct ath12k_dp_wifi8_ipa - WiFi8 IPA datapath context
 * @dp_wifi8: Pointer to the WiFi8 datapath structure
 * @ipa2wbm_idle_buf_ring: ring for providing initial rx bufs to IPA WBM pool
 * @ipa2wbm_ring: Array of IPA to WBM rings indexed by ring type
 * @reo2sw5: reo dst ring used by IPA for processing RX packets
 * @ipa2tcl_ring: TX data ring to which IPA enqueues packets
 * @tqm2ipa_ring: TX completion ring from which IPA consumes free buffers
 * @tqm2sw6_ring: TX completion ring (tqm2sw6)
 * @tqm2sw6_poller_active: Flag to synchronize the tqm2sw6 NAPI scheduling.
 *	Set between poller_start() and poller_stop().
 * @tqm2sw6_napi_ctxt: Standalone NAPI context for polling tqm2sw6_ring
 * @tqm2sw6_poll_timer: Periodic timer that schedules tqm2sw6 NAPI poll
 * @tqm2sw6_stats: Runtime statistics for the tqm2sw6 poller
 */
struct ath12k_dp_wifi8_ipa {
	struct ath12k_dp_wifi8 *dp_wifi8;
	struct dp_srng ipa2wbm_idle_buf_ring;
	struct dp_srng ipa2wbm_ring[ATH12K_DP_WIFI8_IPA2WBM_MAX];
	struct dp_srng reo2sw5;
	struct dp_srng ipa2tcl_ring;
	struct dp_srng tqm2ipa_ring;
	struct dp_srng tqm2sw6_ring;
	bool tqm2sw6_poller_active;
	struct ath12k_dp_wifi8_ipa_napi tqm2sw6_napi_ctxt;
	struct timer_list tqm2sw6_poll_timer;
	struct ath12k_dp_wifi8_ipa_tqm2sw6_stats tqm2sw6_stats;
};

int ath12k_wifi8_dp_ipa_init(struct ath12k_base *ab);
ssize_t ath12k_wifi8_dump_ipa_ring_stats(struct ath12k_base *ab,
					 struct ath12k_dp_wifi8 *dp_wifi8,
					 char *buf, int size);
void ath12k_wifi8_dp_ipa_deinit(struct ath12k_base *ab);

#define ATH12K_DP_IPA_VP_MIN	64
#define ATH12K_DP_IPA_VP_MAX	255
#define ATH12K_DP_IPA_VP_RANGE	(ATH12K_DP_IPA_VP_MAX - ATH12K_DP_IPA_VP_MIN + 1)
/*Since AHVIF_ID starts from 1 to make vp number start from 64 we are substracting 1*/
#define ATH12K_DP_IPA_GET_VP_FROM_AHVIFID(__ahvifid) (__ahvifid + ATH12K_DP_IPA_VP_MIN - 1)
#define ATH12K_DP_IPA_GET_VP_IDX_FROM_VP(__vp) (__vp - ATH12K_DP_IPA_VP_MIN)
#define ATH12K_DP_IPA_GET_AHVIFID_FROM_VP(__vp) (ATH12K_DP_IPA_GET_VP_IDX_FROM_VP(__vp) + 1)
#define ATH12K_DP_IPA_VP_NUM_INVALID(vp_num) \
	(((vp_num) < ATH12K_DP_IPA_VP_MIN) || ((vp_num) > ATH12K_DP_IPA_VP_MAX))

/**
 * struct ath12k_ipa_vp_profile - IPA PPE VP entry profile
 * @drop_prec_enable: Whether precedence-drop is enabled for this VP
 * @to_fw_sw: Whether packets should be routed to FW/SW path for this VP
 * @use_ppe_int_pri: Whether to use PPE internal priority for this VP
 * @search_idx_reg_num: Search-index register number used for VP programming.
 *                      For WDS (AP_VLAN with is_wds_4addr): dp_vif->ast_idx
 *                      (same index used in TCL TX descriptors).
 *                      For normal AP/STA: 0 (index-based lookup not used).
 * @cache_set: Cache-set number (ast_hash) for WDS (AP_VLAN); 0 for normal.
 *             Stored in the profile for reference; used when programming the
 *             AST override map register.
 * @vdev_id: VDEV identifier associated with this VP
 * @bank_id: PPE bank identifier used for VP programming.
 *           For WDS (AP_VLAN): bank with HAL_TX_BANK_CONFIG_INDEX_LOOKUP_EN=1.
 *           For normal AP/STA: standard bank (INDEX_LOOKUP_EN=0).
 * @lmac_id: LMAC identifier corresponding to the radio/PHY
 * @entry_valid: True if this VP profile entry is valid
 */
struct ath12k_ipa_vp_profile {
	u8 drop_prec_enable;
	u8 to_fw_sw;
	u8 use_ppe_int_pri;
	u8 search_idx_reg_num;
	u8 cache_set;
	u32 vdev_id;
	u32 bank_id;
	u32 lmac_id;
	bool entry_valid;
};

int ath12k_dp_ipa_alloc_vp_num(struct ath12k_vif *ahvif, struct net_device *dev);
void ath12k_dp_ipa_dealloc_vp_num(u8 ahvif_id);
int ath12k_dp_ipa_get_vp_from_dev(struct net_device *dev);
struct net_device *ath12k_dp_ipa_get_netdev_from_vp(u8 vp_num);
u32 ath12k_dp_ipa_get_bank_id(struct net_device *dev);
u8 ath12k_dp_ipa_get_search_idx_reg_num(struct net_device *dev);
u8 ath12k_dp_ipa_get_cache_set(struct net_device *dev);
void ath12k_dp_ipa_set_ppe_vp_entry_config(struct ath12k_ipa_vp_profile *vp_profile,
					   struct ath12k_link_vif *arvif,
					   struct ath12k_vif *ahvif);
void ath12k_dp_ipa_hal_tx_set_ppe_vp_entry(struct ath12k_base *ab,
					   u8 vp_num,
					   struct ath12k_ipa_vp_profile *vp_profile);
int ath12k_wifi8_dp_rx_ring_alloc_ipa(struct ath12k_base *ab);
int ath12k_wifi8_dp_rx_ring_init_ipa(struct ath12k_base *ab);
void ath12k_wifi8_dp_rx_ring_free_ipa(struct ath12k_base *ab);
int ath12k_wifi8_dp_ipa_ipa2wbm_idle_buf_ring_init(struct ath12k_base *ab);
void ath12k_wifi8_dp_fill_rx_src(struct ath12k_base *ab);
int ath12k_wifi8_dp_rx_ipa2wbm_idle_buf_config_qcn9625(struct ath12k_base *ab);
int ath12k_wifi8_dp_tx_ring_alloc_ipa(struct ath12k_base *ab);
int ath12k_wifi8_dp_tx_ring_init_ipa(struct ath12k_base *ab);
void ath12k_wifi8_dp_tx_ring_deinit_ipa(struct ath12k_base *ab);
void ath12k_wifi8_dp_tx_ring_cleanup_ipa(struct ath12k_base *ab);
int ath12k_wifi8_dp_ipa_tqm2sw6_handler(struct ath12k_dp *dp, int budget);
int ath12k_wifi8_dp_ipa_tqm2sw6_poller_start(struct ath12k_base *ab);
void ath12k_wifi8_dp_ipa_tqm2sw6_poller_stop(struct ath12k_base *ab);
void ath12k_wifi8_debugfs_register_tqm2sw6(struct ath12k *ar);
int ath12k_wifi8_dp_fill_tx_src(struct ath12k_base *ab);
int ath12k_wifi8_dp_ipa_alloc(struct ath12k_base *ab);
void ath12k_wifi8_dp_ipa_free(struct ath12k_base *ab);
int ath12k_wifi8_dp_ipa_rx_buf_smmu_map_unmap(struct ath12k_base *ab, bool create);
void ath12k_wifi8_dp_ipa_iface_setup_set_vp_num(u8 link_id,
						struct ipa_wdi_reg_intf_in_params *in);
void ath12k_wifi8_dp_ipa_iface_cleanup_vp_num(u8 ahvif_id, struct ath12k_base *ab);
void ath12k_wifi8_dp_ipa_iface_setup_set_intf_idx(struct ipa_wdi_reg_intf_in_params *in,
						  int intf_idx);
void ath12k_ipa_cc_init(struct ath12k_base *ab);
void ath12k_ipa_cc_deinit(struct ath12k_base *ab);
void ath12k_ipa_cc_set_base(struct ath12k_base *ab, u32 tqm2ipa_hp);
u32 ath12k_ipa_cc_check(struct ath12k_base *ab);
ssize_t ath12k_ipa_cc_dump_stats(struct ath12k_base *ab, char *buf, int size);

void ath12k_wifi8_dp_ipa_wds_bank_setup(struct ath12k_hw *ah,
					struct ath12k_vif *ahvif);

struct ath12k_vif *ath12k_ahvif_from_wdev(struct wireless_dev *wdev);

static inline u8
ath12k_ipa_cb_get_vap_id(const struct ipa_wdi6_rx_skb_cb *cb)
{
	return (u8)((cb->packed >> IPA_WDI6_CB_VAP_ID_SHIFT) &
		    IPA_WDI6_CB_VAP_ID_MASK);
}

static inline u16
ath12k_ipa_cb_get_ta_peer_id(const struct ipa_wdi6_rx_skb_cb *cb)
{
	return (u16)((cb->packed >> IPA_WDI6_CB_TA_PEER_ID_SHIFT) &
		     IPA_WDI6_CB_TA_PEER_ID_MASK);
}

static inline u8
ath12k_ipa_cb_get_hw_link_id(const struct ipa_wdi6_rx_skb_cb *cb)
{
	return (u8)((cb->packed >> IPA_WDI6_CB_HW_LINK_ID_SHIFT) &
		    IPA_WDI6_CB_HW_LINK_ID_MASK);
}

/**
 * ath12k_wifi8_dp_ipa_xmit() - IPA TX bypass entry point
 *
 * Called from ath12k_wifi8_mac_op_tx() for every unicast data frame.
 * Performs eligibility checks, in-flight flow control, and IPA submission.
 *
 * Returns 0 if skb was consumed (IPA success or flow-control drop with
 * queues stopped); negative if skb was not consumed (fall through to TCL).
 */
int ath12k_wifi8_dp_ipa_xmit(struct ath12k *ar, struct sk_buff *skb,
			      const struct ath12k_skb_cb *skb_cb,
			      bool is_mcast);

void ath12k_wifi8_dp_ipa_debugfs_init(struct dentry *root,
				      struct ath12k_ipa *ipa_ctx);

/* Per-reason not-eligible enum */
enum ipa_notelig_reason {
	NOTELIG_UNKNOWN = 0,
	NOTELIG_NO_HW_ENCAP,
	NOTELIG_MCAST,
	NOTELIG_EAPOL,
	NOTELIG_RAW_MODE,
	NOTELIG_SAWF_SDWF,
	NOTELIG_MAX,
};

extern const char * const ipa_notelig_reason_str[];

/* Per-cpu TX stats — no cross-CPU atomics on the data path */
struct ipa_tx_pcpu_stats {
	u64 ipa_count;
	u64 sw_count;
	u64 total_sw_count;
	u64 busy_count;
	u64 qstop_count;
	u64 qwake_count;
	u64 pm_wake;
	u64 queue_count[IEEE80211_NUM_ACS];
	u64 notelig_count[NOTELIG_MAX];
};

DECLARE_PER_CPU(struct ipa_tx_pcpu_stats, ipa_tx_pcpu);

/**
 * ipa_tx_stats_aggregate - sum per-cpu TX stats into @agg.
 *
 * Called from debugfs show paths (not data-path hot).
 */
static inline void ipa_tx_stats_aggregate(struct ipa_tx_pcpu_stats *agg)
{
	int cpu;

	memset(agg, 0, sizeof(*agg));
	for_each_possible_cpu(cpu) {
		const struct ipa_tx_pcpu_stats *p = per_cpu_ptr(&ipa_tx_pcpu, cpu);
		int i;

		agg->ipa_count      += p->ipa_count;
		agg->sw_count       += p->sw_count;
		agg->total_sw_count += p->total_sw_count;
		agg->busy_count     += p->busy_count;
		agg->qstop_count    += p->qstop_count;
		agg->qwake_count    += p->qwake_count;
		agg->pm_wake        += p->pm_wake;

		for (i = 0; i < IEEE80211_NUM_ACS; i++)
			agg->queue_count[i] += p->queue_count[i];
		for (i = 0; i < NOTELIG_MAX; i++)
			agg->notelig_count[i] += p->notelig_count[i];
	}
}

#endif /* __ATH12K_WIFI8_EXTNS_DP_IPA_H__ */
