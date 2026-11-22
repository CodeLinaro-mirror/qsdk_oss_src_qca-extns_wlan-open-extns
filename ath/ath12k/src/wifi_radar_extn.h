/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#ifndef ATH12K_WIFI_RADAR_EXTN_H
#define ATH12K_WIFI_RADAR_EXTN_H

#include <linux/types.h>
#include <linux/compiler.h>

struct ath12k;
struct ath12k_base;
struct ath12k_dbring;
struct sk_buff;
struct wiphy;
struct wireless_dev;
struct nla_policy;

#define ATH12K_WIFI_RADAR_MAX_CHAINS				8

/**
 * enum ath12k_wifi_radar_cmd - capture_calibrate values of the enable cmd
 * @ATH12K_WIFI_RADAR_CMD_CAPTURE_STOP: stop periodic/one-shot capture
 * @ATH12K_WIFI_RADAR_CMD_CAPTURE_START: start capture
 * @ATH12K_WIFI_RADAR_CMD_RX_CAL: run rx calibration for the given chains
 * @ATH12K_WIFI_RADAR_CMD_TX_CAL: run FW internal tx calibration
 * @ATH12K_WIFI_RADAR_CMD_GET_CAL_STATUS: host only, read cached cal result
 */
enum ath12k_wifi_radar_cmd {
	ATH12K_WIFI_RADAR_CMD_CAPTURE_STOP = 0,
	ATH12K_WIFI_RADAR_CMD_CAPTURE_START = 1,
	ATH12K_WIFI_RADAR_CMD_RX_CAL = 2,
	ATH12K_WIFI_RADAR_CMD_TX_CAL = 3,
	ATH12K_WIFI_RADAR_CMD_GET_CAL_STATUS = 4,
};

/**
 * enum ath12k_wifi_radar_pkt_bw - packet bandwidth used for capture/cal
 */
enum ath12k_wifi_radar_pkt_bw {
	ATH12K_WIFI_RADAR_PKT_BW_20 = 0,
	ATH12K_WIFI_RADAR_PKT_BW_40 = 1,
	ATH12K_WIFI_RADAR_PKT_BW_80 = 2,
	ATH12K_WIFI_RADAR_PKT_BW_160 = 3,
	ATH12K_WIFI_RADAR_PKT_BW_320 = 4,
	ATH12K_WIFI_RADAR_PKT_BW_MAX,
};

/**
 * enum ath12k_wifi_radar_vendor_attr - attributes of sub command 470
 * @ATH12K_WIFI_RADAR_ATTR_CMD: u8, enum ath12k_wifi_radar_cmd
 * @ATH12K_WIFI_RADAR_ATTR_LINK_ID: u8, MLO link to run the command on
 * @ATH12K_WIFI_RADAR_ATTR_TX_CHAINMASK: u32
 * @ATH12K_WIFI_RADAR_ATTR_RX_CHAINMASK: u32
 * @ATH12K_WIFI_RADAR_ATTR_NUM_LTF_TX: u32
 * @ATH12K_WIFI_RADAR_ATTR_NUM_SKIP_LTF_RX: u32
 * @ATH12K_WIFI_RADAR_ATTR_NUM_LTF_ACCUM_EXP: u32, accumulation exponent
 * @ATH12K_WIFI_RADAR_ATTR_BW: u8, enum ath12k_wifi_radar_pkt_bw
 * @ATH12K_WIFI_RADAR_ATTR_PERIOD_MS: u32, 0 = one shot
 * @ATH12K_WIFI_RADAR_ATTR_CAL_TS: u64, host real time (ns) of last cal event
 * @ATH12K_WIFI_RADAR_ATTR_CAL_PKT_BW: u8
 * @ATH12K_WIFI_RADAR_ATTR_CAL_CHAN_BW: u8
 * @ATH12K_WIFI_RADAR_ATTR_CAL_CENTER_FREQ: u32
 * @ATH12K_WIFI_RADAR_ATTR_CAL_NUM_LTF_TX: u32
 * @ATH12K_WIFI_RADAR_ATTR_CAL_NUM_SKIP_LTF_RX: u32
 * @ATH12K_WIFI_RADAR_ATTR_CAL_NUM_LTF_ACCUM_EXP: u32
 * @ATH12K_WIFI_RADAR_ATTR_CAL_MATRIX: binary u8[8][8], [tx][rx] 0/1
 * @ATH12K_WIFI_RADAR_ATTR_PAD: padding for u64 attributes
 * @ATH12K_WIFI_RADAR_ATTR_CAL_VALID: u8, 1 when a cal result is cached
 */
enum ath12k_wifi_radar_vendor_attr {
	ATH12K_WIFI_RADAR_ATTR_INVALID = 0,
	ATH12K_WIFI_RADAR_ATTR_CMD = 1,
	ATH12K_WIFI_RADAR_ATTR_LINK_ID = 2,
	ATH12K_WIFI_RADAR_ATTR_TX_CHAINMASK = 3,
	ATH12K_WIFI_RADAR_ATTR_RX_CHAINMASK = 4,
	ATH12K_WIFI_RADAR_ATTR_NUM_LTF_TX = 5,
	ATH12K_WIFI_RADAR_ATTR_NUM_SKIP_LTF_RX = 6,
	ATH12K_WIFI_RADAR_ATTR_NUM_LTF_ACCUM_EXP = 7,
	ATH12K_WIFI_RADAR_ATTR_BW = 8,
	ATH12K_WIFI_RADAR_ATTR_PERIOD_MS = 9,
	ATH12K_WIFI_RADAR_ATTR_CAL_TS = 10,
	ATH12K_WIFI_RADAR_ATTR_CAL_PKT_BW = 11,
	ATH12K_WIFI_RADAR_ATTR_CAL_CHAN_BW = 12,
	ATH12K_WIFI_RADAR_ATTR_CAL_CENTER_FREQ = 13,
	ATH12K_WIFI_RADAR_ATTR_CAL_NUM_LTF_TX = 14,
	ATH12K_WIFI_RADAR_ATTR_CAL_NUM_SKIP_LTF_RX = 15,
	ATH12K_WIFI_RADAR_ATTR_CAL_NUM_LTF_ACCUM_EXP = 16,
	ATH12K_WIFI_RADAR_ATTR_CAL_MATRIX = 17,
	ATH12K_WIFI_RADAR_ATTR_PAD = 18,
	ATH12K_WIFI_RADAR_ATTR_CAL_VALID = 19,

	/* keep last */
	ATH12K_WIFI_RADAR_ATTR_AFTER_LAST,
	ATH12K_WIFI_RADAR_ATTR_MAX = ATH12K_WIFI_RADAR_ATTR_AFTER_LAST - 1,
};

/* Upper bound of target pdevs advertising Wi-Fi Radar caps per SoC */
#define ATH12K_WIFI_RADAR_MAX_CAPS_ENTRIES			8

/**
 * struct ath12k_wifi_radar_caps_extn - per pdev Wi-Fi Radar limits
 * @pdev_id: target pdev id the entry belongs to
 * @ltf_valid: LTF limits were advertised by FW
 * @chain_valid: chain limits were advertised by FW
 * @max_num_ltf_tx: max LTFs transmitted
 * @max_num_skip_ltf_rx: max initial LTFs skipped on rx
 * @max_num_ltf_accum_exp: max accumulation exponent
 * @max_num_rx_chain: max rx chains in one capture
 * @best_isolated_chain_pair_sel: rx chains adjacent to tx are not allowed
 */
struct ath12k_wifi_radar_caps_extn {
	u32 pdev_id;
	bool ltf_valid;
	bool chain_valid;
	u32 max_num_ltf_tx;
	u32 max_num_skip_ltf_rx;
	u32 max_num_ltf_accum_exp;
	u32 max_num_rx_chain;
	bool best_isolated_chain_pair_sel;
};

/**
 * struct ath12k_wifi_radar_soc_caps_extn - caps advertised by FW per SoC
 * @num_entries: valid entries in @caps
 * @caps: one entry per target pdev id
 *
 * Filled from the service ready ext2 event (before any pdev exists) and the
 * Wi-Fi Radar capabilities event, consumed at pdev init.
 */
struct ath12k_wifi_radar_soc_caps_extn {
	u8 num_entries;
	struct ath12k_wifi_radar_caps_extn caps[ATH12K_WIFI_RADAR_MAX_CAPS_ENTRIES];
};

/* Per radio state, private to wifi_radar_extn.c */
struct ath12k_wifi_radar_extn;

extern const struct nla_policy ath12k_wifi_radar_policy_extn[];

int ath12k_wifi_radar_init_extn(struct ath12k_base *ab);
void ath12k_wifi_radar_deinit_extn(struct ath12k_base *ab);
struct ath12k_dbring *ath12k_wifi_radar_get_dbring_extn(struct ath12k *ar);
int ath12k_wifi_radar_parse_caps_extn(struct ath12k_base *ab,
				      const void *ptr, u16 len);
int ath12k_wifi_radar_cal_event_extn(struct ath12k_base *ab,
				     struct sk_buff *skb);
int ath12k_vendor_wifi_radar_config_extn(struct wiphy *wiphy,
					 struct wireless_dev *wdev,
					 const void *data, int data_len);

#endif /* ATH12K_WIFI_RADAR_EXTN_H */
