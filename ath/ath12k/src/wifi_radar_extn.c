// SPDX-License-Identifier: BSD-3-Clause-Clear
/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

/* Wi-Fi Radar (Wi-Fi sensing) support.
 *
 * FW/PHY ucode captures LTFs sent on one tx chain and received on a set of
 * rx chains and DMAs the samples to host over a DBR ring (module 3). Each
 * DBR buffer is wrapped into a record (129 byte header + DBR payload + tail)
 * and pushed to user space through the relay file
 * <debugfs>/ath12k/<hw>/macX/wifi_radar_dump0.
 *
 * Control is a vendor command (sub cmd 470): tx_cal, rx_cal, capture
 * start/stop and get cal status. FW reports calibration results with the
 * cal completion event; the host caches the last result and allows capture
 * only on calibrated tx/rx pairs.
 */

#include <linux/relay.h>
#include <linux/debugfs.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/rcupdate.h>
#include <linux/timekeeping.h>
#include <linux/vmalloc.h>
#include <asm/unaligned.h>
#include <net/netlink.h>
#include <net/mac80211.h>
#include <net/genetlink.h>
#include <net/cfg80211.h>
#include "../core.h"
#include "../wmi.h"
#include "../mac.h"
#include "../debug.h"
#include "../dbring.h"
#include "../vendor.h"
#include "ath12k_cmn_extn.h"
#include "wifi_radar_extn.h"

#define ATH12K_WIFI_RADAR_DBR_RING_NUM		3
#define ATH12K_WIFI_RADAR_NUM_RESP_PER_EVENT	1
#define ATH12K_WIFI_RADAR_EVENT_TIMEOUT_MS	1

#define ATH12K_WIFI_RADAR_DEF_MAX_LTF_TX	255
#define ATH12K_WIFI_RADAR_DEF_MAX_SKIP_LTF_RX	21
#define ATH12K_WIFI_RADAR_DEF_MAX_LTF_ACCUM	7
#define ATH12K_WIFI_RADAR_DEF_MAX_RX_CHAIN	ATH12K_WIFI_RADAR_MAX_CHAINS

#define ATH12K_WIFI_RADAR_PERIOD_MIN_MS		10
#define ATH12K_WIFI_RADAR_PERIOD_MAX_MS		600000

/* Record format, consumed by ath-tools/wifi_radar */
#define ATH12K_WIFI_RADAR_START_MAGIC		0xDEADBEAF
#define ATH12K_WIFI_RADAR_END_MAGIC		0xBEAFDEAD
#define ATH12K_WIFI_RADAR_VENDOR_ID		0x8cfdf0
#define ATH12K_WIFI_RADAR_META_VERSION		1
#define ATH12K_WIFI_RADAR_DATA_VERSION		1
#define ATH12K_WIFI_RADAR_CHIP_TYPE		0

#define ATH12K_WIFI_RADAR_PLATFORM_NONE		0
#define ATH12K_WIFI_RADAR_PLATFORM_MIPS		1
#define ATH12K_WIFI_RADAR_PLATFORM_ARM		2

#if defined(CONFIG_ARM) || defined(CONFIG_ARM64)
#define ATH12K_WIFI_RADAR_PLATFORM		ATH12K_WIFI_RADAR_PLATFORM_ARM
#elif defined(CONFIG_MIPS)
#define ATH12K_WIFI_RADAR_PLATFORM		ATH12K_WIFI_RADAR_PLATFORM_MIPS
#else
#define ATH12K_WIFI_RADAR_PLATFORM		ATH12K_WIFI_RADAR_PLATFORM_NONE
#endif

struct wifi_radar_wifi7_ucode_header {
	u32 ucode_header_tag:8,
	    ucode_header_len_32bit_dwords:8,
	    preamble_type:1,
	    nss_num:3,
	    nss_rx:2,
	    tx_pkt_bw:3,
	    upload_bw:4,
	    reserved_1:3;
	u32 tx_gain_index_1:16,
	    tx_gain_index_2:8,
	    pri20_loc:8;
	u32 rx_gain_index_ch0:8,
	    rx_gain_index_ch1:8,
	    rx_gain_index_ch2:8,
	    rx_gain_index_ch3:8;
	u32 phase_diff;
	u16 capture_len;
	u16 tx_chain_mask:4,
	    reserved_2_a:4,
	    reserved_2_b:8;
	u32 reserved_3;
};

struct wifi_radar_wifi8_common_header {
	u32 header_tag;
	u32 chip_id:8,
	    header_type:8,
	    common_header_version:4,
	    feature_header_version:4,
	    header_size:8;
	u32 payload_size;
	u32 reserved_0:15,
	    sw_peer_id_valid:1,
	    sw_peer_id:16;
	u16 phy_ppdu_id;
	u32 num_chains:8,
	    nss:8,
	    channel_bw:8,
	    packet_bw:8;
	u16 preamble_type:8,
	    ltf_type:4,
	    gi_type:4;
	u16 phy_mode:2,
	    rf_chain_mask:8,
	    demf_pbs_en:2,
	    reserved_1:4;
	u16 sounding_dialog_token:8,
	    pri20_location:8;
	u32 xbar_config;
	u16 total_num_ltfs;
	u16 reserved_2;
	u32 reserved_3;
};

struct wifi_radar_wifi8_ucode_header {
	struct wifi_radar_wifi8_common_header common_header;
	u32 tx_chain_mask:8,
	    rx_chain_mask:8,
	    average_enabled:1,
	    chip_id:8,
	    reserved_rdr1:7;
	u32 tx_gain_index_1:16,
	    tx_gain_index_2:8,
	    reserved_rdr2:8;
	u32 rx_gain_index_ch0:8,
	    rx_gain_index_ch1:8,
	    rx_gain_index_ch2:8,
	    rx_gain_index_ch3:8;
	u64 phase_diff;
	u32 dpdtrain_chain_mask:8,
	    osr:4,
	    number_of_LTFs_at_rx:4,
	    ltf_sym_repeat:16;
	u32 wifi_radar_ltfs_to_skip:16,
	    reserved_rdr3:16;
};

#define ATH12K_WIFI_RADAR_WIFI7_UCODE_HDR_SIZE \
	sizeof(struct wifi_radar_wifi7_ucode_header)
#define ATH12K_WIFI_RADAR_WIFI8_UCODE_HDR_SIZE \
	sizeof(struct wifi_radar_wifi8_ucode_header)

/* Ext2 caps element fields */
#define ATH12K_WIFI_RADAR_CAPS_PDEV_ID		GENMASK(3, 0)
#define ATH12K_WIFI_RADAR_LTF_MAX_NUM_TX	GENMASK(31, 4)
#define ATH12K_WIFI_RADAR_LTF_MAX_EXPO_NUM_RX	GENMASK(15, 0)
#define ATH12K_WIFI_RADAR_LTF_MAX_INIT_SKIP_RX	GENMASK(31, 16)
#define ATH12K_WIFI_RADAR_CHAIN_MAX_NUM_RX	GENMASK(10, 4)
#define ATH12K_WIFI_RADAR_CHAIN_BEST_ISO_PAIR	BIT(11)

static unsigned int ath12k_wifi_radar_enable_bmap;
module_param_named(wifi_radar_enable_bmap, ath12k_wifi_radar_enable_bmap,
		   uint, 0644);
MODULE_PARM_DESC(wifi_radar_enable_bmap,
		 "wifi_radar_enable_bmap: 0-disable, enable-(bit per device_id)");

/* Serializes init/deinit against vendor commands */
static DEFINE_MUTEX(ath12k_wifi_radar_mutex);
/* Protects ab->ath12k_base_extn.wr_caps */
static DEFINE_SPINLOCK(ath12k_wifi_radar_caps_lock);

/**
 * struct ath12k_wmi_wifi_radar_cmd_fixed_param - WMI_PDEV_ENABLE_WIFI_RADAR_CMDID
 */
struct ath12k_wmi_wifi_radar_cmd_fixed_param {
	__le32 tlv_header;
	__le32 pdev_id;
	__le32 tx_chain_mask;
	__le32 rx_chain_mask;
	__le32 num_ltf_tx;
	__le32 num_skip_ltf_rx;
	__le32 num_ltf_accumulation;
	__le32 bw;
	__le32 capture_calibrate;
	__le32 capture_interval_ms;
} __packed;

/* Cal completion event param (TLV header stripped by tlv iter) */
struct ath12k_wmi_wifi_radar_cal_event_param {
	__le32 pdev_id;
	__le32 wifi_radar_pkt_bw;
	__le32 channel_bw;
	__le32 band_center_freq;
	__le32 num_ltf_tx;
	__le32 num_skip_ltf_rx;
	__le32 num_ltf_accumulation;
	__le32 per_chain_cal_status[ATH12K_WIFI_RADAR_MAX_CHAINS];
} __packed;

/* DBR release wifi radar meta data (TLV header stripped) */
struct ath12k_wmi_wifi_radar_dbr_meta {
	__le32 timestamp_us;
	__le32 phy_mode;
	__le32 chan_mhz;
	__le32 band_center_freq1;
	__le32 band_center_freq2;
	__le32 tx_chain_mask;
	__le32 rx_chain_mask;
	__le32 num_ltf_tx;
	__le32 num_skip_ltf_rx;
	__le32 num_ltf_accumulation;
} __packed;

struct ath12k_wmi_wifi_radar_ltf_caps {
	__le32 info0;
	__le32 info1;
} __packed;

struct ath12k_wmi_wifi_radar_chain_caps {
	__le32 info0;
} __packed;

/* Record header pushed in front of every DBR buffer, 129 bytes */
struct ath12k_wifi_radar_record_hdr {
	__le32 start_magic_num;
	__le32 vendorid;
	u8 metadata_version;
	u8 data_version;
	u8 chip_type;
	u8 pltform_type;
	__le32 metadata_len;
	__le64 host_real_ts;
	__le32 fw_timestamp_us;
	u8 phy_mode;
	__le16 prim20_chan;
	__le16 center_freq1;
	__le16 center_freq2;
	__le16 tx_chain_mask;
	__le16 rx_chain_mask;
	__le32 num_ltf_tx;
	__le32 num_skip_ltf_rx;
	__le32 num_ltf_accumulation;
	__le32 cal_num_ltf_tx;
	__le32 cal_num_skip_ltf_rx;
	__le32 cal_num_ltf_accumulation;
	__le16 cal_band_center_freq;
	u8 cal_status[ATH12K_WIFI_RADAR_MAX_CHAINS][ATH12K_WIFI_RADAR_MAX_CHAINS];
} __packed;

struct ath12k_wifi_radar_cal {
	bool valid;
	u64 host_ts;
	u32 pkt_bw;
	u32 channel_bw;
	u32 band_center_freq;
	u32 num_ltf_tx;
	u32 num_skip_ltf_rx;
	u32 num_ltf_accumulation;
	u8 status[ATH12K_WIFI_RADAR_MAX_CHAINS][ATH12K_WIFI_RADAR_MAX_CHAINS];
};

struct ath12k_wifi_radar_limits {
	u32 max_num_ltf_tx;
	u32 max_num_skip_ltf_rx;
	u32 max_num_ltf_accum_exp;
	u32 max_num_rx_chain;
	bool best_isolated_chain_pair_sel;
};

/**
 * struct ath12k_wifi_radar_extn - per radio Wi-Fi Radar state
 * @ar: owning radio
 * @rx_ring: DBR ring of module WMI_CONFIG_MODULE_WIFI_RADAR
 * @rfs: relay channel "wifi_radar_dump"
 * @relay_lock: serializes writers of the global relay buffer and @scratch
 * @scratch: record staging buffer of hw_params->wifi_radar_stream_buf_size bytes
 * @cal_lock: protects @cal and @limits
 * @cal: last cal completion event
 * @limits: FW limits (defaults overridden by caps)
 * @capable: set once init fully succeeded
 * @capture_active: capture start sent and not stopped
 * @num_records: records pushed to relay
 * @num_drops: DBR buffers dropped (bad meta/length)
 */
struct ath12k_wifi_radar_extn {
	struct ath12k *ar;
	struct ath12k_dbring rx_ring;
	struct rchan *rfs;
	/* serializes relay writes and scratch */
	spinlock_t relay_lock;
	u8 *scratch;
	/* protects cal and limits */
	spinlock_t cal_lock;
	struct ath12k_wifi_radar_cal cal;
	struct ath12k_wifi_radar_limits limits;
	bool capable;
	bool capture_active;
	atomic_t num_records;
	atomic_t num_drops;
};

const struct nla_policy
ath12k_wifi_radar_policy_extn[ATH12K_WIFI_RADAR_ATTR_MAX + 1] = {
	[ATH12K_WIFI_RADAR_ATTR_CMD] = { .type = NLA_U8 },
	[ATH12K_WIFI_RADAR_ATTR_LINK_ID] = { .type = NLA_U8 },
	[ATH12K_WIFI_RADAR_ATTR_TX_CHAINMASK] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_RX_CHAINMASK] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_NUM_LTF_TX] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_NUM_SKIP_LTF_RX] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_NUM_LTF_ACCUM_EXP] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_BW] = { .type = NLA_U8 },
	[ATH12K_WIFI_RADAR_ATTR_PERIOD_MS] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_CAL_TS] = { .type = NLA_U64 },
	[ATH12K_WIFI_RADAR_ATTR_CAL_PKT_BW] = { .type = NLA_U8 },
	[ATH12K_WIFI_RADAR_ATTR_CAL_CHAN_BW] = { .type = NLA_U8 },
	[ATH12K_WIFI_RADAR_ATTR_CAL_CENTER_FREQ] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_CAL_NUM_LTF_TX] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_CAL_NUM_SKIP_LTF_RX] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_CAL_NUM_LTF_ACCUM_EXP] = { .type = NLA_U32 },
	[ATH12K_WIFI_RADAR_ATTR_CAL_MATRIX] = {
		.type = NLA_BINARY,
		.len = ATH12K_WIFI_RADAR_MAX_CHAINS * ATH12K_WIFI_RADAR_MAX_CHAINS },
	[ATH12K_WIFI_RADAR_ATTR_CAL_VALID] = { .type = NLA_U8 },
};

static struct ath12k_wifi_radar_extn *
ath12k_wifi_radar_get_locked(struct ath12k *ar)
{
	return rcu_dereference_protected(ar->ar_extn.wifi_radar,
					 lockdep_is_held(&ath12k_wifi_radar_mutex));
}

static void ath12k_wifi_radar_default_limits(struct ath12k_wifi_radar_limits *l)
{
	l->max_num_ltf_tx = ATH12K_WIFI_RADAR_DEF_MAX_LTF_TX;
	l->max_num_skip_ltf_rx = ATH12K_WIFI_RADAR_DEF_MAX_SKIP_LTF_RX;
	l->max_num_ltf_accum_exp = ATH12K_WIFI_RADAR_DEF_MAX_LTF_ACCUM;
	l->max_num_rx_chain = ATH12K_WIFI_RADAR_DEF_MAX_RX_CHAIN;
	l->best_isolated_chain_pair_sel = false;
}

/* Overlay FW advertised caps of this radio on the defaults */
static void ath12k_wifi_radar_apply_caps(struct ath12k_wifi_radar_extn *wr)
{
	struct ath12k *ar = wr->ar;
	struct ath12k_wifi_radar_soc_caps_extn *soc =
		&ar->ab->ath12k_base_extn.wr_caps;
	struct ath12k_wifi_radar_limits l;
	struct ath12k_wifi_radar_caps_extn *c;
	int i;

	ath12k_wifi_radar_default_limits(&l);

	spin_lock_bh(&ath12k_wifi_radar_caps_lock);
	for (i = 0; i < soc->num_entries; i++) {
		c = &soc->caps[i];
		if (c->pdev_id != ar->pdev->pdev_id)
			continue;

		if (c->ltf_valid) {
			if (c->max_num_ltf_tx)
				l.max_num_ltf_tx = c->max_num_ltf_tx;
			if (c->max_num_skip_ltf_rx)
				l.max_num_skip_ltf_rx = c->max_num_skip_ltf_rx;
			if (c->max_num_ltf_accum_exp)
				l.max_num_ltf_accum_exp = c->max_num_ltf_accum_exp;
		}
		if (c->chain_valid) {
			if (c->max_num_rx_chain)
				l.max_num_rx_chain = min_t(u32, c->max_num_rx_chain,
							   ATH12K_WIFI_RADAR_MAX_CHAINS);
			l.best_isolated_chain_pair_sel =
				c->best_isolated_chain_pair_sel;
		}
		break;
	}
	spin_unlock_bh(&ath12k_wifi_radar_caps_lock);

	spin_lock_bh(&wr->cal_lock);
	wr->limits = l;
	spin_unlock_bh(&wr->cal_lock);
}

static struct ath12k_wifi_radar_caps_extn *
ath12k_wifi_radar_caps_entry(struct ath12k_wifi_radar_soc_caps_extn *soc,
			     u32 pdev_id)
{
	struct ath12k_wifi_radar_caps_extn *c;
	int i;

	for (i = 0; i < soc->num_entries; i++)
		if (soc->caps[i].pdev_id == pdev_id)
			return &soc->caps[i];

	if (soc->num_entries >= ATH12K_WIFI_RADAR_MAX_CAPS_ENTRIES)
		return NULL;

	c = &soc->caps[soc->num_entries++];
	memset(c, 0, sizeof(*c));
	c->pdev_id = pdev_id;
	return c;
}

static int ath12k_wifi_radar_caps_elem_parse(struct ath12k_base *ab, u16 tag,
					     u16 len, const void *ptr,
					     void *data)
{
	struct ath12k_wifi_radar_soc_caps_extn *soc =
		&ab->ath12k_base_extn.wr_caps;
	const struct ath12k_wmi_wifi_radar_ltf_caps *ltf;
	const struct ath12k_wmi_wifi_radar_chain_caps *chain;
	struct ath12k_wifi_radar_caps_extn *c;
	u32 info0, info1;

	switch (tag) {
	case WMI_TAG_WIFI_RADAR_LTF_LENGTH_CAPS:
		if (len < sizeof(*ltf))
			return 0;
		ltf = ptr;
		info0 = le32_to_cpu(ltf->info0);
		info1 = le32_to_cpu(ltf->info1);

		spin_lock_bh(&ath12k_wifi_radar_caps_lock);
		c = ath12k_wifi_radar_caps_entry(soc,
						 u32_get_bits(info0,
							      ATH12K_WIFI_RADAR_CAPS_PDEV_ID));
		if (c) {
			c->ltf_valid = true;
			c->max_num_ltf_tx =
				u32_get_bits(info0, ATH12K_WIFI_RADAR_LTF_MAX_NUM_TX);
			c->max_num_ltf_accum_exp =
				u32_get_bits(info1, ATH12K_WIFI_RADAR_LTF_MAX_EXPO_NUM_RX);
			c->max_num_skip_ltf_rx =
				u32_get_bits(info1, ATH12K_WIFI_RADAR_LTF_MAX_INIT_SKIP_RX);
		}
		spin_unlock_bh(&ath12k_wifi_radar_caps_lock);

		ath12k_dbg(ab, ATH12K_DBG_WIFI_RADAR,
			   "wifi radar ltf caps pdev %u tx %u accum %u skip %u\n",
			   u32_get_bits(info0, ATH12K_WIFI_RADAR_CAPS_PDEV_ID),
			   u32_get_bits(info0, ATH12K_WIFI_RADAR_LTF_MAX_NUM_TX),
			   u32_get_bits(info1, ATH12K_WIFI_RADAR_LTF_MAX_EXPO_NUM_RX),
			   u32_get_bits(info1, ATH12K_WIFI_RADAR_LTF_MAX_INIT_SKIP_RX));
		break;
	case WMI_TAG_WIFI_RADAR_CHAIN_CAPS:
		if (len < sizeof(*chain))
			return 0;
		chain = ptr;
		info0 = le32_to_cpu(chain->info0);

		spin_lock_bh(&ath12k_wifi_radar_caps_lock);
		c = ath12k_wifi_radar_caps_entry(soc,
						 u32_get_bits(info0,
							      ATH12K_WIFI_RADAR_CAPS_PDEV_ID));
		if (c) {
			c->chain_valid = true;
			c->max_num_rx_chain =
				u32_get_bits(info0, ATH12K_WIFI_RADAR_CHAIN_MAX_NUM_RX);
			c->best_isolated_chain_pair_sel =
				!!(info0 & ATH12K_WIFI_RADAR_CHAIN_BEST_ISO_PAIR);
		}
		spin_unlock_bh(&ath12k_wifi_radar_caps_lock);

		ath12k_dbg(ab, ATH12K_DBG_WIFI_RADAR,
			   "wifi radar chain caps pdev %u max rx %u iso %d\n",
			   u32_get_bits(info0, ATH12K_WIFI_RADAR_CAPS_PDEV_ID),
			   u32_get_bits(info0, ATH12K_WIFI_RADAR_CHAIN_MAX_NUM_RX),
			   !!(info0 & ATH12K_WIFI_RADAR_CHAIN_BEST_ISO_PAIR));
		break;
	default:
		break;
	}

	return 0;
}

/**
 * ath12k_wifi_radar_parse_caps_extn() - parse a Wi-Fi Radar caps array
 * @ab: SoC
 * @ptr: array content (elements with their own TLV header)
 * @len: array length
 *
 * Called for the LTF/chain caps arrays of the service ready ext2 event.
 * Malformed caps only leave the defaults in place, so this never fails the
 * ext2 parsing.
 *
 * Return: 0
 */
int ath12k_wifi_radar_parse_caps_extn(struct ath12k_base *ab,
				      const void *ptr, u16 len)
{
	int ret;

	if (!len)
		return 0;

	ret = ath12k_wmi_tlv_iter(ab, ptr, len,
				  ath12k_wifi_radar_caps_elem_parse, NULL);
	if (ret)
		ath12k_warn(ab, "failed to parse wifi radar caps: %d\n", ret);

	return 0;
}

static int ath12k_wifi_radar_cal_event_parse(struct ath12k_base *ab, u16 tag,
					     u16 len, const void *ptr,
					     void *data)
{
	const void **ev = data;

	if (tag == WMI_TAG_WIFI_RADAR_CAL_COMPLETION_STATUS_EVENT &&
	    len >= sizeof(struct ath12k_wmi_wifi_radar_cal_event_param))
		*ev = ptr;

	return 0;
}

/**
 * ath12k_wifi_radar_cal_event_extn() - cal completion status event
 * @ab: SoC
 * @skb: event buffer
 *
 * Caches the result on the radio the event belongs to. One handler serves
 * every radio of the SoC.
 *
 * Return: 0
 */
int ath12k_wifi_radar_cal_event_extn(struct ath12k_base *ab,
				     struct sk_buff *skb)
{
	const struct ath12k_wmi_wifi_radar_cal_event_param *ev = NULL;
	struct ath12k_wifi_radar_extn *wr;
	struct ath12k_wifi_radar_cal cal = {};
	struct ath12k *ar;
	u32 word;
	int ret, t, r;

	ret = ath12k_wmi_tlv_iter(ab, skb->data, skb->len,
				  ath12k_wifi_radar_cal_event_parse, &ev);
	if (ret || !ev) {
		ath12k_warn(ab, "invalid wifi radar cal event: %d\n", ret);
		return 0;
	}

	cal.valid = true;
	cal.host_ts = ktime_get_real_ns();
	cal.pkt_bw = le32_to_cpu(ev->wifi_radar_pkt_bw);
	cal.channel_bw = le32_to_cpu(ev->channel_bw);
	cal.band_center_freq = le32_to_cpu(ev->band_center_freq);
	cal.num_ltf_tx = le32_to_cpu(ev->num_ltf_tx);
	cal.num_skip_ltf_rx = le32_to_cpu(ev->num_skip_ltf_rx);
	cal.num_ltf_accumulation = le32_to_cpu(ev->num_ltf_accumulation);
	for (t = 0; t < ATH12K_WIFI_RADAR_MAX_CHAINS; t++) {
		word = le32_to_cpu(ev->per_chain_cal_status[t]);
		for (r = 0; r < ATH12K_WIFI_RADAR_MAX_CHAINS; r++)
			cal.status[t][r] = !!(word & BIT(r));
	}

	rcu_read_lock();
	ar = ath12k_mac_get_ar_by_pdev_id(ab, le32_to_cpu(ev->pdev_id));
	if (!ar) {
		ath12k_warn(ab, "wifi radar cal event on invalid pdev %u\n",
			    le32_to_cpu(ev->pdev_id));
		goto unlock;
	}

	wr = rcu_dereference(ar->ar_extn.wifi_radar);
	if (!wr)
		goto unlock;

	spin_lock_bh(&wr->cal_lock);
	wr->cal = cal;
	spin_unlock_bh(&wr->cal_lock);

	ath12k_dbg(ab, ATH12K_DBG_WIFI_RADAR,
		   "wifi radar cal pdev %u pkt_bw %u chan_bw %u freq %u ltf %u/%u/%u\n",
		   le32_to_cpu(ev->pdev_id), cal.pkt_bw, cal.channel_bw,
		   cal.band_center_freq, cal.num_ltf_tx, cal.num_skip_ltf_rx,
		   cal.num_ltf_accumulation);
unlock:
	rcu_read_unlock();
	return 0;
}

/* Find the wifi radar meta of DBR buffer @idx. Each array element carries
 * its own TLV header.
 */
static const struct ath12k_wmi_wifi_radar_dbr_meta *
ath12k_wifi_radar_find_meta(const void *ptr, u32 len, u32 idx)
{
	const u8 *pos = ptr, *end = pos + len;
	u32 tlv, tag, tlv_len, i = 0;

	if (!ptr)
		return NULL;

	while (pos + TLV_HDR_SIZE <= end) {
		tlv = le32_to_cpu(*(const __le32 *)pos);
		tag = u32_get_bits(tlv, WMI_TLV_TAG);
		tlv_len = u32_get_bits(tlv, WMI_TLV_LEN);
		pos += TLV_HDR_SIZE;
		if (tlv_len > end - pos)
			return NULL;

		if (i == idx) {
			if (tag != WMI_TAG_DMA_BUF_RELEASE_WIFI_RADAR_META_DATA ||
			    tlv_len < sizeof(struct ath12k_wmi_wifi_radar_dbr_meta))
				return NULL;
			return (const struct ath12k_wmi_wifi_radar_dbr_meta *)pos;
		}

		pos += tlv_len;
		i++;
	}

	return NULL;
}

static int ath12k_wifi_radar_process_dbr(struct ath12k *ar,
					 struct ath12k_dbring_data *param)
{
	const struct ath12k_wmi_wifi_radar_dbr_meta *meta;
	struct ath12k_wifi_radar_record_hdr hdr = {};
	struct wifi_radar_wifi7_ucode_header uheader_wifi7;
	struct wifi_radar_wifi8_ucode_header uheader_wifi8;
	struct ath12k_wifi_radar_extn *wr;
	const __le32 tail = cpu_to_le32(ATH12K_WIFI_RADAR_END_MAGIC);
	const u8 *data = param->data;
	u32 header_len, payload_len, min_header_size, rec_len;
	u64 data_len, rec_len_64;
	bool wifi8;
	int t;

	BUILD_BUG_ON(sizeof(struct ath12k_wifi_radar_record_hdr) != 129);
	wr = rcu_dereference(ar->ar_extn.wifi_radar);
	if (!wr || !wr->rfs)
		return ATH12K_CORRELATE_STATUS_RELEASE;

	meta = ath12k_wifi_radar_find_meta(param->wr_meta, param->wr_meta_len,
					   param->meta_idx);
	if (!meta) {
		ath12k_dbg(ar->ab, ATH12K_DBG_WIFI_RADAR,
			   "wifi radar dbr buf %u without meta\n",
			   param->meta_idx);
		goto drop;
	}

	wifi8 = ath12k_hw_rev_is_qcn9625_family(ar->ab->hw_rev);
	if (wifi8) {
		memcpy(&uheader_wifi8, data, sizeof(uheader_wifi8));
		header_len = (get_unaligned_le32(data +
						offsetof(struct wifi_radar_wifi8_common_header,
							 header_tag) + sizeof(u32)) >> 24) &
			     0xff;
		payload_len = le32_to_cpu((__force __le32)
					  uheader_wifi8.common_header.payload_size);
		min_header_size = sizeof(uheader_wifi8);
	} else {
		memcpy(&uheader_wifi7, data, sizeof(uheader_wifi7));
		header_len = u32_get_bits(get_unaligned_le32(data), GENMASK(15, 8));
		payload_len = le16_to_cpu((__force __le16)
					  uheader_wifi7.capture_len);
		min_header_size = sizeof(uheader_wifi7);
	}

	data_len = (u64)header_len * sizeof(u32) + payload_len;
	if (param->data_sz < min_header_size ||
	    header_len < min_header_size / sizeof(u32) ||
	    data_len > U32_MAX || data_len > param->data_sz) {
		ath12k_dbg(ar->ab, ATH12K_DBG_WIFI_RADAR, "wifi radar : size check failed, so drop");
		goto drop;
	}

	rec_len_64 = sizeof(hdr) + data_len + sizeof(tail);
	if (rec_len_64 > ar->ab->hw_params->wifi_radar_stream_buf_size) {
		ath12k_dbg(ar->ab, ATH12K_DBG_WIFI_RADAR,
			   "wifi radar bad dbr len dw %u cap %u buf %u\n",
			   header_len, payload_len, param->data_sz);
		goto drop;
	}
	rec_len = rec_len_64;

	hdr.start_magic_num = cpu_to_le32(ATH12K_WIFI_RADAR_START_MAGIC);
	hdr.vendorid = cpu_to_le32(ATH12K_WIFI_RADAR_VENDOR_ID);
	hdr.metadata_version = ATH12K_WIFI_RADAR_META_VERSION;
	hdr.data_version = ATH12K_WIFI_RADAR_DATA_VERSION;
	hdr.chip_type = ATH12K_WIFI_RADAR_CHIP_TYPE;
	hdr.pltform_type = ATH12K_WIFI_RADAR_PLATFORM;
	hdr.metadata_len = cpu_to_le32(sizeof(hdr));
	hdr.host_real_ts = cpu_to_le64(ktime_get_real_ns());
	hdr.fw_timestamp_us = meta->timestamp_us;
	/* phy_mode is truncated to u8 as in the prop record format */
	hdr.phy_mode = le32_to_cpu(meta->phy_mode);
	hdr.prim20_chan = cpu_to_le16(le32_to_cpu(meta->chan_mhz));
	hdr.center_freq1 = cpu_to_le16(le32_to_cpu(meta->band_center_freq1));
	hdr.center_freq2 = cpu_to_le16(le32_to_cpu(meta->band_center_freq2));
	hdr.tx_chain_mask = cpu_to_le16(le32_to_cpu(meta->tx_chain_mask));
	hdr.rx_chain_mask = cpu_to_le16(le32_to_cpu(meta->rx_chain_mask));
	hdr.num_ltf_tx = meta->num_ltf_tx;
	hdr.num_skip_ltf_rx = meta->num_skip_ltf_rx;
	hdr.num_ltf_accumulation = meta->num_ltf_accumulation;

	spin_lock_bh(&wr->cal_lock);
	if (wr->cal.valid) {
		hdr.cal_num_ltf_tx = cpu_to_le32(wr->cal.num_ltf_tx);
		hdr.cal_num_skip_ltf_rx = cpu_to_le32(wr->cal.num_skip_ltf_rx);
		hdr.cal_num_ltf_accumulation =
			cpu_to_le32(wr->cal.num_ltf_accumulation);
		hdr.cal_band_center_freq =
			cpu_to_le16(wr->cal.band_center_freq);
		for (t = 0; t < ATH12K_WIFI_RADAR_MAX_CHAINS; t++)
			memcpy(hdr.cal_status[t], wr->cal.status[t],
			       ATH12K_WIFI_RADAR_MAX_CHAINS);
	}
	spin_unlock_bh(&wr->cal_lock);

	/* Stage the record and commit it with a single relay_write() so that
	 * a record is never split across sub-buffers. There is no flush per
	 * record and readers consume partially filled sub-buffers, so the
	 * relay offset must only advance once the record is fully copied,
	 * which relay_write() guarantees and relay_reserve() does not. When
	 * all sub-buffers are full relay drops the record silently.
	 */
	spin_lock_bh(&wr->relay_lock);
	memcpy(wr->scratch, &hdr, sizeof(hdr));
	memcpy(wr->scratch + sizeof(hdr), data, data_len);
	memcpy(wr->scratch + sizeof(hdr) + data_len, &tail, sizeof(tail));
	relay_write(wr->rfs, wr->scratch, rec_len);
	spin_unlock_bh(&wr->relay_lock);

	atomic_inc(&wr->num_records);
	return ATH12K_CORRELATE_STATUS_RELEASE;

drop:
	atomic_inc(&wr->num_drops);
	return ATH12K_CORRELATE_STATUS_RELEASE;
}

/**
 * ath12k_wifi_radar_get_dbring_extn() - DBR ring of the Wi-Fi Radar module
 * @ar: radio
 *
 * Caller holds rcu_read_lock.
 *
 * Return: ring or NULL if Wi-Fi Radar is not enabled on @ar
 */
struct ath12k_dbring *ath12k_wifi_radar_get_dbring_extn(struct ath12k *ar)
{
	struct ath12k_wifi_radar_extn *wr;

	wr = rcu_dereference(ar->ar_extn.wifi_radar);
	if (!wr)
		return NULL;

	return &wr->rx_ring;
}

static struct dentry *
ath12k_wifi_radar_create_buf_file(const char *filename, struct dentry *parent,
				  umode_t mode, struct rchan_buf *buf,
				  int *is_global)
{
	struct dentry *buf_file;

	buf_file = debugfs_create_file(filename, mode, parent, buf,
				       &relay_file_operations);
	*is_global = 1;
	return buf_file;
}

static int ath12k_wifi_radar_remove_buf_file(struct dentry *dentry)
{
	debugfs_remove(dentry);

	return 0;
}

static struct rchan_callbacks ath12k_wifi_radar_relay_cb = {
	.create_buf_file = ath12k_wifi_radar_create_buf_file,
	.remove_buf_file = ath12k_wifi_radar_remove_buf_file,
};

static void ath12k_wifi_radar_free(struct ath12k_wifi_radar_extn *wr)
{
	struct ath12k *ar = wr->ar;

	if (wr->rfs)
		relay_close(wr->rfs);
	ath12k_dbring_srng_cleanup(ar, &wr->rx_ring);
	ath12k_dbring_buf_cleanup(ar, &wr->rx_ring);
	vfree(wr->scratch);
	kfree(wr);
}

static int ath12k_wifi_radar_pdev_init(struct ath12k *ar)
{
	struct ath12k_base *ab = ar->ab;
	struct ath12k_wifi_radar_extn *wr;
	struct ath12k_dbring_cap db_cap;
	int ret;

	lockdep_assert_held(&ath12k_wifi_radar_mutex);

	if (ath12k_wifi_radar_get_locked(ar))
		return 0;

	ret = ath12k_dbring_get_cap(ab, ar->pdev_idx,
				    WMI_CONFIG_MODULE_WIFI_RADAR, &db_cap);
	if (ret) {
		/* wifi_radar_todo: Better we add a new debug ID ATH12k_DBG_WIFI_RADAR
		 * and use the same for all debug prints
		 */
		ath12k_dbg(ab, ATH12K_DBG_WIFI_RADAR,
			   "no wifi radar dbr cap for pdev %d\n", ar->pdev_idx);
		return 0;
	}

	/* wifi_radar_todo: can we have wr as a static member of ath12k_extn
	 * similar to cfr under ath12k. That will make the code simpler wherever
	 * we access wr throughout the code. If keeping pointer and accessing
	 * based on RCU is intentional, we can retain as it is. Implementation
	 * choice
	 */
	/* Kept as an RCU pointer: the DBR release and cal event handlers run
	 * in atomic context and use a NULL pointer as "not initialized", which
	 * lets deinit unpublish the state and wait for readers before freeing.
	 */
	wr = kzalloc(sizeof(*wr), GFP_KERNEL);
	if (!wr)
		return -ENOMEM;

	wr->scratch = vmalloc(ab->hw_params->wifi_radar_stream_buf_size);
	if (!wr->scratch) {
		kfree(wr);
		return -ENOMEM;
	}

	wr->ar = ar;
	spin_lock_init(&wr->relay_lock);
	spin_lock_init(&wr->cal_lock);
	idr_init(&wr->rx_ring.bufs_idr);
	spin_lock_init(&wr->rx_ring.idr_lock);
	ath12k_wifi_radar_apply_caps(wr);

	/* wifi_radar_todo: the ring_num param passed here is 1, indicates cfr ring.
	 * For wifi_radar, this has to be 3.
	 * 0 is for specteal, 2 is used for CV upload feature. Update this to 3
	 */
	ret = ath12k_dbring_srng_setup(ar, &wr->rx_ring,
				       ATH12K_WIFI_RADAR_DBR_RING_NUM,
				       db_cap.min_elem);
	if (ret) {
		ath12k_warn(ab, "failed to setup wifi radar db ring: %d\n", ret);
		idr_destroy(&wr->rx_ring.bufs_idr);
		vfree(wr->scratch);
		kfree(wr);
		return ret;
	}

	ath12k_dbring_set_cfg(ar, &wr->rx_ring,
			      ATH12K_WIFI_RADAR_NUM_RESP_PER_EVENT,
			      ATH12K_WIFI_RADAR_EVENT_TIMEOUT_MS,
			      ath12k_wifi_radar_process_dbr);

	ret = ath12k_dbring_buf_setup(ar, &wr->rx_ring, &db_cap);
	if (ret) {
		ath12k_warn(ab, "failed to setup wifi radar db buffers: %d\n",
			    ret);
		goto err_free;
	}

	wr->rfs = relay_open("wifi_radar_dump", ar->debug.debugfs_pdev,
			     ab->hw_params->wifi_radar_stream_buf_size,
			     ab->hw_params->wifi_radar_num_stream_bufs,
			     &ath12k_wifi_radar_relay_cb, NULL);
	if (!wr->rfs) {
		ath12k_warn(ab, "failed to open wifi radar relay in pdev %d\n",
			    ar->pdev_idx);
		ret = -EINVAL;
		goto err_free;
	}

	/* Publish before FW is told about the ring, DBR release events can
	 * follow immediately.
	 */
	rcu_assign_pointer(ar->ar_extn.wifi_radar, wr);

	ret = ath12k_dbring_wmi_cfg_setup(ar, &wr->rx_ring,
					  WMI_CONFIG_MODULE_WIFI_RADAR);
	if (ret) {
		ath12k_warn(ab, "failed to setup wifi radar db ring cfg: %d\n",
			    ret);
		RCU_INIT_POINTER(ar->ar_extn.wifi_radar, NULL);
		synchronize_rcu();
		goto err_free;
	}

	wr->capable = true;
	ath12k_dbg(ab, ATH12K_DBG_WIFI_RADAR, "wifi radar enabled on pdev %d\n",
		   ar->pdev_idx);
	return 0;

err_free:
	ath12k_wifi_radar_free(wr);
	return ret;
}

/**
 * ath12k_wifi_radar_init_extn() - enable Wi-Fi Radar on all radios of @ab
 * @ab: SoC
 *
 * Idempotent: radios already initialized are skipped. A radio failing init
 * does not affect the others.
 *
 * Return: 0 or the error of the last failing radio
 */
int ath12k_wifi_radar_init_extn(struct ath12k_base *ab)
{
	struct ath12k *ar;
	int ret = 0, err, i;

	if (!test_bit(WMI_SERVICE_WIFI_RADAR_SUPPORT, ab->wmi_ab.svc_map))
		return 0;

	/* wifi_radar_todo: Add mem profile based enablement check as well
	 * similar to cfr_support/spectral_support in ath12k_mem_profile_based_param
	 */
	if (!ab->mem_params.wifi_radar_support)
		return 0;

	if (!(ath12k_wifi_radar_enable_bmap & BIT(ab->device_id)))
		return 0;

	/* wifi_radar_todo: extend ab->hw_params as well to store per psoc
	 * wifi radar support/num streambufs/sizeof streamfs bufs/dma hdr size.
	 * Refer cfr specific fields: cfr_support, cfr_dma_hdr_size,
	 * cfr_num_stream_bufs, cfr_stream_buf_size under ath12k_hw_params.
	 * Ensure to check hw_params.wifi_radar_support here before starting the
	 * pdev init
	 */
	if (!ab->hw_params->wifi_radar_support)
		return 0;

	mutex_lock(&ath12k_wifi_radar_mutex);
	for (i = 0; i < ab->num_radios; i++) {
		ar = ab->pdevs[i].ar;
		if (!ar)
			continue;

		err = ath12k_wifi_radar_pdev_init(ar);
		if (err) {
			ath12k_warn(ab, "failed to init wifi radar for pdev %d: %d\n",
				    i, err);
			ret = err;
		}
	}
	mutex_unlock(&ath12k_wifi_radar_mutex);

	return ret;
}

/**
 * ath12k_wifi_radar_deinit_extn() - disable Wi-Fi Radar on all radios of @ab
 * @ab: SoC
 *
 * Idempotent, safe to call when init never ran.
 */
void ath12k_wifi_radar_deinit_extn(struct ath12k_base *ab)
{
	struct ath12k_wifi_radar_extn *wr;
	struct ath12k *ar;
	int i;

	mutex_lock(&ath12k_wifi_radar_mutex);
	for (i = 0; i < ab->num_radios; i++) {
		ar = ab->pdevs[i].ar;
		if (!ar)
			continue;

		wr = ath12k_wifi_radar_get_locked(ar);
		if (!wr)
			continue;

		RCU_INIT_POINTER(ar->ar_extn.wifi_radar, NULL);
		/* Wait for DBR/cal handlers still using wr */
		synchronize_rcu();

		ath12k_dbg(ab, ATH12K_DBG_WIFI_RADAR,
			   "wifi radar pdev %d deinit records %d drops %d\n",
			   i, atomic_read(&wr->num_records),
			   atomic_read(&wr->num_drops));
		ath12k_wifi_radar_free(wr);
	}
	mutex_unlock(&ath12k_wifi_radar_mutex);
}

static int ath12k_wifi_radar_send_cmd(struct ath12k *ar,
				      const struct ath12k_wmi_wifi_radar_cmd_fixed_param *arg)
{
	struct ath12k_wmi_pdev *wmi = ar->wmi;
	struct ath12k_wmi_wifi_radar_cmd_fixed_param *cmd;
	struct sk_buff *skb;
	int ret;

	skb = ath12k_wmi_alloc_skb(wmi->wmi_ab, sizeof(*cmd));
	if (!skb)
		return -ENOMEM;

	cmd = (struct ath12k_wmi_wifi_radar_cmd_fixed_param *)skb->data;
	*cmd = *arg;
	cmd->tlv_header =
		ath12k_wmi_tlv_cmd_hdr(WMI_TAG_PDEV_ENABLE_WIFI_RADAR_CMD,
				       sizeof(*cmd));

	ath12k_dbg(ar->ab, ATH12K_DBG_WIFI_RADAR,
		   "wifi radar cmd pdev %u op %u tx 0x%x rx 0x%x ltf %u/%u/%u bw %u period %u\n",
		   le32_to_cpu(cmd->pdev_id), le32_to_cpu(cmd->capture_calibrate),
		   le32_to_cpu(cmd->tx_chain_mask), le32_to_cpu(cmd->rx_chain_mask),
		   le32_to_cpu(cmd->num_ltf_tx), le32_to_cpu(cmd->num_skip_ltf_rx),
		   le32_to_cpu(cmd->num_ltf_accumulation), le32_to_cpu(cmd->bw),
		   le32_to_cpu(cmd->capture_interval_ms));

	ret = ath12k_wmi_cmd_send(wmi, skb, WMI_PDEV_ENABLE_WIFI_RADAR_CMDID);
	if (ret) {
		ath12k_warn(ar->ab, "failed to send wifi radar cmd: %d\n", ret);
		dev_kfree_skb(skb);
	}

	return ret;
}

struct ath12k_wifi_radar_req {
	u8 cmd;
	u32 tx_mask;
	u32 rx_mask;
	u32 num_ltf_tx;
	u32 num_skip_ltf_rx;
	u32 num_ltf_accum;
	u8 bw;
	u32 period_ms;
};

static int ath12k_wifi_radar_validate_common(struct ath12k *ar,
					     const struct ath12k_wifi_radar_req *req,
					     const struct ath12k_wifi_radar_cal *cal,
					     const struct ath12k_wifi_radar_limits *l)
{
	struct ath12k_base *ab = ar->ab;

	if (req->bw >= ATH12K_WIFI_RADAR_PKT_BW_MAX ||
	    req->bw == ATH12K_WIFI_RADAR_PKT_BW_320) {
		ath12k_warn(ab, "wifi radar: unsupported bw %u\n", req->bw);
		return -EINVAL;
	}

	/* channel_bw is 0 (20 MHz) until the first cal event */
	if (req->bw > cal->channel_bw) {
		ath12k_warn(ab, "wifi radar: bw %u exceeds channel bw %u used for cal\n",
			    req->bw, cal->channel_bw);
		return -EINVAL;
	}

	if (req->num_ltf_tx > l->max_num_ltf_tx ||
	    req->num_skip_ltf_rx > l->max_num_skip_ltf_rx ||
	    req->num_ltf_accum > l->max_num_ltf_accum_exp) {
		ath12k_warn(ab, "wifi radar: ltf params %u/%u/%u exceed max %u/%u/%u\n",
			    req->num_ltf_tx, req->num_skip_ltf_rx,
			    req->num_ltf_accum, l->max_num_ltf_tx,
			    l->max_num_skip_ltf_rx, l->max_num_ltf_accum_exp);
		return -EINVAL;
	}

	if ((1U << req->num_ltf_accum) + req->num_skip_ltf_rx >= req->num_ltf_tx) {
		ath12k_warn(ab, "wifi radar: 2^accum %u + skip %u must be less than num_ltf_tx %u\n",
			    req->num_ltf_accum, req->num_skip_ltf_rx,
			    req->num_ltf_tx);
		return -EINVAL;
	}

	return 0;
}

static int ath12k_wifi_radar_validate_capture(struct ath12k *ar,
					      const struct ath12k_wifi_radar_req *req,
					      const struct ath12k_wifi_radar_cal *cal,
					      const struct ath12k_wifi_radar_limits *l)
{
	struct ath12k_base *ab = ar->ab;
	unsigned long rx = req->rx_mask;
	u32 tx_pos, r;

	if (req->period_ms &&
	    (req->period_ms < ATH12K_WIFI_RADAR_PERIOD_MIN_MS ||
	     req->period_ms > ATH12K_WIFI_RADAR_PERIOD_MAX_MS)) {
		ath12k_warn(ab, "wifi radar: period %u ms out of range\n",
			    req->period_ms);
		return -EINVAL;
	}

	if (!req->tx_mask || hweight32(req->tx_mask) != 1 ||
	    __ffs(req->tx_mask) >= ATH12K_WIFI_RADAR_MAX_CHAINS) {
		ath12k_warn(ab, "wifi radar: tx chainmask 0x%x must be a single chain\n",
			    req->tx_mask);
		return -EINVAL;
	}
	tx_pos = __ffs(req->tx_mask);

	if (!req->rx_mask ||
	    req->rx_mask & ~GENMASK(ATH12K_WIFI_RADAR_MAX_CHAINS - 1, 0) ||
	    hweight32(req->rx_mask) > l->max_num_rx_chain) {
		ath12k_warn(ab, "wifi radar: invalid rx chainmask 0x%x (max %u chains)\n",
			    req->rx_mask, l->max_num_rx_chain);
		return -EINVAL;
	}

	if (l->best_isolated_chain_pair_sel &&
	    ((tx_pos > 0 && (req->rx_mask & BIT(tx_pos - 1))) ||
	     (req->rx_mask & BIT(tx_pos + 1)))) {
		ath12k_warn(ab, "wifi radar: rx chain adjacent to tx chain %u not allowed\n",
			    tx_pos);
		return -EINVAL;
	}

	for_each_set_bit(r, &rx, ATH12K_WIFI_RADAR_MAX_CHAINS) {
		if (!cal->status[tx_pos][r]) {
			ath12k_warn(ab, "wifi radar: tx %u rx %u not calibrated\n",
				    tx_pos, r);
			return -EINVAL;
		}
	}

	return 0;
}

static int ath12k_wifi_radar_reply_status(struct wiphy *wiphy,
					  const struct ath12k_wifi_radar_cal *cal)
{
	struct sk_buff *skb;

	skb = cfg80211_vendor_cmd_alloc_reply_skb(wiphy, NLMSG_DEFAULT_SIZE);
	if (!skb)
		return -ENOMEM;

	if (nla_put_u8(skb, ATH12K_WIFI_RADAR_ATTR_CAL_VALID, cal->valid) ||
	    nla_put_u64_64bit(skb, ATH12K_WIFI_RADAR_ATTR_CAL_TS, cal->host_ts,
			      ATH12K_WIFI_RADAR_ATTR_PAD) ||
	    nla_put_u8(skb, ATH12K_WIFI_RADAR_ATTR_CAL_PKT_BW, cal->pkt_bw) ||
	    nla_put_u8(skb, ATH12K_WIFI_RADAR_ATTR_CAL_CHAN_BW, cal->channel_bw) ||
	    nla_put_u32(skb, ATH12K_WIFI_RADAR_ATTR_CAL_CENTER_FREQ,
			cal->band_center_freq) ||
	    nla_put_u32(skb, ATH12K_WIFI_RADAR_ATTR_CAL_NUM_LTF_TX,
			cal->num_ltf_tx) ||
	    nla_put_u32(skb, ATH12K_WIFI_RADAR_ATTR_CAL_NUM_SKIP_LTF_RX,
			cal->num_skip_ltf_rx) ||
	    nla_put_u32(skb, ATH12K_WIFI_RADAR_ATTR_CAL_NUM_LTF_ACCUM_EXP,
			cal->num_ltf_accumulation) ||
	    nla_put(skb, ATH12K_WIFI_RADAR_ATTR_CAL_MATRIX, sizeof(cal->status),
		    cal->status)) {
		kfree_skb(skb);
		return -ENOBUFS;
	}

	return cfg80211_vendor_cmd_reply(skb);
}

static int ath12k_wifi_radar_get_u32(struct nlattr **tb, int attr, u32 *val)
{
	if (!tb[attr])
		return -EINVAL;

	*val = nla_get_u32(tb[attr]);
	return 0;
}

/**
 * ath12k_vendor_wifi_radar_config_extn() - vendor sub command 470
 * @wiphy: wiphy
 * @wdev: interface the command is issued on
 * @data: attributes
 * @data_len: attributes length
 *
 * Return: 0 on success, negative error code otherwise
 */
int ath12k_vendor_wifi_radar_config_extn(struct wiphy *wiphy,
					 struct wireless_dev *wdev,
					 const void *data, int data_len)
{
	struct nlattr *tb[ATH12K_WIFI_RADAR_ATTR_MAX + 1];
	struct ath12k_wmi_wifi_radar_cmd_fixed_param cmd = {};
	struct ath12k_wifi_radar_req req = {};
	struct ath12k_wifi_radar_limits limits;
	struct ath12k_wifi_radar_cal cal;
	struct ath12k_wifi_radar_extn *wr;
	struct ieee80211_vif *vif;
	struct ath12k_vif *ahvif;
	struct ath12k_link_vif *arvif;
	struct ath12k *ar;
	u32 cur_freq = 0;
	u8 link_id;
	int ret;

	ret = nla_parse(tb, ATH12K_WIFI_RADAR_ATTR_MAX, data, data_len,
			ath12k_wifi_radar_policy_extn, NULL);
	if (ret) {
		ath12k_err(NULL, "failed to parse wifi radar attributes: %d\n", ret);
		return ret;
	}

	if (!tb[ATH12K_WIFI_RADAR_ATTR_CMD])
		return -EINVAL;
	req.cmd = nla_get_u8(tb[ATH12K_WIFI_RADAR_ATTR_CMD]);

	vif = wdev_to_ieee80211_vif(wdev);
	if (!vif)
		return -EINVAL;

	ahvif = ath12k_vif_to_ahvif(vif);
	if (!ahvif)
		return -EINVAL;

	if (tb[ATH12K_WIFI_RADAR_ATTR_LINK_ID]) {
		link_id = nla_get_u8(tb[ATH12K_WIFI_RADAR_ATTR_LINK_ID]);
		if (link_id >= IEEE80211_MLD_MAX_NUM_LINKS)
			return -EINVAL;
		arvif = rcu_dereference_protected(ahvif->link[link_id],
						  lockdep_is_held(&wiphy->mtx));
	} else {
		arvif = &ahvif->deflink;
	}

	if (!arvif || !arvif->ar)
		return -ENOLINK;

	ar = arvif->ar;
	if (arvif->is_started)
		cur_freq = arvif->chanctx.def.center_freq1;

	mutex_lock(&ath12k_wifi_radar_mutex);

	wr = ath12k_wifi_radar_get_locked(ar);
	if (!wr || !wr->capable) {
		ret = -EINVAL;
		goto unlock;
	}

	spin_lock_bh(&wr->cal_lock);
	/* A cal result is only meaningful on the channel it was taken on */
	if (wr->cal.valid && cur_freq &&
	    wr->cal.band_center_freq != cur_freq) {
		ath12k_dbg(ar->ab, ATH12K_DBG_WIFI_RADAR,
			   "wifi radar cal at %u MHz stale on %u MHz, invalidated\n",
			   wr->cal.band_center_freq, cur_freq);
		memset(&wr->cal, 0, sizeof(wr->cal));
	}
	cal = wr->cal;
	limits = wr->limits;
	spin_unlock_bh(&wr->cal_lock);

	switch (req.cmd) {
	case ATH12K_WIFI_RADAR_CMD_GET_CAL_STATUS:
		ret = ath12k_wifi_radar_reply_status(wiphy, &cal);
		goto unlock;
	case ATH12K_WIFI_RADAR_CMD_CAPTURE_START:
		if (tb[ATH12K_WIFI_RADAR_ATTR_PERIOD_MS])
			req.period_ms =
				nla_get_u32(tb[ATH12K_WIFI_RADAR_ATTR_PERIOD_MS]);
		fallthrough;
	case ATH12K_WIFI_RADAR_CMD_RX_CAL:
		if (ath12k_wifi_radar_get_u32(tb, ATH12K_WIFI_RADAR_ATTR_TX_CHAINMASK,
					      &req.tx_mask) ||
		    ath12k_wifi_radar_get_u32(tb, ATH12K_WIFI_RADAR_ATTR_RX_CHAINMASK,
					      &req.rx_mask) ||
		    ath12k_wifi_radar_get_u32(tb, ATH12K_WIFI_RADAR_ATTR_NUM_LTF_TX,
					      &req.num_ltf_tx) ||
		    ath12k_wifi_radar_get_u32(tb, ATH12K_WIFI_RADAR_ATTR_NUM_SKIP_LTF_RX,
					      &req.num_skip_ltf_rx) ||
		    ath12k_wifi_radar_get_u32(tb, ATH12K_WIFI_RADAR_ATTR_NUM_LTF_ACCUM_EXP,
					      &req.num_ltf_accum) ||
		    !tb[ATH12K_WIFI_RADAR_ATTR_BW]) {
			ath12k_warn(ar->ab, "wifi radar: missing mandatory attributes\n");
			ret = -EINVAL;
			goto unlock;
		}
		req.bw = nla_get_u8(tb[ATH12K_WIFI_RADAR_ATTR_BW]);

		if (!req.tx_mask || !req.rx_mask) {
			ret = -EINVAL;
			goto unlock;
		}

		ret = ath12k_wifi_radar_validate_common(ar, &req, &cal, &limits);
		if (ret)
			goto unlock;

		if (req.cmd == ATH12K_WIFI_RADAR_CMD_CAPTURE_START) {
			ret = ath12k_wifi_radar_validate_capture(ar, &req, &cal,
								 &limits);
			if (ret)
				goto unlock;
			cmd.capture_interval_ms = cpu_to_le32(req.period_ms);
		}

		cmd.tx_chain_mask = cpu_to_le32(req.tx_mask);
		cmd.rx_chain_mask = cpu_to_le32(req.rx_mask);
		cmd.num_ltf_tx = cpu_to_le32(req.num_ltf_tx);
		cmd.num_skip_ltf_rx = cpu_to_le32(req.num_skip_ltf_rx);
		cmd.num_ltf_accumulation = cpu_to_le32(req.num_ltf_accum);
		cmd.bw = cpu_to_le32(req.bw);
		break;
	case ATH12K_WIFI_RADAR_CMD_CAPTURE_STOP:
	case ATH12K_WIFI_RADAR_CMD_TX_CAL:
		break;
	default:
		ret = -EINVAL;
		goto unlock;
	}

	cmd.pdev_id = cpu_to_le32(ar->pdev->pdev_id);
	cmd.capture_calibrate = cpu_to_le32(req.cmd);

	ret = ath12k_wifi_radar_send_cmd(ar, &cmd);
	if (ret)
		goto unlock;

	if (req.cmd == ATH12K_WIFI_RADAR_CMD_CAPTURE_START)
		wr->capture_active = true;
	else if (req.cmd == ATH12K_WIFI_RADAR_CMD_CAPTURE_STOP)
		wr->capture_active = false;

unlock:
	mutex_unlock(&ath12k_wifi_radar_mutex);
	return ret;
}
