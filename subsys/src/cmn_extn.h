/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#ifndef CMN_EXTN_H
#define CMN_EXTN_H

#include <net/mac80211.h>
#include "../../../include/net/cfg80211.h"
#include "dfs_extn.h"

struct ieee802_11_elems;
enum ieee80211_conn_mode;
struct ieee80211_conn_settings;
struct sk_buff;
struct ieee80211_sub_if_data;
struct ieee80211_vif;
struct ieee80211_local;
struct link_sta_info;
struct ieee80211_supported_band;
struct ieee80211_link_sta;
struct ieee80211_rx_data;
struct ieee80211_rx_status;
struct wiphy;
typedef unsigned int __bitwise ieee80211_rx_result;
struct wireless_dev;
struct net_device;
struct sta_info;
struct ieee80211_bss_conf;
struct ieee80211_hw;
struct ieee80211_sta;
struct cfg80211_scan_request;
struct cfg80211_bss;
struct ieee80211_chanctx;
extern unsigned int mmeshsim;
struct notifier_block;

/**
 * enum ieee80211_diagnostic_sta_disconnect_reason - why a diagnostic-STA
 *	vif (&struct ieee80211_vif.diagnostic_sta) was disconnected
 *
 * @IEEE80211_DIAGNOSTIC_STA_DISCONNECT_CSA: a co-channel-context AP vif (or
 *	this vif's own Root AP, over the air) initiated a channel switch.
 * @IEEE80211_DIAGNOSTIC_STA_DISCONNECT_RADAR: DFS radar was detected on the
 *	co-channel-context AP's operating channel.
 * @IEEE80211_DIAGNOSTIC_STA_DISCONNECT_AWGN: AWGN/CW interference was
 *	detected on the co-channel-context AP's operating channel.
 * @IEEE80211_DIAGNOSTIC_STA_DISCONNECT_USERSPACE_CHANGE: userspace changed
 *	the co-channel-context AP's channel/bandwidth outside of CSA (e.g.
 *	NL80211_CMD_SET_CHANNEL).
 *
 * Passed to the driver via ieee80211_ops.notify_diagnostic_sta_disconnect()
 * so it can log/report the reason (e.g. to userspace via a vendor event)
 * for PRD R_STA_11-style requirements. PDEV-restart/SSR-triggered
 * disconnects are not covered here -- see the driver's own hw-restart path.
 */
enum ieee80211_diagnostic_sta_disconnect_reason {
	IEEE80211_DIAGNOSTIC_STA_DISCONNECT_CSA,
	IEEE80211_DIAGNOSTIC_STA_DISCONNECT_RADAR,
	IEEE80211_DIAGNOSTIC_STA_DISCONNECT_AWGN,
	IEEE80211_DIAGNOSTIC_STA_DISCONNECT_USERSPACE_CHANGE,
};

enum ieee80211_encrypt;
int ieee80211_skb_resize(struct ieee80211_sub_if_data *sdata,
                         struct sk_buff *skb,
                         int head_need,
                         enum ieee80211_encrypt encrypt);

#ifdef CPTCFG_QCN_EXTN_MESH_SUPPORT
#define MMESH_MON_RAW_TX_MAGIC 0x74
#define MESH_CAPS_VER1 0x8000
#define MESH_CAPS_BW_OFFSET 0
#define MESH_CAPS_NSS_OFFSET 4
#define MESH_CAPS_MODE_OFFSET 8
#define MESH_CAPS_NIBBLE_MASK 0xF
#define MESH_CAPS_MAX_NSS 8
#define MESH_CAPS_SHORT_SLOT 0x1000
#define MESH_CAPS_SHORT_PREAMBLE 0x2000
/* bit 14: when set, driver skips auto key-install — consumer manages key installation */
#define MESH_CAPS_SKIP_KEY_INSTALL 0x4000
/* bit 16: When set, indicates the peer is capable of MFP */
#define MESH_CAPS_PEER_CAP_MFP_CAPABLE 0x10000

/*
 * Per-peer key slot mapping for managed mesh.
 * Two per-peer keys are installed per negotiated combo:
 *   PSK-SHA256/CCMP-256: VAP source slots 0,1 -> peer slots 2,3
 *   PSK/CCMP:            VAP source slots 2,3 -> peer slots 2,3
 */
#define MANAGED_MESH_PEER_KEY_SLOT_A        2  /* default TX per-peer key slot */
#define MANAGED_MESH_PEER_KEY_SLOT_B        3  /* RX-only per-peer key slot */
#define MANAGED_MESH_VAP_CCMP256_KEY_BASE   0  /* VAP source base for PSK-SHA256/CCMP-256 */
#define MANAGED_MESH_VAP_CCMP_KEY_BASE      2  /* VAP source base for PSK/CCMP */

/*
 * Map a BSS GTK index to the corresponding pairwise peer key slot.
 *   GTK 0 (CCMP-256, even) -> slot 2 (SLOT_A)
 *   GTK 1 (CCMP-256, odd)  -> slot 3 (SLOT_B)
 *   GTK 2 (CCMP-128, even) -> slot 2 (SLOT_A)
 *   GTK 3 (CCMP-128, odd)  -> slot 3 (SLOT_B)
 */
static inline u8 managed_mesh_gtk_idx_to_peer_slot(u8 gtk_idx)
{
	return (gtk_idx & BIT(0)) ? MANAGED_MESH_PEER_KEY_SLOT_B
				  : MANAGED_MESH_PEER_KEY_SLOT_A;
}

/* Map a BSS GTK index to its fixed pairwise cipher.
 * GTK 0 and 1 use CCMP-256; GTK 2 and 3 use CCMP-128.
 */
static inline u32 managed_mesh_gtk_idx_to_cipher(u8 gtk_idx)
{
	return (gtk_idx < MANAGED_MESH_VAP_CCMP_KEY_BASE) ?
		WLAN_CIPHER_SUITE_CCMP_256 : WLAN_CIPHER_SUITE_CCMP;
}

/* mac80211 set_key accepts link_id = -1 only for pairwise keys (PTK is per-STA). */
#define MANAGED_MESH_SET_KEY_DEFAULT_LINK_ID	(-1)

#define MESH_PEER_MAX_LINKS 3

#define MESH_PEER_TIMEOUT_CNT 3			/* Peer inactivity timeout threshold */
#define MMESH_TX_META_HDR		16  /* sizeof(struct meta_hdr_s) */
#define MESH_TX_META_HDR_EXTN		6   /* sizeof(struct meta_hdr_extn) */
#define MESH_TX_META_HDR_ETH_OFFLOAD	(MMESH_TX_META_HDR + MESH_TX_META_HDR_EXTN)
#define MESH_PEER_INACTIVITY_PERIOD 20000	/* Peer inactivity timer in milliseconds */

#define MESH_AID_WORDS ((2008 + 31) / 32)  /* 63 words for 2008 AIDs */
#define MESH_RSN_IE_MAX_LEN	257		/* tag(1) + length(1) + body(up to 255) */

/* RSN Capabilities field bits (802.11-2020 Table 9-151, little-endian 16-bit) */
#define RSN_CAP_MFP_CAPABLE	BIT(7)
#define RSN_CAP_MFP_REQUIRED	BIT(6)

/* RSN IE field sizes (802.11-2020 Table 9-149) */
#define RSN_VERSION_LEN		2  /* RSN Version field */
#define RSN_SUITE_LEN		4  /* cipher/AKM suite: 3-byte OUI + 1-byte type */
#define RSN_SUITE_COUNT_LEN	2  /* pairwise/AKM suite count field */
#define RSN_CAP_LEN		2  /* RSN Capabilities field */

/**
 * enum ath12k_extn_vap_submode: VAP submode types for QCA WLAN vendor
 *
 * @IEEE80211_EXTN_VAP_SUBMODE_NONE: Default mode, no special submode applied.
 * @IEEE80211_EXTN_VAP_SUBMODE_MESH: VAP operates in mesh mode for mesh networking.
 * @IEEE80211_EXTN_VAP_SUBMODE_SCAN: VAP operates in scan mode, typically for offchannel scan.
 * @IEEE80211_EXTN_VAP_SUBMODE_ETH_OFFLOAD_MESH: VAP operates in eth offload mesh.
 * @IEEE80211_EXTN_VAP_SUBMODE_RAW_MODE_MESH: VAP operates in raw mode mesh.
 */
enum ieee80211_extn_vap_submode {
	IEEE80211_EXTN_VAP_SUBMODE_NONE = 0,
	IEEE80211_EXTN_VAP_SUBMODE_MESH = 1,
	IEEE80211_EXTN_VAP_SUBMODE_SCAN = 2,
	IEEE80211_EXTN_VAP_SUBMODE_ETH_OFFLOAD_MESH = 3,
	IEEE80211_EXTN_VAP_SUBMODE_RAW_MODE_MESH = 4,
};

#define IEEE80211_EXTN_VAP_IS_MESH_MODE(submode) \
	((submode) == IEEE80211_EXTN_VAP_SUBMODE_MESH || \
	 (submode) == IEEE80211_EXTN_VAP_SUBMODE_ETH_OFFLOAD_MESH || \
	 (submode) == IEEE80211_EXTN_VAP_SUBMODE_RAW_MODE_MESH)

/**
 * enum mesh_peer_preamble_type: Preamble type for mesh peer config
 *
 * @MESH_PREAMBLE_OFDM: OFDM preamble (802.11a)
 * @MESH_PREAMBLE_CCK: CCK preamble (802.11b)
 * @MESH_PREAMBLE_HT: HT preamble (802.11n)
 * @MESH_PREAMBLE_VHT: VHT preamble (802.11ac)
 * @MESH_PREAMBLE_HE: HE preaamble (802.11ax)
 * @MESH_PREAMBLE_EHT: EHT preamble (802.11be)
 */
enum mesh_peer_preamble_type {
	MESH_PREAMBLE_OFDM,
	MESH_PREAMBLE_CCK,
	MESH_PREAMBLE_HT,
	MESH_PREAMBLE_VHT,
	MESH_PREAMBLE_HE,
	MESH_PREAMBLE_EHT,
	MESH_PREAMBLE_MAX,
};

/**
 * enum mesh_peer_bw: Operating BW for mesh peer
 *
 * @MESH_BW_20: 20MHz operating BW
 * @MESH_BW_40: 40MHz operating BW
 * @MESH_BW_80: 80MHz operating BW
 * @MESH_BW_80_80: 80+80MHz operating BW
 * @MESH_BW_160: 160MHz operating BW
 * @MESH_BW_320: 320MHz operating BW
 */
enum mesh_peer_bw {
	MESH_BW_20,
	MESH_BW_40,
	MESH_BW_80,
	MESH_BW_80_80,
	MESH_BW_160,
	MESH_BW_320,
	MESH_BW_MAX,
};

/**
 * struct mesh_rsn_conf - RSN/WPA security policy for the managed mesh BSS.
 * Saved during ieee80211_mesh_ap_config_save() and used at beacon intersection
 * to gate peers based on their RSN IE. Fields are mode-agnostic (HT/VHT/HE/EHT).
 */
struct mesh_rsn_conf {
	u32 wpa_versions;      /* NL80211_WPA_VERSION_* bitmask; 0 = open */
	u32 pairwise_ciphers[NL80211_MAX_NR_CIPHER_SUITES]; /* local ciphers in preference order */
	u8  n_pairwise_ciphers;
	u32 akm_suites[NL80211_MAX_NR_AKM_SUITES];          /* local AKMs in preference order */
	u8  n_akm_suites;
	u8 *rsn_ie;            /* copy of local AP's RSN IE (tag+len+body); NULL if open */
	u16 rsn_ie_len;        /* total IE length: tag(1) + len(1) + body(up to 255) */
	u16 rsn_caps;          /* RSN Capabilities field, pre-parsed at AP setup time */
};

/**
 * struct mesh_akm_cipher_pref - One AKM/cipher combination used for
 * beacon intersection.
 * @akm:    AKM suite selector (WLAN_AKM_SUITE_*)
 * @cipher: Pairwise cipher suite selector (WLAN_CIPHER_SUITE_*)
 */
struct mesh_akm_cipher_pref {
	u32 akm;
	u32 cipher;
};

struct mesh_bss_conf {
	struct ieee80211_ht_cap *ht_cap;
	struct ieee80211_vht_cap *vht_cap;
	struct ieee80211_he_cap_elem *he_cap;
	struct ieee80211_he_6ghz_capa *he_6ghz_capa;
	struct ieee80211_eht_cap_elem *eht_cap;
	u8 eht_capa_len;
	u16 eml_cap;
	struct mesh_rsn_conf *rsn_conf;
};

/**
 * enum mesh_mld_upgrade_state - ML/EHT upgrade lifecycle for a managed mesh peer
 * @MESH_MLD_STATE_NOT_UPGRADED:            non-ML peer; no ML upgrade attempted
 * @MESH_MLD_STATE_UPGRADE_PENDING: ML-IE validated; WMI peer reassoc in flight;
 *                                  wifi7/wifi8 HW layer sends ml.enabled=1 but
 *                                  peer is not yet considered upgraded
 * @MESH_MLD_STATE_UPGRADED:        WMI peer reassoc confirmed by FW completion;
 *                                  peer is EHT/MLD; mld_mac is used for WMI
 */
enum mesh_mld_upgrade_state {
	MESH_MLD_STATE_NOT_UPGRADED = 0,
	MESH_MLD_STATE_UPGRADE_PENDING,
	MESH_MLD_STATE_UPGRADED,
};

/**
 * struct mesh_peer_mld_ctx - ML/EHT transition state for a managed mesh peer
 * @state: Current upgrade lifecycle state; tracks the three-phase transition
 *   from HE (NONE) through WMI-in-flight (UPGRADE_PENDING) to FW-confirmed
 *   EHT (UPGRADED); rolled back to NONE on WMI failure or timeout
 * @mld_mac: Peer MLD MAC address; configured at peer-add time for
 *   explicit EHT peers and confirmed/overwritten on first successful ML-IE
 *   parse; pre-upgrade peers with a mismatching MLD MAC set ml_ie_invalid;
 *   post-upgrade peers with a changed MLD MAC trigger disconnect
 * @ml_ie_invalid: Set when ML-IE parse fails or MLD MAC mismatches;
 *   informational flag surfaced via peer_dump
 * @ml_upgrade_failed: Set when a WMI peer re-association for ML upgrade fails
 *   or times out; state is rolled back to NONE
 */
struct mesh_peer_mld_ctx {
	enum mesh_mld_upgrade_state state;
	u8 mld_mac[ETH_ALEN];
	bool ml_ie_invalid;
	bool ml_upgrade_failed;
};

/**
 * struct mesh_peer_info - Mesh peer beacon intersection state
 *
 * Peer configuration (set at addlocalpeer, read-only thereafter):
 * @is_mesh_peer: True if this station is a configured mesh peer
 * @mesh_peer_phymode: Peer phymode
 * @mesh_peer_nss: Peer nss
 * @parse_beacon_install_key: Runtime copy of the flag from ieee80211_mesh_config_params_extn;
 *   when set, beacon intersection installs the VAP key on this peer
 *
 * Beacon tracking:
 * @beacon_ie_checksum: CRC32 checksum of critical IEs from last beacon
 * @beacon_miss_count: Number of consecutive missed beacons
 * @last_beacon_time: Timestamp of last received beacon (jiffies)
 *
 * Beacon intersection:
 * @intersection_done: True if initial intersection completed successfully
 * @peer_ht_restricted: TKIP pairwise cipher detected with HT-capable peer;
 *   HT caps are suppressed at beacon intersection per 802.11-2020 §10.3.3
 *   to fall back to legacy rates; the peer is not rejected.
 * @intersect_attempts: Total number of intersection attempts
 * @intersect_successes: Number of successful intersections
 * @cap_update_failures: Number of failed intersections (capability/driver level)
 * @cnt_cap_downgrade: Number of times the peer was disconnected due to a
 *   capability downgrade detected at beacon intersection; incremented before
 *   del_station is scheduled so the count survives until the station is freed
 *
 * RSN/security negotiation:
 * @peer_wpa_versions: NL80211_WPA_VERSION_* bitmask derived from peer RSN IE
 * @peer_ucast_cipher: WLAN_CIPHER_SUITE_* selected pairwise cipher from peer RSN IE
 * @peer_mcast_cipher: WLAN_CIPHER_SUITE_* group cipher from peer RSN IE
 * @peer_akm_suite: WLAN_AKM_SUITE_* from peer RSN IE
 * @key_installed: True after per-peer key has been successfully installed
 * @peer_rsn_ie: Raw copy of peer RSN IE bytes
 * @peer_rsn_ie_len: Length of peer_rsn_ie (0 if open)
 * @rsn_parse_failures: Number of RSN IE / security policy check failures;
 *   incremented each time beacon intersection fails the RSN gate; peer stays
 *   alive and intersection is retried on subsequent beacons
 * @cnt_combo_sha256_ccmp256: Number of times PSK-SHA256/CCMP-256 was selected
 * @cnt_combo_psk_ccmp: Number of times PSK/CCMP was selected
 * @cnt_legacy_zero_rsn: Number of times the peer's RSN IE had zero pairwise
 *   cipher count and zero AKM count, triggering the PSK/CCMP legacy fallback
 * @cnt_no_common_combo: Number of times no common (AKM, cipher) pair existed
 * @cnt_secured_no_peer_rsn: Number of times a secured local mesh accepted a peer
 *   whose beacon had no RSN IE (Day-0 Case 1)
 * @cnt_open_peer_rsn: Number of times an open local mesh accepted a peer
 *   whose beacon had an RSN IE (Day-0 Case 3)
 * @cnt_combo_open: Number of times both local and peer were open security
 *   (no RSN IE on either side — no cipher negotiation performed)
 *
 * MFP (protected management frames):
 * @peer_mfp_capable: Peer RSN caps MFP enabled bit
 * @peer_mfp_required: Peer RSN caps MFP required bit
 * @peer_caps_mfp_capability: MESH_CAPS_PEER_CAP_MFP_CAPABLE set at addlocalpeer time;
 *   read-only gate — never modified by beacon intersection
 * @cnt_mfp_legacy_bypass: #7 — peer_caps_mfp_capability clear, MFP off regardless of beacon
 * @cnt_mfp_beacon_no_mfpc: #8 — peer_caps_mfp_capability set but beacon MFPC absent
 * @cnt_mfp_enabled: #9 — peer_caps_mfp_capability and beacon MFPC both set, MFP on
 *
 * ML/EHT transition:
 * @mld: ML/EHT transition state; tracks ML-IE parse results, upgrade/downgrade
 *   lifecycle, and associated diagnostic flags
 */
struct mesh_peer_info {
	/* Peer configuration: set at addlocalpeer, read-only thereafter */
	bool is_mesh_peer;
	u32 mesh_peer_phymode;
	u32 mesh_peer_nss;
	bool parse_beacon_install_key;
	/* Beacon tracking */
	u32 beacon_ie_checksum;
	u8 beacon_miss_count;
	unsigned long last_beacon_time;
	/* Beacon intersection */
	bool intersection_done;
	bool peer_ht_restricted;
	u32 intersect_attempts;
	u32 intersect_successes;
	u32 cap_update_failures;
	u32 cnt_cap_downgrade;
	/* RSN/security negotiation */
	u32 peer_wpa_versions;
	u32 peer_ucast_cipher;
	u32 peer_mcast_cipher;
	u32 peer_akm_suite;
	bool key_installed;
	u8 peer_rsn_ie[MESH_RSN_IE_MAX_LEN];
	u16 peer_rsn_ie_len;
	u32 rsn_parse_failures;
	u32 cnt_combo_sha256_ccmp256;
	u32 cnt_combo_psk_ccmp;
	u32 cnt_legacy_zero_rsn;
	u32 cnt_no_common_combo;
	u32 cnt_secured_no_peer_rsn;
	u32 cnt_open_peer_rsn;
	u32 cnt_combo_open;
	/* MFP (protected management frames) */
	bool peer_mfp_capable;
	bool peer_mfp_required;
	bool peer_caps_mfp_capability;
	u32 cnt_mfp_legacy_bypass;
	u32 cnt_mfp_beacon_no_mfpc;
	u32 cnt_mfp_enabled;
	/* ML/EHT transition */
	struct mesh_peer_mld_ctx mld;
};

struct ieee80211_mesh_peer_info {
	u8 vap_mac[ETH_ALEN];
	u8 peer_link_mac[ETH_ALEN];
	u8 link_id;
	u64 caps;
	u16 puncture_bitmaps;
} __packed;

/**
 * struct ath12k_mesh_rada_params - RA→DA mapping entry for RADA test framework.
 * @da: Destination address as seen in the Ethernet header.
 * @ra: Next-hop RA to embed in the mesh meta header for this DA.
 */
struct ath12k_mesh_rada_params {
	u8 da[ETH_ALEN];
	u8 ra[ETH_ALEN];
} __packed;

struct ieee80211_mesh_config_params_extn {
	u8 cmd_type;
	u16 num_links;
	u8 peer_mld_mac[ETH_ALEN];
	struct ieee80211_mesh_peer_info peers[MESH_PEER_MAX_LINKS];
	u16 mesh_peer_timeout_cnt; /* Configurable peer inactivity timeout threshold */
	bool peer_cleanup_timer_enable;
	struct ath12k_mesh_rada_params rada;
	u8 default_key_idx; /* Default key index for Mesh Tx */
} __packed;

/**
 * struct ieee80211_mesh_getkey_params - Request parameters for GET_KEY command.
 * Binary layout must match userspace ieee80211_wlanconfig_mesh_getkey.
 *
 * @cmd_type: Must be ATH12K_EXTN_MESH_CONF_GET_KEY
 * @key_idx:  Key index to retrieve (0-3 for group keys, 0 for pairwise)
 * @link_id:  Link ID for MLO (-1 for non-MLO, 0-14 for MLO)
 * @peer_mac: Peer link MAC address (all-zero for group/GTK lookup)
 * @pairwise: 1 = pairwise key (PTK), 0 = group key (GTK/IGTK)
 */
struct ieee80211_mesh_getkey_params {
	u8  cmd_type;
	u8  key_idx;
	s8  link_id;
	u8  peer_mac[ETH_ALEN];
	u8  pairwise;
} __packed;
static_assert(sizeof(struct ieee80211_mesh_getkey_params) == 10,
	      "ABI size mismatch: ieee80211_mesh_getkey_params");

/**
 * struct ieee80211_mesh_key_info - Key information returned to userspace.
 *
 * @cipher:  Cipher suite selector (WLAN_CIPHER_SUITE_*)
 * @key_len: Length of key material in bytes
 * @key:     Raw key material (up to 32 bytes)
 * @seq_len: Length of sequence/PN in bytes (0 if not applicable)
 * @seq:     TX sequence number / packet number
 */
struct ieee80211_mesh_key_info {
	u32 cipher;
	u8  key_len;
	u8  key[32];
	u8  seq_len;
	u8  seq[16];
} __packed;
static_assert(sizeof(struct ieee80211_mesh_key_info) == 54,
	      "ABI size mismatch: ieee80211_mesh_key_info");
#endif /* CPTCFG_QCN_EXTN_MESH_SUPPORT */

struct bw240MHz_parameters_extn {
	struct ieee80211_240mhz_vendor_oper_extn *eht_240mhz_cap;
	u8 eht_240mhz_len;
};

struct link_station_parameters_extn {
	struct bw240MHz_parameters_extn params_240MHz;
};

struct ieee802_11_elems_extn {
	struct bw240MHz_parameters_extn params_240MHz;
	/* True when the peer advertised a valid QCN vendor IE. */
	bool qcn_node;
	/* VHT MCS 10/11 support advertised by the peer in the QCN IE (attr 0x02).
	 * true if the peer set the attribute value to 1.
	 */
	bool vht_mcs10_11_supp;
	/* HE 400ns SGI support from QCN IE attr 0x03.
	 * bit 0: peer supports RX 1xLTF + 0.4us GI
	 * bit 1: peer supports RX 2xLTF + 0.4us GI
	 */
	u8 he_400ns_sgi_supp;
	/* HE 2xLTF in 160/80+80 MHz support from QCN IE attr 0x04.
	 * Non-zero if peer supports 2xLTF in 160/80+80 MHz HE PPDUs.
	 */
	u8 he_2xltf_160_80p80_supp;
	u16 he_mcs_12_13_peer_cap;
	bool he_mcs_12_13_peer_cap_present;
	/* Board ID from QCN IE attr 0x10 (2-byte LE PCI device ID); 0 if absent. */
	u16 board_id;
};

struct ieee80211_bss_extn {
	struct bw240MHz_parameters_extn params_240MHz;
	/* VHT MCS 10/11 support advertised by the AP in its QCN IE. */
	bool vht_mcs10_11_supp;
	/* HE 400ns SGI support advertised by the AP in its QCN IE. */
	u8 he_400ns_sgi_supp;
	/* HE 2xLTF in 160/80+80 MHz support advertised by the AP. */
	u8 he_2xltf_160_80p80_supp;
};

struct ieee80211_bss_conf_extn {
#ifdef CPTCFG_QCN_EXTN_MESH_SUPPORT
	struct mesh_bss_conf mesh_bss_caps;
#endif /* CPTCFG_QCN_EXTN_MESH_SUPPORT */
};

struct ieee80211_if_ap_extn {
#ifdef CPTCFG_QCN_EXTN_MESH_SUPPORT
	struct timer_list mesh_peer_cleanup_timer;
	u16 num_mesh_peers;
	u32 mesh_peer_aid[MESH_AID_WORDS];  /* Bitmap for AID allocation */
	u16 mesh_peer_timeout_cnt; /* Configurable peer inactivity timeout threshold */
	bool mesh_peer_cleanup_timer_enabled; /* Runtime enable/disable of cleanup timer */
	u8 mesh_default_key_idx;
#endif /* CPTCFG_QCN_EXTN_MESH_SUPPORT */
};

struct ieee80211_sta_extn {
#ifdef CPTCFG_QCN_EXTN_MESH_SUPPORT
	struct mesh_peer_info peer_info;
	struct wiphy_work update_cap_wk; /* capability intersection + key installation */
	struct wiphy_work timeout_wk;
	struct wiphy_work deauth_rx_wk;  /* deferred cleanup on RX deauth/disassoc */
#endif /* CPTCFG_QCN_EXTN_MESH_SUPPORT */
};

struct ieee80211_240mhz_vendor_oper_extn {
	u8 ccfs1;
	u8 ccfs0;
	u16 punctured;
	u16 is5ghz240mhz          :1,
	    bfmess320mhz          :3,
	    numsound320mhz        :3,
	    nonofdmaulmumimo320mhz:1,
	    mubfmr320mhz          :1;
	u8 mcs_map_320mhz[3];
}__packed;

#ifndef CPTCFG_QCN_EXTN

static inline u8 *
ieee80211_add_qcn_vendor_ie_extn(struct sk_buff *skb,
				 struct ieee80211_bss_extn *bss_extn,
				 int  mode)
{
	return NULL;
}

static inline void
ieee80211_240mhz_cap_to_eht_cap_extn(struct ieee80211_sub_if_data *sdata,
				     struct link_sta_info *link_sta,
				     struct ieee80211_supported_band *sband,
				     const struct
				     ieee80211_240mhz_vendor_oper_extn
				     *eht_240mhz_cap)
{
	return;
}

static inline void
ieee80211_inform_bss_extn(struct cfg80211_bss *cbss,
			  struct ieee802_11_elems *elems)
{
	return;
}

static inline int
ieee802_11_parse_elems_vendor_qcn_extn(const u8 *pos, u8 elen,
				       struct ieee802_11_elems *elems)
{
	return -1;
}

static inline int
ieee802_11_determine_ap_chan_extn(const struct ieee802_11_elems *elems,
				  struct cfg80211_chan_def *chandef,
				  struct ieee80211_sub_if_data *sdata)
{
	/* If this function returns -1, then mode is forced to be
	 * IEEE80211_CONN_MODE_HE. Hence, return 0 to not alter the
	 * AP mode.
	 */
	return 0;
}

static inline size_t
ieee802_11_qcn_ie_len_extn(struct cfg80211_bss *cbss,
			   struct ieee80211_local *local)
{
	return 0;
}

static inline struct ieee80211_240mhz_vendor_oper_extn*
drv_get_240mhz_cap_extn(struct ieee80211_local *local,
			struct ieee80211_vif *vif,
			struct ieee80211_link_sta *link_sta)
{
	return NULL;
}

static inline int
ieee80211_validate_6ghz_chandef_extn(struct ieee80211_local *local,
				     struct ieee80211_vif *vif,
				     unsigned int link_id,
				     const struct cfg80211_chan_def *chandef,
				     enum ieee80211_ap_reg_power power_type)
{
	return 0;
}

static inline int
ieee80211_get_scan_radio_best_6ghz_pm_extn(struct ieee80211_local *local,
					   struct ieee80211_vif *vif,
					   u32 freq,
					   u32 center_freq,
					   u16 bw)
{
	return -EOPNOTSUPP;
}

static inline void
ieee80211_nol_regdom_change_locked_extn(struct ieee80211_local *local)
{
}

static inline void
ieee80211_bss_240mhz_to_sta_eht_cap_extn(struct ieee80211_sub_if_data *sdata,
					 struct link_sta_info *link_sta,
					 struct ieee80211_supported_band *sband,
					 struct cfg80211_bss *cbss)
{
	return;
}

static inline void
ieee80211_update_eht_cap_from_240mhz_nl(struct ieee80211_sub_if_data *sdata,
					struct link_sta_info *link_sta,
					struct ieee80211_supported_band *sband)
{
	return;
}

static inline void
ieee80211_modify_bw_limit_for_240mhz(bool is_5ghz,
				     struct ieee80211_conn_settings *conn)
{
	return;
}

static inline bool
ieee80211_qcn_5g_320mhz_csa_extn(struct ieee80211_sub_if_data *sdata,
				      const struct ieee802_11_elems *elems,
				      bool support_320,
				      struct cfg80211_chan_def *chandef)
{
	return false;
}

static inline void
ieee80211_scan_radio_do_open_extn(struct ieee80211_sub_if_data *sdata,
				  struct wireless_dev *wdev,
				  struct net_device *dev,
				  u32 *hw_reconf_flags)
{
	return;
}

static inline void
ieee80211_scan_radio_do_stop_extn(struct ieee80211_sub_if_data *sdata,
				  u32 *hw_reconf_flags)
{
	return;
}

static inline void
ieee80211_set_allow_scan_on_dfs_chan_extn(struct ieee80211_local *local, bool enable)
{
	return;
}

static inline int
ieee80211_clamp_scan_to_ap_channel_extn(struct ieee80211_sub_if_data *sdata,
					struct cfg80211_scan_request *req)
{
	return 0;
}

static inline bool
ieee80211_diagnostic_sta_blocks_bss_extn(struct ieee80211_sub_if_data *sdata,
					 struct cfg80211_bss *bss)
{
	return false;
}

static inline bool
ieee80211_diagnostic_sta_active_extn(struct ieee80211_local *local,
				     int target_radio_idx)
{
	return false;
}

static inline bool
ieee80211_any_ap_mon_vap_up_extn(struct ieee80211_local *local,
				 int target_radio_idx)
{
	return false;
}

static inline void
ieee80211_disconnect_diagnostic_sta_on_ctx_extn(struct ieee80211_local *local,
					        struct ieee80211_chanctx *ctx,
					        enum ieee80211_diagnostic_sta_disconnect_reason reason)
{
	return;
}

static inline void
drv_notify_diagnostic_sta_disconnect(struct ieee80211_local *local,
				     struct ieee80211_sub_if_data *sdata,
				     unsigned int link_id,
				     enum ieee80211_diagnostic_sta_disconnect_reason reason)
{
	return;
}

static inline bool
ieee80211_vht_11ng_enabled_extn(struct ieee80211_vif *vif,
				enum nl80211_band band)
{
	return false;
}
#else

#ifdef QCN_IE
u8 *
ieee80211_add_qcn_vendor_ie_extn(struct sk_buff *skb,
				 struct ieee80211_bss_extn *bss_extn,
				 enum ieee80211_conn_mode mode);
#else
static inline u8 *
ieee80211_add_qcn_vendor_ie_extn(struct sk_buff *skb,
				 struct ieee80211_bss_extn *bss_extn,
				 int mode)
{
	return NULL;
}
#endif /* QCN_IE */

void
ieee80211_240mhz_cap_to_eht_cap_extn(struct ieee80211_sub_if_data *sdata,
				     struct link_sta_info *link_sta,
				     struct ieee80211_supported_band *sband,
				     const struct
				     ieee80211_240mhz_vendor_oper_extn
				     *eht_240mhz_cap);

void
ieee80211_inform_bss_extn(struct cfg80211_bss *cbss,
			  struct ieee802_11_elems *elems);

int ieee802_11_parse_elems_vendor_qcn_extn(const u8 *pos, u8 elen,
					   struct ieee802_11_elems *elems);

int
ieee802_11_determine_ap_chan_extn(const struct ieee802_11_elems *elems,
				  struct cfg80211_chan_def *chandef,
				  struct ieee80211_sub_if_data *sdata);

#ifdef QCN_IE
size_t
ieee802_11_qcn_ie_len_extn(struct cfg80211_bss *cbss,
			   struct ieee80211_local *local);
#else
static inline size_t
ieee802_11_qcn_ie_len_extn(struct cfg80211_bss *cbss,
				   struct ieee80211_local *local)
{
	return 0;
}
#endif /* QCN_IE */

struct ieee80211_240mhz_vendor_oper_extn*
drv_get_240mhz_cap_extn(struct ieee80211_local *local,
			struct ieee80211_vif *vif,
			struct ieee80211_link_sta *link_sta);

int ieee80211_validate_6ghz_chandef_extn(struct ieee80211_local *local,
					 struct ieee80211_vif *vif,
					 unsigned int link_id,
					 const struct cfg80211_chan_def *chandef,
					 enum ieee80211_ap_reg_power power_type);

void ieee80211_nol_regdom_change_locked_extn(struct ieee80211_local *local);
int ieee80211_get_scan_radio_best_6ghz_pm_extn(struct ieee80211_local *local,
					  struct ieee80211_vif *vif,
				          u32 freq,
				          u32 center_freq,
				          u16 bw);

void
ieee80211_bss_240mhz_to_sta_eht_cap_extn(struct ieee80211_sub_if_data *sdata,
					 struct link_sta_info *link_sta,
					 struct ieee80211_supported_band *sband,
					 struct cfg80211_bss *cbss);

void
ieee80211_update_eht_cap_from_240mhz_nl(struct ieee80211_sub_if_data *sdata,
					struct link_sta_info *link_sta,
					struct ieee80211_supported_band *sband);

void ieee80211_modify_bw_limit_for_240mhz(bool is_5ghz,
					  struct ieee80211_conn_settings *conn);

bool ieee80211_qcn_5g_320mhz_csa_extn(struct ieee80211_sub_if_data *sdata,
				      const struct ieee802_11_elems *elems,
				      bool support_320,
				      struct cfg80211_chan_def *chandef);

void ieee80211_scan_radio_do_open_extn(struct ieee80211_sub_if_data *sdata,
				       struct wireless_dev *wdev,
				       struct net_device *dev,
				       u32 *hw_reconf_flags);

void ieee80211_scan_radio_do_stop_extn(struct ieee80211_sub_if_data *sdata,
				       u32 *hw_reconf_flags);

void ieee80211_set_allow_scan_on_dfs_chan_extn(struct ieee80211_local *local, bool enable);

int
ieee80211_clamp_scan_to_ap_channel_extn(struct ieee80211_sub_if_data *sdata,
					struct cfg80211_scan_request *req);

bool
ieee80211_diagnostic_sta_blocks_bss_extn(struct ieee80211_sub_if_data *sdata,
					 struct cfg80211_bss *bss);

bool
ieee80211_diagnostic_sta_active_extn(struct ieee80211_local *local,
				     int target_radio_idx);

bool
ieee80211_any_ap_mon_vap_up_extn(struct ieee80211_local *local,
				 int target_radio_idx);

void
ieee80211_disconnect_diagnostic_sta_on_ctx_extn(struct ieee80211_local *local,
						struct ieee80211_chanctx *ctx,
						enum ieee80211_diagnostic_sta_disconnect_reason reason);

void
drv_notify_diagnostic_sta_disconnect(struct ieee80211_local *local,
				     struct ieee80211_sub_if_data *sdata,
				     unsigned int link_id,
				     enum ieee80211_diagnostic_sta_disconnect_reason reason);

bool ieee80211_vht_11ng_enabled_extn(struct ieee80211_vif *vif,
				     enum nl80211_band band);

#ifdef CPTCFG_QCN_EXTN_MESH_SUPPORT
int  ieee80211_is_mesh_peer(struct ieee80211_sta *sta);
void ieee80211_mark_mmesh_frame(struct ieee80211_rx_status *status);
int
ieee80211_mesh_ap_config_save(struct cfg80211_ap_settings *params,
			      struct ieee80211_bss_conf *link_conf);

int
ieee80211_vendor_mesh_add_local_peer(struct wiphy *wiphy,
				     struct ieee80211_vif *vif,
				     struct ieee80211_mesh_config_params_extn *mesh_params);

int
ieee80211_vendor_mesh_authorize_peer(struct wiphy *wiphy,
				     struct ieee80211_vif *vif,
				     const u8 *peer_addr);

int
ieee80211_vendor_mesh_set_default_key(struct wiphy *wiphy,
				      struct ieee80211_vif *vif,
				      u8 key_idx);

int
ieee80211_vendor_mesh_delete_local_peer(struct wiphy *wiphy,
					struct ieee80211_vif *vif,
					const u8 *peer_addr);

int
ieee80211_vendor_mesh_set_peer_timeout_cnt(struct wiphy *wiphy,
					   struct ieee80211_vif *vif,
					   u16 timeout_cnt);

void
ieee80211_free_mesh_vap_caps(struct ieee80211_bss_conf *bss_conf);

void
ieee80211_mesh_ap_setup(struct wireless_dev *wdev,
			struct ieee80211_sub_if_data *sdata,
			struct cfg80211_ap_settings *params,
			struct ieee80211_bss_conf *link_conf);

void
ieee80211_mesh_ap_cleanup(struct wireless_dev *wdev,
			  struct ieee80211_sub_if_data *sdata,
			  struct ieee80211_bss_conf *link_conf);

int
drv_mesh_peer_update_caps_extn(struct ieee80211_local *local,
			       struct ieee80211_sub_if_data *sdata,
			       struct sta_info *sta,
			       struct link_sta_info *link_sta);

bool ieee80211_skip_pn_check(struct ieee80211_rx_data *rx);
/* Mesh beacon intersection functions */
ieee80211_rx_result
ieee80211_process_mesh_peer_beacon(struct ieee80211_rx_data *rx);

ieee80211_rx_result
ieee80211_process_mesh_peer_deauth_disassoc(struct ieee80211_rx_data *rx);

void
ieee80211_mesh_init_peer_work(struct ieee80211_sub_if_data *sdata,
			      struct sta_info *sta_info);

void
ieee80211_mesh_peer_cleanup(struct wiphy *wiphy,
			    struct ieee80211_sub_if_data *sdata,
			    struct sta_info *sta_info);

void
ieee80211_mesh_peer_timeout_check(struct timer_list *t);

int
ieee80211_vendor_mesh_peer_timeout_en(struct wiphy *wiphy, struct ieee80211_vif *vif,
				      bool enable);

void
ieee80211_update_mesh_peer_caps_work(struct wiphy *wiphy, struct wiphy_work *work);

void
ieee80211_timeout_mesh_peer_work(struct wiphy *wiphy, struct wiphy_work *work);

int ieee80211_extn_get_key_material(struct ieee80211_vif *vif,
				    int link_id,
				    const u8 *peer_mac,
				    bool pairwise,
				    u8 key_idx,
				    u8 *out_key, u8 out_key_max,
				    u8 *out_key_len);

/**
 * struct ieee80211_vendor_mesh_ops - vendor mesh operation function pointers
 *
 * This structure contains function pointers for vendor mesh operations
 * that can be used by external modules to manage mesh peers.
 *
 * @add_local_peer: Add a local mesh peer with specified configuration
 * @authorize_peer: Authorize a mesh peer for data exchange
 * @delete_local_peer: Delete a local mesh peer
 * @get_key: Retrieve key material for a mesh peer
 */
struct ieee80211_vendor_mesh_ops {
       int (*add_local_peer)(struct wiphy *wiphy,
                             struct ieee80211_vif *vif,
                             struct ieee80211_mesh_config_params_extn *mesh_params);
       int (*authorize_peer)(struct wiphy *wiphy,
                             struct ieee80211_vif *vif,
                             const u8 *peer_addr);
       int (*delete_local_peer)(struct wiphy *wiphy,
                                struct ieee80211_vif *vif,
                                const u8 *peer_addr);
       int (*get_key)(struct wiphy *wiphy,
                      struct ieee80211_vif *vif,
                      const struct ieee80211_mesh_getkey_params *params,
                      struct ieee80211_mesh_key_info *key_info);
};

/**
 * ieee80211_get_vendor_mesh_ops - Get vendor mesh operations structure
 *
 * Returns a pointer to the ieee80211_vendor_mesh_ops structure containing
 * function pointers for mesh peer management operations.
 *
 * Return: Pointer to ieee80211_vendor_mesh_ops structure
 */
const struct ieee80211_vendor_mesh_ops *ieee80211_get_vendor_mesh_ops(void);

int
ieee80211_vendor_mesh_get_key(struct wiphy *wiphy,
			      struct ieee80211_vif *vif,
			      const struct ieee80211_mesh_getkey_params *params,
			      struct ieee80211_mesh_key_info *key_info);

void ieee80211_managed_mesh_propagate_gtk_update(struct ieee80211_sub_if_data *sdata,
						 u8 gtk_idx,
						 struct key_params *kp,
						 int link_id);

void ieee80211_managed_mesh_propagate_gtk_delete(struct ieee80211_sub_if_data *sdata,
						 u8 gtk_idx,
						 int link_id);

#endif /* CPTCFG_QCN_EXTN_MESH_SUPPORT */

#endif /* CPTCFG_QCN_EXTN */

/**
 * struct ieee80211_ops_extn - extension callbacks from mac80211 to the driver
 *
 * This structure contains various callbacks that the driver may
 * handle or, in some cases, must handle, for example to configure
 * the hardware to a new channel or to transmit a frame.
 *
 * @get_240mhz_cap_extn: Get the 240MHz Capability information of the STA,
 * 	from ath12K ahvif structure to be used by the mac80211 component during
 * 	the association of STA at the AP.
 * 	This 240MHz capability information is obtained from Vendor NL Event from
 * 	hostapd during association of the STA. Use this information to update
 * 	the EHT phy capability info of the STA in the mac80211.
 * @validate_6ghz_chandef_extn: Validate 6 GHz chandef/power-mode
 *	combination against extension-specific policy (for example,
 *	HW blocklist constraints).
 * @nol_regdom_change_locked_extn: Called from handle_band_custom() after
 *     per-channel regulatory processing completes for the 5 GHz band.
 *     The driver iterates all radios on the ieee80211_hw and restores
 *     each radio's NOL from its dump file if the country code matches.
 * @mesh_peer_update_caps_extn: When receiving beacons from the mesh peer, parse the
 * 	relevant elements and update the mesh peer capabilities. Send the peer assoc
 * 	WMI to update the existing peer capabilities to FW.
 * @vht_11ng_enabled: Return whether VHT 11ng is enabled for the VAP.
 */
struct ieee80211_ops_extn {
	struct ieee80211_240mhz_vendor_oper_extn*
	(*get_240mhz_cap_extn) (struct ieee80211_vif *vif,
				struct ieee80211_link_sta *link_sta);
	int (*validate_6ghz_chandef_extn)(struct ieee80211_hw *hw,
					  struct ieee80211_vif *vif,
					  unsigned int link_id,
					  const struct cfg80211_chan_def *chandef,
					  enum ieee80211_ap_reg_power power_type);
	void (*nol_regdom_change_locked_extn)(struct ieee80211_hw *hw);
	enum nl80211_regulatory_power_modes
		(*get_best_scan_radio_6ghz_power_mode)(struct ieee80211_hw *hw,
						       struct ieee80211_vif *vif,
						       u32 freq,
						       u32 center_freq,
						       u16 bw);
	bool (*vht_11ng_enabled)(struct ieee80211_vif *vif);
#ifdef CPTCFG_QCN_EXTN_MESH_SUPPORT
	int (*mesh_peer_update_caps_extn)(struct ieee80211_hw *hw,
					  struct ieee80211_vif *vif,
					  struct ieee80211_sta *sta,
					  struct ieee80211_link_sta *link_sta);
#endif /* CPTCFG_QCN_EXTN_MESH_SUPPORT */
};

/**
 * enum ieee80211_ext_mon_event_type_extn: event type pre/post rtap
 *
 * @IEEE80211_EXT_MON_PRE_RTAP: event type pre rtap addition
 * @IEEE80211_EXT_MON_POST_RTAP: event type post rtap addition
 */
enum ieee80211_ext_mon_event_type_extn {
	IEEE80211_EXT_MON_PRE_RTAP,
	IEEE80211_EXT_MON_POST_RTAP,
};

/**
 * struct ieee80211_ext_mon_rx_event_extn - Extended monitor RX notifier event
 * @mpdu: The raw MPDU SKB as captured by the driver.
 *        No radiotap header is prepended by the driver. The rx_status
 *        is stored in the SKB's control buffer (cb) and can be accessed
 *        via IEEE80211_SKB_RXCB(mpdu). If the listener forwards the
 *        frame to mac80211 via ieee80211_rx_ni(), mac80211 reads the
 *        rx_status from the cb and prepends the radiotap header.
 *
 *        The driver frees this SKB after srcu_notifier_call_chain()
 *        returns. Listeners that need to retain the frame MUST call
 *        skb_clone() inside the callback and take ownership of the
 *        clone; they must NOT free or hold a reference to @mpdu itself.
 *
 * @hw: Pointer to the ieee80211_hw instance this frame arrived on.
 *      This pointer is valid ONLY for the duration of the notifier
 *      callback. Listeners MUST NOT store this pointer in any global
 *      or persistent context for use after the callback returns -- doing
 *      so results in undefined behaviour as the hardware may be torn
 *      down at any time.
 *
 *      If a listener needs to reference the hardware beyond the
 *      callback lifetime (e.g. from a deferred work item), it must
 *      extract hw->wiphy->perm_addr during the callback and use that
 *      MAC address to look up the corresponding wiphy/ieee80211_hw
 *      safely at the point of use.
 *
 * Passed to every registered callback on the ext_mon RX SRCU notifier
 * chain. The chain fires from rxmon workqueue (process) context;
 * callbacks may sleep.
 */
struct ieee80211_ext_mon_rx_event_extn {
	struct sk_buff *mpdu;
	struct ieee80211_hw *hw;
};

/**
 * struct ieee80211_ext_mon_tx_event_extn - Extended monitor TX notifier event
 * @mpdu: Raw MPDU SKB (no radiotap; tx dev in mpdu->dev). Freed by the driver
 *        after the chain returns; listeners must skb_clone() to retain it.
 * @hw: ieee80211_hw the frame was transmitted on. Valid only during the
 *      callback; do not store it.
 * @sdata: ieee80211_sub_if_data backing the transmitting interface. Used to
 *       check IEEE80211_SDATA_EXT_TX_MONITOR_ENABLED and to source the event
 *       type from extn_tx_mon_evt_typ. Same lifetime constraints as @hw.
 *
 * Dispatched from txmon workqueue (process) context; callbacks may sleep.
 */
struct ieee80211_ext_mon_tx_event_extn {
	struct sk_buff *mpdu;
	struct ieee80211_hw *hw;
	struct ieee80211_sub_if_data *sdata;
};
#ifndef CPTCFG_QCN_EXTN
static inline bool
ieee80211_ext_mon_rx_notifier_has_listeners_extn(void)
{
	return false;
}

static inline int
ieee80211_ext_mon_rx_notifier_call_extn(enum ieee80211_ext_mon_event_type_extn type,
					struct ieee80211_ext_mon_rx_event_extn *event)
{
	return -1;
}
static inline bool
ieee80211_ext_mon_tx_notifier_has_listeners_extn(void)
{
	return false;
}
static inline int
ieee80211_ext_mon_tx_notify(struct ieee80211_hw *hw,
			    struct ieee80211_sub_if_data *sdata,
			    struct sk_buff *mpdu)
{
	return NOTIFY_BAD;
}
static inline int
ieee80211_ext_mon_tx_notifier_call_extn_nc(enum ieee80211_ext_mon_event_type_extn type,
					   struct ieee80211_ext_mon_tx_event_extn *event)
{
	return NOTIFY_BAD;
}
static inline void ieee80211_set_ext_tx_monitor(struct ieee80211_vif *vif, bool enable)
{
}
static inline void
ieee80211_set_ext_tx_mon_evt_typ(struct ieee80211_vif *vif,
				 enum ieee80211_ext_mon_event_type_extn type)
{
}
static inline int
ieee80211_subif_start_xmit_raw_mesh(struct ieee80211_sub_if_data *sdata,
				    struct sk_buff *skb)
{
	return 0;
}
#else
extern struct srcu_notifier_head ieee80211_ext_mon_tx_notifier_chain;
extern struct srcu_notifier_head ieee80211_ext_mon_rx_notifier_chain;
bool ieee80211_ext_mon_rx_notifier_has_listeners_extn(void);
int
ieee80211_ext_mon_rx_notifier_call_extn(enum ieee80211_ext_mon_event_type_extn type,
					struct ieee80211_ext_mon_rx_event_extn *event);
bool ieee80211_ext_mon_tx_notifier_has_listeners_extn(void);
int
ieee80211_ext_mon_tx_notify(struct ieee80211_hw *hw,
			    struct ieee80211_sub_if_data *sdata,
			    struct sk_buff *mpdu);
int
ieee80211_ext_mon_tx_notifier_call_extn_nc(enum ieee80211_ext_mon_event_type_extn type,
					   struct ieee80211_ext_mon_tx_event_extn *event);
void ieee80211_set_ext_tx_monitor(struct ieee80211_vif *vif, bool enable);
void ieee80211_set_ext_tx_mon_evt_typ(struct ieee80211_vif *vif,
				      enum ieee80211_ext_mon_event_type_extn type);
int ieee80211_subif_start_xmit_raw_mesh(struct ieee80211_sub_if_data *sdata,
					struct sk_buff *skb);
#endif /* CPTCFG_QCN_EXTN */
#endif /* CMN_EXTN_H */
