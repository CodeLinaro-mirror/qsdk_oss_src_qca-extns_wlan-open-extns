/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/*
 * ath12k scan radio regulatory and power-mode extensions
 *
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include <net/cfg80211.h>
#include <net/mac80211.h>
#include "../../core.h"
#include "../../debug.h"
#include "../../reg.h"
#include "../../wmi.h"
#include "../../mac.h"
#include "reg_extn.h"

/**
 * DOC: Scan radio extensions
 *
 * This file stores ath12k helpers whose scope is limited to the
 * scan radio: 6 GHz power-mode selection, AFC-driven power
 * updates, and non-country regulatory rules that let the scan
 * radio monitor channels outside the current country domain.
 * New scan-radio-only logic should be added here rather than in
 * reg_extn.c, which hosts the generic regulatory extensions
 * shared by all radios.
 */

static enum wmi_reg_6g_ap_type
ath12k_nl80211_ap_pwr_type_convert(enum nl80211_regulatory_power_modes pwr_mode)
{
	switch (pwr_mode) {
	case NL80211_REG_AP_LPI:
		return WMI_REG_INDOOR_AP;
	case NL80211_REG_AP_VLP:
		return WMI_REG_VLP_AP;
	case NL80211_REG_AP_SP:
		return WMI_REG_STD_POWER_AP;
	default:
		return WMI_REG_CURRENT_MAX_AP_TYPE;
	}
}

/**
 * ath12k_get_chan_from_freq - look up a channel by center frequency
 * @chans: channel list to search
 * @n_channels: number of chans
 * @freq: center frequency in MHz
 *
 * Return: matching channel pointer, or NULL if not found
 */
static const struct ieee80211_channel *ath12k_get_chan_from_freq(
				const struct ieee80211_channel *chans,
				int n_channels,
				u32 freq)
{
	const struct ieee80211_channel *chan = NULL;
	u8 j;

	for (j = 0; j < n_channels; j++) {
		if (chans[j].center_freq == freq) {
			chan = &chans[j];
			break;
		}
	}
	return chan;
}

/**
 * ath12k_scan_radio_is_better_pwr_mode - compare two power mode evaluations
 * @result1: structure of ath12k_scan_radio_pwr_result
 * @result2: structure of ath12k_scan_radio_pwr_result
 *
 * A lower priority wins; on equal priority, higher EIRP wins.
 *
 * Return: %true if @result1 is strictly better than @result2
 */
static inline bool
ath12k_scan_radio_is_better_pwr_mode(const struct ath12k_scan_radio_pwr_result *result1,
				     const struct ath12k_scan_radio_pwr_result *result2)
{
	if (result1->prio != result2->prio)
		return result1->prio < result2->prio;
	return result1->pwr_value > result2->pwr_value;
}

/**
 * ath12k_get_allsubchans_min_eirp - minimum EIRP across all 20 MHz subchannels
 * @ar: radio instance
 * @chan_6g: per-power-mode 6 GHz channel list
 * @freq: primary channel center frequency in MHz
 * @center_freq: channel center frequency in MHz
 * @bw: channel bandwidth in MHz
 * @result: out, the priority and minimum EIRP aggregated across subchannels
 *
 * Iterates every 20 MHz subchannel and fills the minimum EIRP, priority to @result.
 * A NO_IR or a CAN_MONITOR subchannel still beats the "no valid mode" sentinel while
 * keeping TX blocked.
 *
 * Return: %true on success; %false if any subchannel is absent or disabled
 */
static bool ath12k_get_allsubchans_min_eirp(struct ath12k *ar,
					    const struct ieee80211_6ghz_channel *chan_6g,
					    u32 freq,
					    u32 center_freq,
					    u16 bw,
					    struct ath12k_scan_radio_pwr_result *result)
{
	u32 sub_freq = ath12k_get_chan_start_freq(freq, center_freq, bw);
	u8 i, num_sub = bw / 20;

	result->prio = ATH12K_SCAN_RADIO_PWR_PRIO_NORMAL;
	result->pwr_value = ATH12K_MAX_TX_POWER;

	for (i = 0; i < num_sub; i++, sub_freq += 20) {
		const struct ieee80211_channel *chan;
		enum ath12k_scan_radio_pwr_prio sub_prio;
		s16 sub_eirp = ATH12K_MIN_TX_POWER;

		chan = ath12k_get_chan_from_freq(chan_6g->channels,
						 chan_6g->n_channels,
						 sub_freq);
		if (!chan || chan->flags & IEEE80211_CHAN_DISABLED)
			return false;

		if (chan->flags & IEEE80211_CHAN_CAN_MONITOR) {
			sub_prio = ATH12K_SCAN_RADIO_PWR_PRIO_NON_COUNTRY;
		} else if (chan->flags & IEEE80211_CHAN_NO_IR) {
			sub_prio = ATH12K_SCAN_RADIO_PWR_PRIO_NO_IR;
		} else {
			sub_prio = ATH12K_SCAN_RADIO_PWR_PRIO_NORMAL;
			sub_eirp = chan->max_power;
			if (chan->flags & IEEE80211_CHAN_PSD) {
				s16 psd_eirp;

				psd_eirp = ath12k_reg_psd_2_eirp(chan->psd, bw);
				sub_eirp = min(sub_eirp, psd_eirp);
			}
		}

		result->prio = max(result->prio, sub_prio);
		result->pwr_value = min(result->pwr_value, sub_eirp);
	}

	return true;
}

/**
 * ath12k_get_subchan_mode_eirp - effective EIRP for a channel under a power mode
 * @ar: radio instance
 * @chan_6g: per-power-mode 6 GHz channel list
 * @pwr_mode: 6 GHz regulatory power mode (LPI / VLP / SP)
 * @freq: primary channel center frequency in MHz
 * @center_freq: channel center frequency in MHz
 * @bw: channel bandwidth in MHz
 * @result: out, priority and EIRP aggregated across the channel
 *
 * For SP, further constrains the result by the per-channel EIRP from the
 * AFC.
 *
 * Return: %true on success; %false if the channel cannot be evaluated
 */
static bool ath12k_get_subchan_mode_eirp(struct ath12k *ar,
					 const struct ieee80211_6ghz_channel *chan_6g,
					 enum nl80211_regulatory_power_modes pwr_mode,
					 u32 freq,
					 u32 center_freq,
					 u16 bw,
					 struct ath12k_scan_radio_pwr_result *result)
{
	if (!ath12k_get_allsubchans_min_eirp(ar, chan_6g, freq,
					     center_freq, bw, result))
		return false;

	if (pwr_mode != NL80211_REG_AP_SP)
		return true;

	if (ar->afc.is_6ghz_afc_power_event_received) {
		s8 afc_eirp = ath12k_mac_get_afc_eirp_power(ar,
							    freq,
							    (u16)center_freq,
							    (u16)bw);

		if (afc_eirp != ATH12K_MAX_TX_POWER)
			result->pwr_value = min(result->pwr_value, (s16)afc_eirp);
	}

	return true;
}

/**
 * ath12k_get_pw_mode_eirp - effective EIRP for a channel under a power mode
 *                            with HW blocklist applied
 * @ar: radio instance
 * @sband: supported band containing per-power-mode 6 GHz channel data
 * @pwr_mode: 6 GHz regulatory power mode (LPI / VLP / SP)
 * @freq: primary channel center frequency in MHz
 * @center_freq: channel center frequency in MHz
 * @bw: channel bandwidth in MHz
 * @result: out, priority and EIRP aggregated across the channel
 *
 * Return: %true on success; %false if channel data is unavailable or the
 *         power mode is unrecognised
 */
static bool ath12k_get_pw_mode_eirp(struct ath12k *ar,
				    const struct ieee80211_supported_band *sband,
				    enum nl80211_regulatory_power_modes pwr_mode,
				    u32 freq,
				    u32 center_freq,
				    u16 bw,
				    struct ath12k_scan_radio_pwr_result *result)
{
	const struct ieee80211_6ghz_channel *chan_6g = sband->chan_6g[pwr_mode];
	enum wmi_reg_6g_ap_type wmi_pwr;
	bool blisted;

	if (!chan_6g || !chan_6g->channels || !chan_6g->n_channels)
		return false;

	wmi_pwr = ath12k_nl80211_ap_pwr_type_convert(pwr_mode);
	if (wmi_pwr >= WMI_REG_CURRENT_MAX_AP_TYPE)
		return false;

	result->pwr_mode = pwr_mode;
	blisted = ath12k_reg_is_hw_blocklisted_channel_extn(ar->ab,
							    ar->pdev_idx,
							    (u16)freq,
							    (u16)center_freq,
							    bw,
							    wmi_pwr,
							    0);
	if (blisted) {
		result->prio = ATH12K_SCAN_RADIO_PWR_PRIO_HW_BLOCKLIST;
		result->pwr_value = ATH12K_MIN_TX_POWER;
		return true;
	}

	return ath12k_get_subchan_mode_eirp(ar, chan_6g, pwr_mode, freq,
					    center_freq, bw, result);
}

enum nl80211_regulatory_power_modes
ath12k_get_best_6ghz_power_extn(struct ieee80211_hw *hw,
				struct ieee80211_vif *vif,
				u32 freq,
				u32 center_freq,
				u16 bw)
{
	static const enum nl80211_regulatory_power_modes modes[] = {
		NL80211_REG_AP_LPI,
		NL80211_REG_AP_VLP,
		NL80211_REG_AP_SP,
	};
	struct wiphy *wiphy = hw->wiphy;
	const struct ieee80211_supported_band *sband;
	struct ath12k_scan_radio_pwr_result best = {
		.pwr_mode = NL80211_REG_NUM_POWER_MODES,
		.prio = ATH12K_SCAN_RADIO_PWR_PRIO_MIN,
		.pwr_value = ATH12K_MIN_TX_POWER,
	};
	struct ath12k_hw *ah = ath12k_hw_to_ah(hw);
	struct ath12k *ar = ath12k_ah_to_ar(ah, 0);
	u8 m;

	lockdep_assert_wiphy(wiphy);

	sband = wiphy->bands[NL80211_BAND_6GHZ];
	if (!sband)
		return best.pwr_mode;

	for (m = 0; m < ARRAY_SIZE(modes); m++) {
		enum nl80211_regulatory_power_modes pwr_mode = modes[m];
		struct ath12k_scan_radio_pwr_result cur;

		if (!ath12k_get_pw_mode_eirp(ar, sband, pwr_mode,
					     freq, center_freq, bw, &cur))
			continue;

		if (ath12k_scan_radio_is_better_pwr_mode(&cur, &best))
			best = cur;
	}

	ath12k_dbg(ar->ab, ATH12K_DBG_REG,
		   "best power mode %d prio %d eirp %d freq %u center_freq %u bw %u\n",
		   best.pwr_mode, best.prio, best.pwr_value,
		   freq, center_freq, bw);

	return best.pwr_mode;
}
EXPORT_SYMBOL(ath12k_get_best_6ghz_power_extn);

static struct wireless_dev *ath12k_find_scan_vap_wdev(struct ath12k *ar)
{
	struct ath12k_link_vif *arvif;
	struct wireless_dev *wdev = NULL;

	list_for_each_entry(arvif, &ar->arvifs, list) {
		struct ath12k_vif *ahvif = arvif->ahvif;

		if (!ahvif)
			continue;
		wdev = ieee80211_vif_to_wdev(ahvif->vif);
		if (wdev && wdev_is_scan_radio(wdev))
			break;
		wdev = NULL;
	}

	return wdev;
}

void ath12k_change_scan_vap_pwr_mode_work(struct wiphy *wiphy,
					  struct wiphy_work *work)
{
	struct ath12k_extn *ar_extn = container_of(work, struct ath12k_extn,
						   change_scan_vap_pwr_mode_work);
	struct ath12k *ar = container_of(ar_extn, struct ath12k, ar_extn);
	struct ieee80211_hw *hw = ath12k_ar_to_hw(ar);
	struct ath12k_vif *ahvif;
	struct ieee80211_vif *vif;
	struct wireless_dev *wdev;
	const struct cfg80211_chan_def *chandef;
	enum nl80211_regulatory_power_modes best_mode;
	u32 freq, center_freq;
	int bw;
	u8 link_id;

	spin_lock_bh(&ar->data_lock);
	wdev = ath12k_find_scan_vap_wdev(ar);
	spin_unlock_bh(&ar->data_lock);
	if (!wdev)
		return;

	vif = wdev_to_ieee80211_vif(wdev);
	ahvif = ath12k_vif_to_ahvif(vif);
	link_id = ath12k_mac_find_link_id_by_ar(ahvif, ar);
	if (link_id >= ATH12K_NUM_MAX_LINKS)
		return;

	chandef = &wdev->links[link_id].ap.chandef;
	if (!chandef->chan || chandef->chan->band != NL80211_BAND_6GHZ)
		return;

	freq = chandef->chan->center_freq;
	center_freq = chandef->center_freq1;
	bw = nl80211_chan_width_to_mhz(chandef->width);
	if (bw < 20)
		return;

	best_mode = ath12k_get_best_6ghz_power_extn(hw, vif, freq, center_freq, bw);
	if (best_mode == NL80211_REG_NUM_POWER_MODES)
		return;

	if (ieee80211_6ghz_power_mode_change(hw->wiphy, wdev,
					     best_mode, link_id, true))
		ath12k_warn(ar->ab,
			    "scan VAP 6 GHz pwr mode change failed pdev %u link %u\n",
			    ar->pdev->pdev_id, link_id);
	else
		ath12k_dbg(ar->ab, ATH12K_DBG_AFC,
			   "scan VAP pwr mode %d pdev %u link %u\n",
			   best_mode, ar->pdev->pdev_id, link_id);
}
EXPORT_SYMBOL(ath12k_change_scan_vap_pwr_mode_work);

void ath12k_afc_scan_radio_update_extn(struct ath12k *ar, bool retail_mode_only)
{
	struct ieee80211_hw *hw = ath12k_ar_to_hw(ar);

	if (!ath12k_scan_radio_supported(ar->pdev))
		return;

	if (retail_mode_only &&
	    !wiphy_ext_feature_isset(hw->wiphy,
				     NL80211_EXT_FEATURE_RETAIL_AFC_SUPPORT))
		return;

	if (!ath12k_find_scan_vap_wdev(ar))
		return;

	ar->ar_extn.afc_pwr_scan_radio_update_pending = true;
	ath12k_dbg(ar->ab, ATH12K_DBG_AFC,
		   "scan VAP pwr mode update pending pdev %u retail_only %d\n",
		   ar->pdev->pdev_id, retail_mode_only);
}
EXPORT_SYMBOL(ath12k_afc_scan_radio_update_extn);

/**
 * ath12k_reg_add_noncountry_rule() - Append a single non-country reg rule
 *				      to regd.
 * @ab:         ath12k base structure
 * @regd:       regdomain to extend; caller must have pre-allocated space
 * @rule_start: rule start frequency in MHz
 * @rule_end:   rule end frequency in MHz
 * @max_bw:     max bandwidth advertised for the band in mac_cap
 *
 * Appends one reg rule covering [@rule_start, @rule_end] with flags
 * NL80211_RRF_NO_IR and mode set to NL80211_REG_NO_POWER_MODE.
 */
static void
ath12k_reg_add_noncountry_rule(struct ath12k_base *ab,
			       struct ieee80211_regdomain *regd,
			       u32 rule_start,
			       u32 rule_end,
			       u32 max_bw)
{
	struct ieee80211_reg_rule *rule;
	u32 max_bw_in_mhz;

	if (rule_start >= rule_end)
		return;

	max_bw_in_mhz = ath12k_reg_hw_blocklist_bw_to_mhz_extn(max_bw);
	rule = &regd->reg_rules[regd->n_reg_rules++];
	memset(rule, 0, sizeof(*rule));
	rule->freq_range.start_freq_khz    = MHZ_TO_KHZ(rule_start);
	rule->freq_range.end_freq_khz      = MHZ_TO_KHZ(rule_end);
	rule->freq_range.max_bandwidth_khz = MHZ_TO_KHZ(min(max_bw_in_mhz,
					     rule_end - rule_start));
	rule->flags = NL80211_RRF_NO_IR;
	rule->mode = NL80211_REG_NO_POWER_MODE;
	ath12k_dbg(ab, ATH12K_DBG_REG,
		   "scan radio: non-country rule [%u, %u] max_bw=%u flags=%x\n",
		   rule_start, rule_end, max_bw, rule->flags);
}

/**
 * ath12k_reg_build_noncountry_rules() - Append non-country rules for all
 * supported bands
 * @ab:       ath12k base structure
 * @regd:     regdomain to extend; caller must pre-allocate space for up
 *            to 3 additional rules (2 GHz, 5 GHz, 6 GHz)
 * @pdev_cap: pdev capabilities (supported bands, max bandwidth per band)
 * @reg_cap:  hardware frequency range
 *
 * For each supported band, computes the frequency range and max bandwidth, then
 * appends a non-country rule via ath12k_reg_add_noncountry_rule().
 */
static void
ath12k_reg_build_noncountry_rules(struct ath12k_base *ab,
				  struct ieee80211_regdomain *regd,
				  struct ath12k_pdev_cap *pdev_cap,
				  struct ath12k_wmi_hal_reg_capabilities_ext_arg *reg_cap)
{
	u32 hw_low, hw_high, max_bw;

	ath12k_dbg(ab, ATH12K_DBG_REG,
		   "reg_extn hw_caps: 2g=[%u,%u] 5g=[%u,%u]\n",
		   reg_cap->low_2ghz_chan, reg_cap->high_2ghz_chan,
		   reg_cap->low_5ghz_chan, reg_cap->high_5ghz_chan);

	if (pdev_cap->supported_bands & WMI_HOST_WLAN_2GHZ_CAP) {
		hw_low  = max_t(u32, reg_cap->low_2ghz_chan,
				ATH12K_2GHZ_MIN_CENTER - ATH12K_HALF_20MHZ_BW);
		hw_high = min_t(u32, reg_cap->high_2ghz_chan,
				ATH12K_2GHZ_MAX_CENTER + ATH12K_HALF_20MHZ_BW);
		max_bw = pdev_cap->band[NL80211_BAND_2GHZ].max_bw_supported;
		ath12k_reg_add_noncountry_rule(ab, regd, hw_low, hw_high, max_bw);
	}

	/* 5G and 6G */
	if (pdev_cap->supported_bands & WMI_HOST_WLAN_5GHZ_CAP) {
		hw_low  = max_t(u32, reg_cap->low_5ghz_chan, ATH12K_MIN_5GHZ_FREQ);
		hw_high = min_t(u32, reg_cap->high_5ghz_chan, ATH12K_MAX_5GHZ_FREQ);
		max_bw = pdev_cap->band[NL80211_BAND_5GHZ].max_bw_supported;
		ath12k_reg_add_noncountry_rule(ab, regd, hw_low, hw_high, max_bw);

		hw_low  = max_t(u32, reg_cap->low_5ghz_chan, ATH12K_MIN_6GHZ_FREQ);
		hw_high = min_t(u32, reg_cap->high_5ghz_chan, ATH12K_MAX_6GHZ_FREQ);
		max_bw = pdev_cap->band[NL80211_BAND_6GHZ].max_bw_supported;
		ath12k_reg_add_noncountry_rule(ab, regd, hw_low, hw_high, max_bw);
	}
}

struct ieee80211_regdomain *
ath12k_reg_build_for_noncountry(struct ath12k_base *ab,
				struct ieee80211_regdomain *regd,
				u8 pdev_idx)
{
	struct ieee80211_regdomain *new_regd;
	int total_rules;

	if (pdev_idx >= ab->num_radios || !regd)
		return regd;
	if (!ath12k_scan_radio_non_country_supported(&ab->pdevs[pdev_idx]))
		return regd;
	if (!ath12k_cfg_get(ab,
		ATH12K_CFG_REG_ENABLE_NON_COUNTRY_CHNLS_ON_SCAN_RADIO))
		return regd;

	total_rules = regd->n_reg_rules + MAX_NON_COUNTRY_RULES;
	new_regd = krealloc(regd,
			    sizeof(*regd) +
			    total_rules * sizeof(*regd->reg_rules),
			    GFP_ATOMIC);
	if (!new_regd) {
		ath12k_warn(ab,
			    "scan radio: failed to allocate new regdomain with non-country rules\n");
		return regd;
	}

	regd = new_regd;
	ath12k_reg_build_noncountry_rules(ab, regd,
					  &ab->pdevs[pdev_idx].cap,
					  &ab->hal_reg_cap[pdev_idx]);
	return regd;
}
EXPORT_SYMBOL(ath12k_reg_build_for_noncountry);

void ath12k_wmi_set_non_country_host_service_flag_extn(
		struct ath12k_base *ab,
		struct ath12k_wmi_resource_config_params *wmi_cfg)
{
	int i;

	if (!ath12k_cfg_get(ab,
		ATH12K_CFG_REG_ENABLE_NON_COUNTRY_CHNLS_ON_SCAN_RADIO))
		return;

	for (i = 0; i < ab->num_radios; i++) {
		if (!ath12k_scan_radio_non_country_supported(&ab->pdevs[i]))
			continue;
		ath12k_dbg(ab, ATH12K_DBG_WMI,
			"scan radio non-country enabled on phy_id=%d\n",
			 ab->fw_pdev[i].phy_id);
		wmi_cfg->host_service_flags |= cpu_to_le32(1 <<
			WMI_RSRC_CFG_HOST_SVC_FLAG_NON_COUNTRY_SUPPORT_BIT);
	}
}
EXPORT_SYMBOL(ath12k_wmi_set_non_country_host_service_flag_extn);
