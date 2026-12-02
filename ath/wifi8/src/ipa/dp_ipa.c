/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include "dp_ipa.h"
#include "../../../dp_peer.h"
#include "../../../peer.h"
#include "../../../mac.h"
#include "../../../dp.h"
#include "../../dp_tx.h"
#include "../../hal.h"
#include "../../../dp_cmn.h"
#include "../../../hif.h"

/* ============================================================================
 * IPA debug_info Helper Functions
 * ============================================================================ */

/**
 * ath12k_wifi8_ipa_evt_entry_add() - Log event to global ring buffer
 * @ipa_ctx: IPA context (single shared context for the hardware group)
 * @entry: Event entry to log
 *
 * Atomically logs event to global circular buffer.
 * All events go to a single global log (no per-chip separation).
 */
void ath12k_wifi8_ipa_evt_entry_add(struct ath12k_ipa *ipa_ctx,
                                   const struct ath12k_ipa_evt_entry *entry)
{
    struct ath12k_ipa_debug_info *debug_info;
    u32 idx;

    if (!ipa_ctx || !ipa_ctx->debug_info)
        return;

    if (!entry)
        return;

    debug_info = ipa_ctx->debug_info;

    spin_lock_bh(&ipa_ctx->debug_info_lock);

    idx = debug_info->global_evt_write_idx % ATH12K_IPA_GLOBAL_EVT_DEPTH;
    memcpy(&debug_info->global_evt[idx], entry, sizeof(*entry));
    debug_info->global_evt_write_idx =
        (debug_info->global_evt_write_idx + 1) % ATH12K_IPA_GLOBAL_EVT_DEPTH;
    debug_info->global_evt_total_count++;

    spin_unlock_bh(&ipa_ctx->debug_info_lock);
}

static void ath12k_wifi8_dp_ipa_set_metadata(struct ipa_wdi_reg_intf_in_params *in)
{
	in->is_meta_data_valid = 0;
}

/*
 * ath12k_wifi8_dp_ipa_wds_bank_setup - configure bank and TCL search
 *    index table for a WDS STA (AP_VLAN) in IPA offload mode.
 */
void ath12k_wifi8_dp_ipa_wds_bank_setup(struct ath12k_hw *ah,
					struct ath12k_vif *ahvif)
{
	struct ath12k_dp_vif *dp_vif = &ahvif->dp_vif;
	struct ath12k_vif *parent_ahvif;
	struct ath12k_link_vif *parent_arvif = NULL;
	struct ath12k_base *ab, *central_ab;
	struct ath12k_dp *central_dp;
	u32 bank_config;
	int bank_id;
	u8 slot;
	u32 ppeds_idx_map_val;
	int i;

	if (!dp_vif->is_wds_4addr)
		return;

	if (!ahvif->vlan_iface || !ahvif->vlan_iface->parent_vif)
		return;

	parent_ahvif = ath12k_vif_to_ahvif(ahvif->vlan_iface->parent_vif);

	if (!parent_ahvif)
		return;


	for (i = 0; i < ATH12K_NUM_MAX_LINKS; i++) {
		parent_arvif = wiphy_dereference(ah->hw->wiphy,
						 parent_ahvif->link[i]);
		if (parent_arvif && parent_arvif->ar)
			break;
		parent_arvif = NULL;
	}
	if (!parent_arvif)
		return;

	ab = parent_arvif->ar->ab;

	central_ab = ath12k_dp_get_ab_from_dp_hw_group(ab->dp->dp_hw_grp);
	if (!central_ab)
		return;

	central_dp = ath12k_ab_to_dp(central_ab);

	bank_config = ath12k_wifi8_dp_tx_get_vdev_bank_config(ab, parent_ahvif,
							      0, false);
	bank_config |= u32_encode_bits(1, HAL_TX_BANK_CONFIG_INDEX_LOOKUP_EN);
	bank_config &= ~HAL_TX_BANK_CONFIG_ADDRX_EN; /*For SDX platforms, this shall
						       be disabled. */

	bank_id = ath12k_dp_tx_get_bank_profile(central_dp, bank_config);
	if (bank_id == DP_INVALID_BANK_ID)
		return;

	dp_vif->bank_id = bank_id;

	slot = dp_vif->ahvif_id & HAL_TCL_PPE_INDEX_MAPPING_TABLE_SLOT_MASK;
	ppeds_idx_map_val =
		u32_encode_bits(dp_vif->ast_idx,  HAL_TX_PPEDS_CFG_SEARCH_IDX) |
		u32_encode_bits(dp_vif->ast_hash, HAL_TX_PPEDS_CFG_CACHE_SET);

	{
		u32 tcl_map_reg =
			HAL_TCL_PPE_INDEX_MAPPING_TABLE_n_ADDR(
				HAL_SEQ_WCSS_UMAC_TCL_REG, slot);
		ath12k_hif_write32(central_ab, tcl_map_reg, ppeds_idx_map_val);
	}
}
EXPORT_SYMBOL(ath12k_wifi8_dp_ipa_wds_bank_setup);

static struct ath12k_vif *get_ahvif_from_dev_name(const char *net_dev_name)
{
	struct wireless_dev *wdev;
	struct ath12k_vif *ahvif;
	struct net_device *dev = dev_get_by_name(&init_net, net_dev_name);

	if (!dev)
		goto err;
	wdev = dev->ieee80211_ptr;
	if (!wdev)
		goto err;

	ahvif = ath12k_ahvif_from_wdev(wdev);
	if (!ahvif)
		goto err;

	dev_put(dev);
	return ahvif;
err:
	dev_put(dev);
	return NULL;
}

static int get_vp_num_from_dev_name(const char *net_dev_name, struct ath12k_vif *ahvif)
{
	int vp_num;
	struct net_device *dev = dev_get_by_name(&init_net, net_dev_name);

	vp_num = ath12k_dp_ipa_alloc_vp_num(ahvif, dev);

	/* LOG: VP ALLOC */
	if (vp_num >= 0 && ahvif && ahvif->ah && ahvif->ah->num_radio > 0) {
		struct ath12k_ipa *ipa_ctx = IPA_CTX(ahvif->ah->radio[0].ab);
		if (ipa_ctx && ipa_ctx->debug_info) {
			struct ath12k_ipa_evt_entry entry = {0};
			entry.timestamp_ns = ktime_get_ns();
			entry.device_id = ahvif->ah->radio[0].ab->device_id;
			entry.ahvif_id = ahvif->dp_vif.ahvif_id;
			entry.vp_num = vp_num;
			entry.log_evt = ATH12K_IPA_LOG_EVT_VP_ALLOC;
			snprintf((char *)entry.netdev_name, 16, "%s", net_dev_name);
			ath12k_wifi8_ipa_evt_entry_add(ipa_ctx, &entry);
		}
	}

	dev_put(dev);
	return vp_num;
}

void ath12k_wifi8_dp_ipa_iface_setup_set_vp_num(u8 link_id,
						struct ipa_wdi_reg_intf_in_params *in)
{
	int vp_num;
	struct ath12k_vif *ahvif;
	struct ath12k_vif *parent_ahvif;
	struct ath12k_link_vif *arvif;
	struct ath12k_ipa_vp_profile vp_profile;
	struct net_device *dev;
	struct wiphy *wiphy;

	ahvif = get_ahvif_from_dev_name(in->netdev_name);
	if (!ahvif) {
		ath12k_ipa_err(NULL, "ipa vp_num setup: ahvif not found for netdev=%s\n",
			    in->netdev_name);
		return;
	}

	if (!ahvif->ah || !ahvif->ah->hw || !ahvif->ah->hw->wiphy) {
		ath12k_ipa_err(NULL, "ipa vp_num setup: ah/hw/wiphy not found for netdev=%s\n",
			    in->netdev_name);
		return;
	}
	wiphy = ahvif->ah->hw->wiphy;

	vp_num = get_vp_num_from_dev_name(in->netdev_name, ahvif);
	if (vp_num == -EEXIST) {
		/*
		 * VP was already allocated on the first connect (e.g. DFS
		 * restart reconnect).  Compute the VP number directly from
		 * ahvif_id so we can still reprogram the hardware VP entry
		 * for the new link_id without re-allocating.
		 */
		u8 ahvif_id = ahvif->dp_vif.ahvif_id;

		if (ahvif_id == ATH12K_INVALID_AHVIF_ID ||
		    ahvif_id >= ATH12K_DP_IPA_VP_RANGE)
			return;
		vp_num = ATH12K_DP_IPA_GET_VP_FROM_AHVIFID(ahvif_id);
	} else if (ATH12K_DP_IPA_VP_NUM_INVALID(vp_num)) {
		ath12k_ipa_err(NULL, "ipa vp_num setup: invalid vp_num=%d for netdev=%s\n",
			    vp_num, in->netdev_name);
		return;
	}

	wiphy_lock(wiphy);
	arvif = ath12k_get_arvif_from_link_id(ahvif, link_id);
	/*
	 * AP_VLAN vdevs (WDS STA, e.g. phy00-mld0.sta1) shares the parent AP's
	 * firmware vdev and have no link[link_id] of their own.  Fall back to
	 * the parent AP's arvif to get vdev_id and lmac_id for the VP register.
	 * Without this the VP register is never programmed for WDS STA.
	 */
	if (!arvif && ahvif->vif &&
	    ahvif->vif->type == NL80211_IFTYPE_AP_VLAN &&
	    ahvif->vlan_iface && ahvif->vlan_iface->parent_vif) {
		parent_ahvif =	ath12k_vif_to_ahvif(ahvif->vlan_iface->parent_vif);
		if (parent_ahvif)
			arvif = ath12k_get_arvif_from_link_id(parent_ahvif, link_id);
	}
	if (!arvif || !arvif->ar) {
		ath12k_ipa_err(NULL, "ipa vp_num setup: arvif not found for link_id=%u netdev=%s\n",
			    link_id, in->netdev_name);
		goto err;
	}

	dev = dev_get_by_name(&init_net, in->netdev_name);
	if (!dev) {
		ath12k_ipa_err(NULL, "ipa vp_num setup: net_device not found for netdev=%s\n",
			    in->netdev_name);
		goto err;
	}

	in->vpnum = vp_num;
	/* Pass ahvif (AP_VLAN's own, not parent's) so set_ppe_vp_entry_config
	 * reads ast_idx/ast_hash/bank_id from the correct dp_vif. */
	ath12k_dp_ipa_set_ppe_vp_entry_config(&vp_profile, arvif, ahvif);
	dev_put(dev);

	ath12k_dp_ipa_hal_tx_set_ppe_vp_entry(arvif->ar->ab, vp_num, &vp_profile);

	/* LOG: VP CONFIG and update vap_state.vp */
	struct ath12k_ipa *ipa_ctx = IPA_CTX(arvif->ar->ab);
	if (ipa_ctx && ipa_ctx->debug_info) {
		struct ath12k_ipa_evt_entry entry = {0};
		int i;
		u64 timestamp_ns = ktime_get_ns();

		entry.timestamp_ns = timestamp_ns;
		entry.device_id = arvif->ar->ab->device_id;
		entry.lmac_id = arvif->ar->lmac_id;
		entry.vdev_id = arvif->vdev_id;
		entry.ahvif_id = ahvif->dp_vif.ahvif_id;
		entry.vp_num = vp_num;
		entry.bank_id = vp_profile.bank_id;
		entry.log_evt = ATH12K_IPA_LOG_EVT_VP_CONFIG;
		snprintf((char *)entry.netdev_name, 16, "%s", in->netdev_name);
		ath12k_wifi8_ipa_evt_entry_add(ipa_ctx, &entry);

		/* Update vap_state.vp configuration */
		spin_lock_bh(&ipa_ctx->debug_info_lock);
		for (i = 0; i < ATH12K_IPA_LOG_MAX_IFACE; i++) {
			if (ipa_ctx->debug_info->vap[i].ahvif_id == ahvif->dp_vif.ahvif_id &&
			    ipa_ctx->debug_info->vap[i].active) {
				ipa_ctx->debug_info->vap[i].lmac_id = arvif->ar->lmac_id;
				ipa_ctx->debug_info->vap[i].vp.vp_num = vp_num;
				ipa_ctx->debug_info->vap[i].vp.ahvif_id = ahvif->dp_vif.ahvif_id;
				ipa_ctx->debug_info->vap[i].vp.vdev_id = arvif->vdev_id;
				ipa_ctx->debug_info->vap[i].vp.lmac_id = vp_profile.lmac_id;
				ipa_ctx->debug_info->vap[i].vp.bank_id = vp_profile.bank_id;
				ipa_ctx->debug_info->vap[i].vp.entry_valid = vp_profile.entry_valid;
				ipa_ctx->debug_info->vap[i].vp.drop_prec_enable = vp_profile.drop_prec_enable;
				ipa_ctx->debug_info->vap[i].vp.to_fw_sw = vp_profile.to_fw_sw;
				ipa_ctx->debug_info->vap[i].vp.use_ppe_int_pri = vp_profile.use_ppe_int_pri;
				ipa_ctx->debug_info->vap[i].vp.search_idx_reg_num = vp_profile.search_idx_reg_num;
				ipa_ctx->debug_info->vap[i].vp.config_timestamp_ns = timestamp_ns;
				break;
			}
		}
		spin_unlock_bh(&ipa_ctx->debug_info_lock);
	}
err:
	wiphy_unlock(wiphy);
}

void ath12k_wifi8_dp_ipa_iface_cleanup_vp_num(u8 ahvif_id, struct ath12k_base *ab)
{
	struct ath12k_vif *ahvif;
	struct wireless_dev *wdev;
	struct net_device *dev;
	int vp_num;

	/*
	 * Compute VP number directly from ahvif_id — do NOT call
	 * alloc_vp_num here.  alloc_vp_num would fail with -EEXIST
	 * (VP still allocated) and the early-return would skip both
	 * dealloc_vp_num and the hardware VP entry clear.
	 */
	if (ahvif_id == ATH12K_INVALID_AHVIF_ID || ahvif_id >= ATH12K_DP_IPA_VP_RANGE) {
		ath12k_err(ab, "%s: ahvif_id=%u is invalid\n",__func__, ahvif_id);
		return;
	}
	vp_num = ATH12K_DP_IPA_GET_VP_FROM_AHVIFID(ahvif_id);
	dev = ath12k_dp_ipa_get_netdev_from_vp(vp_num);

	if (!dev) {
		ath12k_err(ab, "dev is null\n");
		return;
	}

	wdev = dev->ieee80211_ptr;

	ahvif = wdev ? ath12k_ahvif_from_wdev(wdev) : NULL;

	if (!ahvif) {
		ath12k_err(ab, "ahvif is null\n");
		dev_put(dev);
		return;
	}

	ath12k_dp_ipa_dealloc_vp_num(ahvif_id);

	if (ab) {
		ath12k_dp_ipa_hal_tx_set_ppe_vp_entry(ab, vp_num, NULL);

		/* LOG: VP FREE */
		struct ath12k_ipa *ipa_ctx = IPA_CTX(ab);
		if (ipa_ctx && ipa_ctx->debug_info) {
			struct ath12k_ipa_evt_entry entry = {0};
			entry.timestamp_ns = ktime_get_ns();
			entry.device_id = ab->device_id;
			entry.ahvif_id = ahvif_id;
			entry.vp_num = vp_num;
			entry.log_evt = ATH12K_IPA_LOG_EVT_VP_FREE;
			snprintf((char *)entry.netdev_name, IFNAMSIZ, "%s", dev->name);
			ath12k_wifi8_ipa_evt_entry_add(ipa_ctx, &entry);
		}
	}
	dev_put(dev);
}



void ath12k_wifi8_dp_ipa_iface_setup_set_intf_idx(struct ipa_wdi_reg_intf_in_params *in,
						  int intf_idx)
{
	in->intf_idx = intf_idx;
}

static u8 ath12k_wifi8_dp_ipa_get_wdi_version(void)
{
	return IPA_WDI_6;
}

static void
ath12k_wifi8_dp_ipa_rx_pipe_set_rdi(struct ath12k_ipa *ipa_ctx,
				    struct ipa_wdi_pipe_setup_info_smmu *rx_smmu)
{
	rx_smmu->rdi = ATH12K_DP_WIFI8_REO2SW5_RDI;
}

static void ath12k_wifi8_dp_ipa_srng_get_rsrc(struct ath12k_base *ab)
{
	ath12k_wifi8_dp_fill_rx_src(ab);
	ath12k_wifi8_dp_fill_tx_src(ab);

	return;
}

/**
 * ath12k_wifi8_dp_ipa_set_tx_doorbell_paddr() - Program TQM2PPE ring HP_ADDR
 *	registers with IPA's TX completion doorbell physical address
 * @ipa_ctx: IPA context holding the TX completion doorbell PA and ring state
 *
 * After this call the TQM2PPE ring hardware will DMA-write the updated head
 * pointer to IPA's doorbell PA each time TQM appends a new TX-completion
 * entry, letting IPA detect new completions without polling.
 */
static void ath12k_wifi8_dp_ipa_set_tx_doorbell_paddr(struct ath12k_ipa *ipa_ctx)
{
	struct ath12k_base *ab = ipa_ctx->ab;
	struct ath12k_dp *dp = ath12k_ab_to_dp(ab);
	struct ath12k_dp_wifi8 *dp_wifi8 = ath12k_get_dp_wifi8(dp);
	struct ath12k_dp_wifi8_ipa *dp_wifi8_ipa = dp_wifi8->extn.ipa;
	struct ath12k_hal *hal = &ab->hal;
	struct hal_srng *tqm_srng;
	u64 hp_addr = ipa_ctx->ipa_uc_tx_rsc.tx_comp_doorbell_paddr;
	u32 reg_base;
	u32 hp_lsb_off, hp_msb_off;
	int ring_id;

	/*
	 * HP_ADDR_LSB/MSB are at a uniform offset from BASE_LSB for all
	 * UMAC DST rings (REO, TQM2PPE, WBM).  Derive it from the REO1
	 * register map, which is the reference layout.
	 */
	hp_lsb_off = HAL_REO1_RING_HP_ADDR_LSB(hal) - HAL_REO1_RING_BASE_LSB(hal);
	hp_msb_off = HAL_REO1_RING_HP_ADDR_MSB(hal) - HAL_REO1_RING_BASE_LSB(hal);

	ring_id = dp_wifi8_ipa->tqm2ipa_ring.ring_id;
	tqm_srng = &ab->hal.srng_list[ring_id];
	reg_base = tqm_srng->hwreg_base[HAL_SRNG_REG_GRP_R0];

	ath12k_ipa_info(ab, "set_tx_db: ring_id=%d reg_base=0x%x "
	       "hp_lsb_off=0x%x hp_msb_off=0x%x "
	       "=> LSB_reg=0x%x MSB_reg=0x%x "
	       "hp_addr=0x%llx (lsb=0x%x msb=0x%x)",
	       ring_id, reg_base,
	       hp_lsb_off, hp_msb_off,
	       reg_base + hp_lsb_off, reg_base + hp_msb_off,
	       hp_addr,
	       (u32)(hp_addr & HAL_ADDR_LSB_REG_MASK),
	       (u32)(hp_addr >> HAL_ADDR_MSB_REG_SHIFT));

	ath12k_hif_write32(ab, reg_base + hp_lsb_off,
			   hp_addr & HAL_ADDR_LSB_REG_MASK);
	ath12k_hif_write32(ab, reg_base + hp_msb_off,
			   hp_addr >> HAL_ADDR_MSB_REG_SHIFT);
}

/**
 * ath12k_wifi8_dp_ipa_set_rx_doorbell_paddr() - Program REO2SW5 ring HP_ADDR
 *	registers with IPA's RX ready doorbell physical address
 * @ipa_ctx: IPA context holding the RX ready doorbell PA and ring state
 *
 * After this call the REO2SW5 ring hardware will DMA-write the updated head
 * pointer to IPA's doorbell PA each time REO steers a new RX packet to the
 * IPA ring, letting IPA detect new RX frames without polling.
 */
static void ath12k_wifi8_dp_ipa_set_rx_doorbell_paddr(struct ath12k_ipa *ipa_ctx)
{
	struct ath12k_base *ab = ipa_ctx->ab;
	struct ath12k_dp *dp = ath12k_ab_to_dp(ab);
	struct ath12k_dp_wifi8 *dp_wifi8 = ath12k_get_dp_wifi8(dp);
	struct ath12k_dp_wifi8_ipa *dp_wifi8_ipa = dp_wifi8->extn.ipa;
	struct ath12k_hal *hal = &ab->hal;
	struct hal_srng *reo_srng;
	u64 hp_addr = ipa_ctx->ipa_uc_rx_rsc.rx_ready_doorbell_paddr;
	u32 reg_base;
	u32 hp_lsb_off, hp_msb_off;
	int ring_id;

	hp_lsb_off = HAL_REO1_RING_HP_ADDR_LSB(hal) - HAL_REO1_RING_BASE_LSB(hal);
	hp_msb_off = HAL_REO1_RING_HP_ADDR_MSB(hal) - HAL_REO1_RING_BASE_LSB(hal);

	ring_id = dp_wifi8_ipa->reo2sw5.ring_id;
	reo_srng = &ab->hal.srng_list[ring_id];
	reg_base = reo_srng->hwreg_base[HAL_SRNG_REG_GRP_R0];

	ath12k_ipa_info(ab, "set_rx_db: ring_id=%d reg_base=0x%x "
	       "hp_lsb_off=0x%x hp_msb_off=0x%x "
	       "=> LSB_reg=0x%x MSB_reg=0x%x "
	       "hp_addr=0x%llx (lsb=0x%x msb=0x%x)",
	       ring_id, reg_base,
	       hp_lsb_off, hp_msb_off,
	       reg_base + hp_lsb_off, reg_base + hp_msb_off,
	       hp_addr,
	       (u32)(hp_addr & HAL_ADDR_LSB_REG_MASK),
	       (u32)(hp_addr >> HAL_ADDR_MSB_REG_SHIFT));

	ath12k_hif_write32(ab, reg_base + hp_lsb_off,
			   hp_addr & HAL_ADDR_LSB_REG_MASK);
	ath12k_hif_write32(ab, reg_base + hp_msb_off,
			   hp_addr >> HAL_ADDR_MSB_REG_SHIFT);
}

/**
 * ath12k_wifi8_dp_ipa_tx_comp_ring_init_hp() - Initialize TQM2PPE ring head
 *	pointer and ring IPA TX completion doorbell.
 * @ipa_ctx: IPA context for this device instance
 *
 * Remaps the TQM2PPE ring's hp_addr to point directly at IPA's TX completion
 * doorbell virtual address, writes the initial cached HP value to TQM hardware,
 * and rings the IPA doorbell with the same value so IPA starts consuming
 * pre-seeded TX buffer entries.
 *
 * Context: Must be called after IPA pipes are enabled via
 *          ipa_wdi_enable_pipes_per_inst().
 */
static void ath12k_wifi8_dp_ipa_tx_comp_ring_init_hp(struct ath12k_ipa *ipa_ctx)
{
	struct ath12k_base *ab = ipa_ctx->ab;
	struct ath12k_dp *dp = ath12k_ab_to_dp(ab);
	struct ath12k_dp_wifi8 *dp_wifi8 = ath12k_get_dp_wifi8(dp);
	struct ath12k_dp_wifi8_ipa *dp_wifi8_ipa = dp_wifi8->extn.ipa;
	struct hal_srng *tqm_srng;
	u32 cached_hp;
	int ring_id;

	/*
	 * IPA pipes must be enabled (via ipa_wdi_enable_pipes_per_inst) before
	 * ringing this doorbell, otherwise IPA will not process the entry.
	 * The caller (ath12k_dp_ipa_enable_pipes) guarantees this ordering.
	 */
	ath12k_ipa_info(ab, "tqm2ipa init_hp: ipa_pipes_enabled=%d",
	       atomic_read(&ipa_ctx->ipa_pipes_enabled));

	ring_id = dp_wifi8_ipa->tqm2ipa_ring.ring_id;
	tqm_srng = &ab->hal.srng_list[ring_id];

	/* Map the IPA doorbell TX completion vaddr as the ring HP address.
	 * This makes TQM hardware's shadow HP writes land directly at the
	 * IPA doorbell, so IPA is notified automatically on every TX completion
	 * entry TQM produces into this ring.
	 */
	tqm_srng->u.dst_ring.hp_addr =
		(u32 __iomem *)ipa_ctx->ipa_uc_tx_rsc.tx_comp_doorbell_vaddr;

	cached_hp = tqm_srng->u.dst_ring.cached_hp;

	ath12k_ipa_info(ab, "tqm2ipa ring params: ring_id=%d "
	       "ring_base_paddr=0x%llx ring_size=%u num_entries=%u entry_size=%u "
	       "cached_hp=%u hp_addr(doorbell_vaddr)=%p doorbell_paddr=0x%lx",
	       ring_id,
	       (u64)tqm_srng->ring_base_paddr,
	       tqm_srng->ring_size,
	       tqm_srng->num_entries,
	       tqm_srng->entry_size,
	       cached_hp,
	       tqm_srng->u.dst_ring.hp_addr,
	       ipa_ctx->ipa_uc_tx_rsc.tx_comp_doorbell_paddr);

	/* Tell TQM hardware the initial HP value so it knows positions
	 * 0..cached_hp-1 are pre-seeded by the host (not yet written by TQM).
	 * TQM will start appending real TX-completion entries at cached_hp.
	 */
	ath12k_hif_write32(ab, HAL_SEQ_WCSS_UMAC_TQM_REG +
			   HAL_TQM2PPE_RELEASE_RING_HP, cached_hp);
	ath12k_ipa_info(ab, "tqm2ipa TQM HP write: wrote %u readback=%u",
	       cached_hp,
	       ath12k_hif_read32(ab, HAL_SEQ_WCSS_UMAC_TQM_REG +
				 HAL_TQM2PPE_RELEASE_RING_HP));

	/* IPA owns every TX buffer here, before the doorbell below */
	ath12k_ipa_cc_set_base(ab, cached_hp);

	/* Update HP via hp_addr (now remapped to IPA doorbell) with cached HP.
	 * This gives IPA the initial HP so it starts consuming the pre-seeded
	 * TX buffer entries.
	 */
	if (ipa_ctx->ipa_uc_tx_rsc.tx_comp_doorbell_vaddr) {
		*tqm_srng->u.dst_ring.hp_addr = cached_hp;
		ath12k_ipa_info(ab, "tqm2ipa doorbell RANG via hp_addr: "
		       "wrote %u to hp_addr=%p (readback=0x%x)",
		       cached_hp,
		       tqm_srng->u.dst_ring.hp_addr,
		       *tqm_srng->u.dst_ring.hp_addr);
	} else {
		ath12k_ipa_info(ab, "ath12k DBG tqm2ipa doorbell NOT RANG: "
		       "tx_comp_doorbell_vaddr is NULL");
	}

	ath12k_ipa_info(ab,
			"tqm2ipa HP init: ring_id=%d cached_hp=%u hp_addr(doorbell)=%p",
			ring_id, cached_hp,
			tqm_srng->u.dst_ring.hp_addr);
}

/* Per-cycle cleanup: free the TQM2IPA pool; rings are freed at umac_free */
static int ath12k_wifi8_dp_ipa_srng_deinit(struct ath12k_base *ab)
{
	ath12k_wifi8_dp_tx_ring_deinit_ipa(ab);
	return 0;
}

/* Per-cycle init of the rings allocated by ath12k_wifi8_dp_ipa_alloc() */
static int ath12k_wifi8_dp_ipa_srng_setup(struct ath12k_base *ab)
{
	struct ath12k_hw_group *ag = ab->ag;
	struct ath12k_base *partner_ab;
	int i, ret;

	ret = ath12k_wifi8_dp_rx_ring_init_ipa(ab);
	if (ret) {
		ath12k_ipa_err(ab, "failed to init RX rings");
		return ret;
	}

	for (i = 0; i < ag->num_devices; i++) {
		partner_ab = ag->ab[i];
		if (!partner_ab || partner_ab->is_bypassed)
			continue;

		ret = ath12k_wifi8_dp_rx_ipa2wbm_idle_buf_config_qcn9625(partner_ab);
		if (ret) {
			ath12k_ipa_err(partner_ab,
				       "failed to configure ipa2wbm_idle_buf ring");
			return ret;
		}
	}

	ret = ath12k_wifi8_dp_tx_ring_init_ipa(ab);
	if (ret) {
		ath12k_ipa_err(ab, "failed to init tx ipa extn rings :%d", ret);
		return ret;
	}

	/* Capture ring configuration in debug_info */
	struct ath12k_ipa *ipa_ctx = IPA_CTX(ab);
	if (ipa_ctx && ipa_ctx->debug_info) {
		struct ath12k_dp *dp = ath12k_ab_to_dp(ab);
		struct ath12k_dp_wifi8 *dp_wifi8 = dp ? ath12k_get_dp_wifi8(dp) : NULL;
		struct ath12k_dp_wifi8_ipa *dp_ipa = (dp_wifi8 && dp_wifi8->extn.ipa) ?
						      dp_wifi8->extn.ipa : NULL;
		struct ath12k_pci *pci_priv = ath12k_pci_priv(ab);

		if (dp_ipa) {
			spin_lock_bh(&ipa_ctx->debug_info_lock);

			/* TX configuration (shared) */
			ipa_ctx->debug_info->init.tx_tcl_ring_size = dp_ipa->ipa2tcl_ring.size;
			ipa_ctx->debug_info->init.tx_wbm_ring_size = dp_ipa->tqm2ipa_ring.size;
			ipa_ctx->debug_info->init.tx_tcl_ring_base_pa = dp_ipa->ipa2tcl_ring.paddr;
			ipa_ctx->debug_info->init.tx_wbm_ring_base_pa = dp_ipa->tqm2ipa_ring.paddr;
			ipa_ctx->debug_info->init.tx_tcl_hp_paddr = ipa_ctx->ipa_uc_tx_rsc.ipa_tcl_hp_paddr;
			ipa_ctx->debug_info->init.tx_wbm_tp_paddr = ipa_ctx->ipa_uc_tx_rsc.ipa_wbm_tp_paddr;
			ipa_ctx->debug_info->init.tx_num_pkt_buffers = ipa_ctx->ipa_uc_tx_rsc.alloc_tx_buf_cnt;

			/* RX configuration (shared) */
			ipa_ctx->debug_info->init.rx_reo_ring_size = dp_ipa->reo2sw5.size;
			ipa_ctx->debug_info->init.rx_refill_ring_size = dp_ipa->ipa2wbm_ring[0].size;
			ipa_ctx->debug_info->init.rx_reo_ring_base_pa = dp_ipa->reo2sw5.paddr;
			ipa_ctx->debug_info->init.rx_refill_ring_base_pa = dp_ipa->ipa2wbm_ring[0].paddr;
			ipa_ctx->debug_info->init.rx_reo_tp_paddr = ipa_ctx->ipa_uc_rx_rsc.ipa_reo_tp_paddr;
			ipa_ctx->debug_info->init.rx_refill_hp_paddr = ipa_ctx->ipa_uc_rx_rsc.ipa_rx_refill_buf_hp_paddr;
			ipa_ctx->debug_info->init.rx_pkt_offset = ab->hal.hal_desc_sz + L3_HEADER_PADDING;

			/* SMMU state */
			if (pci_priv)
				ipa_ctx->debug_info->init.smmu_s1_enable = pci_priv->ath12k_pci_extn.smmu_s1_enable;

			ipa_ctx->debug_info->init.is_db_ddr_mapped = ipa_ctx->is_db_ddr_mapped;

			spin_unlock_bh(&ipa_ctx->debug_info_lock);
		}
	}

	return 0;
}

/**
 * ath12k_wifi8_ipa_iface_context_init - Allocate iface_context and all
 * session-indexed arrays for the WiFi8 cumac ipa_ctx.
 *
 * WiFi8 uses a single cumac ipa_ctx for the entire group (3 SoCs):
 *   max_iface = 48 (ATH12K_IPA_MAX_IFACE_WIFI8 = 3 × 16)
 *   max_session_id =  256 (ATH12K_MAX_AHVIF_ID + 1)
 *   invalid_session_id = 0 (ATH12K_INVALID_AHVIF_ID)
 *   wdi_version = IPA_WDI_6
 *
 * Return: 0 on success, negative errno on failure.
 */
static int ath12k_wifi8_ipa_iface_context_init(struct ath12k_ipa *ipa_ctx)
{
	struct ath12k_ipa_iface_context *iface_context;
	int i;

	ipa_ctx->max_iface = ATH12K_IPA_MAX_IFACE_WIFI8;
	ipa_ctx->max_session_id = ATH12K_MAX_AHVIF_ID + 1;
	ipa_ctx->invalid_session_id = ATH12K_INVALID_AHVIF_ID;
	ipa_ctx->wdi_version = IPA_WDI_6;

	/* Allocate iface_context array */
	ipa_ctx->iface_context = vzalloc(array_size(ipa_ctx->max_iface,
					 sizeof(*ipa_ctx->iface_context)));
	if (!ipa_ctx->iface_context)
		return -ENOMEM;

	/* Allocate session-indexed arrays */
	ipa_ctx->vdev_to_iface = vzalloc(array_size(ipa_ctx->max_session_id,
					 sizeof(*ipa_ctx->vdev_to_iface)));
	if (!ipa_ctx->vdev_to_iface)
		goto err_free_iface;
	/* init to max_iface ("no iface" sentinel); vzalloc gives 0 which
	 * collides with valid iface_context index 0 for WiFi8
	 */
	memset(ipa_ctx->vdev_to_iface, ipa_ctx->max_iface,
	       array_size(ipa_ctx->max_session_id, sizeof(*ipa_ctx->vdev_to_iface)));

	ipa_ctx->session_link_mask = vzalloc(array_size(ipa_ctx->max_session_id,
					     sizeof(*ipa_ctx->session_link_mask)));
	if (!ipa_ctx->session_link_mask)
		goto err_free_vdev_to_iface;

	/* Initialize iface_context slots */
	for (i = 0; i < ipa_ctx->max_iface; i++) {
		iface_context = &ipa_ctx->iface_context[i];
		iface_context->ipa_ctx = ipa_ctx;
		iface_context->iface_id = i;
		iface_context->dev = NULL;
		iface_context->device_mode = ATH12K_IPA_MAX_NO_OF_MODE;
		iface_context->session_id = ipa_ctx->invalid_session_id;
		atomic_set(&iface_context->conn_count, 0);
		atomic_set(&iface_context->disconn_count, 0);
		spin_lock_init(&iface_context->interface_lock);
	}

	ath12k_ipa_info(ipa_ctx->ab,
			"WiFi8: iface_context[%u] allocated (cumac), wdi_version=%u",
			ipa_ctx->max_iface, ipa_ctx->wdi_version);

	ath12k_wifi8_dp_ipa_debugfs_init(ipa_ctx->ab->debugfs_soc, ipa_ctx);
	return 0;

err_free_vdev_to_iface:
	vfree(ipa_ctx->vdev_to_iface);
	ipa_ctx->vdev_to_iface = NULL;
err_free_iface:
	vfree(ipa_ctx->iface_context);
	ipa_ctx->iface_context = NULL;
	return -ENOMEM;
}

/**
 * ath12k_wifi8_ipa_iface_context_deinit - Free all WiFi8 IPA arrays.
 */
static void ath12k_wifi8_ipa_iface_context_deinit(struct ath12k_ipa *ipa_ctx)
{
	vfree(ipa_ctx->session_link_mask);
	ipa_ctx->session_link_mask = NULL;
	vfree(ipa_ctx->vdev_to_iface);
	ipa_ctx->vdev_to_iface = NULL;
	vfree(ipa_ctx->iface_context);
	ipa_ctx->iface_context = NULL;
	ipa_ctx->max_iface = 0;
	ipa_ctx->max_session_id = 0;
	ipa_ctx->invalid_session_id = ATH12K_INVALID_AHVIF_ID;
}

/**
 * ath12k_wifi8_ipa_get_session_id - Return the group-wide ahvif_id as session ID.
 *
 * WiFi8 uses a single cumac ipa_ctx for all SoCs in the group. Each vif
 * gets a globally unique ahvif_id (1..63) allocated from a 64-bit bitmap.
 * The firmware sets global_vdev_id = ahvif_id, so the skb CB vdev_id field
 * already contains ahvif_id in the RX exception path — no changes needed there.
 */
static u16 ath12k_wifi8_ipa_get_session_id(struct ath12k_link_vif *arvif)
{
	return arvif->ahvif->dp_vif.ahvif_id;
}

static int
ath12k_wifi8_dp_ipa_set_ipa_ctx_for_all_ab(struct ath12k_ipa *ipa_ctx)
{
	struct ath12k_hw_group *ag;
	struct ath12k_base *ab;
	int i;

	ag = ath12k_core_get_ag();
	if (!ag) {
		ath12k_ipa_err(NULL, "ag is NULL");
		return -EINVAL;
	}

	mutex_lock(&g_ipa_teardown_lock);
	for (i = 0; i < ag->num_devices; i++) {
		ab = ag->ab[i];
		if (!ab || IPA_CTX(ab) == ipa_ctx)
			continue;   /* already holds a reference (includes owner) */

		if (IPA_CTX(ab)) {
			/* On initial probe each device holds an independent bare
			 * context (refcount 1, no arch_ops).  On recovery/re-init
			 * multiple devices may share the same context with
			 * arch_ops set — kfree would double-free if two devices
			 * point to the same allocation.  Use detach so the
			 * context is freed only when the last reference drops.
			 */
			ath12k_dp_ipa_detach(ab);
		}

		kref_get(&ipa_ctx->ref);
		/* Pairs with rcu_dereference() in ath12k_ipa_enqueue_evt() */
		rcu_assign_pointer(IPA_CTX(ab), ipa_ctx);
	}
	mutex_unlock(&g_ipa_teardown_lock);
	return 0;
}

/* Undo the group-wide context assignment made by set_ipa_ctx_for_all_ab.
 * Call before releasing the owner so that non-owner refcounts are dropped
 * first and the context is freed only once the owner drops its reference. */
static void
ath12k_wifi8_dp_ipa_unset_group_ctx(struct ath12k_ipa *ipa_ctx,
				    struct ath12k_base *owner_ab)
{
	struct ath12k_hw_group *ag = ath12k_core_get_ag();
	struct ath12k_base *ab;
	int i;

	if (!ag)
		return;

	for (i = 0; i < ag->num_devices; i++) {
		ab = ag->ab[i];
		if (!ab || ab == owner_ab)
			continue;
		if (IPA_CTX(ab) == ipa_ctx)
			ath12k_dp_ipa_detach(ab);
	}
}

/* ieee80211_stop/wake_queues() are no-ops for ath12k: HAS_TX_QUEUE is set
 * unconditionally in ath12k_mac_hw_register(), so mac80211 never sets up
 * wake_txqs_tasklet and the stop/wake calls never propagate to the netdev.
 * Use netif_tx_{stop,wake}_all_queues() directly on each vif's netdev so
 * that real backpressure reaches the kernel qdisc and the TCP stack.
 */

/* Per-cpu TX stats — eliminates cross-CPU atomic cache-line bouncing */
DEFINE_PER_CPU(struct ipa_tx_pcpu_stats, ipa_tx_pcpu);
EXPORT_PER_CPU_SYMBOL(ipa_tx_pcpu);

const char * const ipa_notelig_reason_str[NOTELIG_MAX] = {
	[NOTELIG_UNKNOWN]    = "unknown",
	[NOTELIG_NO_HW_ENCAP] = "no HW_80211_ENCAP",
	[NOTELIG_MCAST]      = "mcast",
	[NOTELIG_EAPOL]      = "EAPOL",
	[NOTELIG_RAW_MODE]   = "raw mode",
	[NOTELIG_SAWF_SDWF]  = "SAWF/SDWF mark",
};
/**
 * ath12k_wifi8_ipa_iface_ctx_stop - stop TX on every IPA-registered netdev.
 *
 * mac80211's ieee80211_iterate_active_interfaces_atomic unconditionally skips
 * NL80211_IFTYPE_AP_VLAN, so p0m0.stax (WDS client) would never be stopped
 * via that iterator.  Walk iface_context[] directly instead — it holds every
 * netdev that has completed IPA registration (AP and AP_VLAN alike), which is
 * exactly the set contributing to IPA backpressure.
 */
static void ath12k_wifi8_ipa_iface_ctx_stop(struct ath12k_ipa *ipa_ctx)
{
	struct ath12k_ipa_iface_context *ctx;
	struct net_device *ndev;
	int i;

	if (!ipa_ctx->iface_context)
		return;

	rcu_read_lock();
	for (i = 0; i < ipa_ctx->max_iface; i++) {
		ctx = &ipa_ctx->iface_context[i];

		spin_lock_bh(&ctx->interface_lock);
		if (ctx->session_id != ipa_ctx->invalid_session_id &&
		    ctx->net_dev.ifindex) {
			ndev = dev_get_by_index_rcu(&init_net, ctx->net_dev.ifindex);
			if (ndev)
				netif_tx_stop_all_queues(ndev);
		}
		spin_unlock_bh(&ctx->interface_lock);
	}
	rcu_read_unlock();
}

/**
 * ath12k_wifi8_ipa_iface_ctx_wake - wake TX on every IPA-registered netdev.
 */
static void ath12k_wifi8_ipa_iface_ctx_wake(struct ath12k_ipa *ipa_ctx)
{
	struct ath12k_ipa_iface_context *ctx;
	struct net_device *ndev;
	int i;

	if (!ipa_ctx->iface_context)
		return;

	rcu_read_lock();
	for (i = 0; i < ipa_ctx->max_iface; i++) {
		ctx = &ipa_ctx->iface_context[i];

		spin_lock_bh(&ctx->interface_lock);
		if (ctx->session_id != ipa_ctx->invalid_session_id &&
		    ctx->net_dev.ifindex) {
			ndev = dev_get_by_index_rcu(&init_net, ctx->net_dev.ifindex);
			if (ndev)
				netif_tx_wake_all_queues(ndev);
		}
		spin_unlock_bh(&ctx->interface_lock);
	}
	rcu_read_unlock();
}

static void ath12k_wifi8_dp_ipa_tx_complete(struct ath12k_ipa *ipa_ctx,
					    struct sk_buff *skb)
{
	atomic_dec(&ipa_ctx->tx_outstanding);

	/*
	 * Wake queues only when:
	 *   1. they were explicitly stopped (queues_stopped == 1), AND
	 *   2. outstanding has drained to the low watermark (max/2)
	 * iface_ctx_wake covers all IPA-registered netdevs (AP + AP_VLAN).
	 */
	if (unlikely(atomic_read(&ipa_ctx->queues_stopped) &&
		     atomic_read(&ipa_ctx->tx_outstanding) <=
				(int)(ipa_ctx->offload_max_pkts / 2) &&
		     atomic_cmpxchg(&ipa_ctx->queues_stopped, 1, 0))) {
		this_cpu_inc(ipa_tx_pcpu.qwake_count);
		ath12k_wifi8_ipa_iface_ctx_wake(ipa_ctx);
	}

	dev_kfree_skb_any(skb);
}

static int ath12k_wifi8_dp_ipa_sw_fallback(struct sk_buff *skb)
{
	if (likely(skb->ip_summed != CHECKSUM_PARTIAL))
		return 0;

	if (skb_is_gso(skb)) {
		WARN_ON_ONCE(1);
		return -EOPNOTSUPP;
	}

	return skb_checksum_help(skb);
}

int ath12k_wifi8_dp_ipa_xmit(struct ath12k *ar, struct sk_buff *skb,
			     const struct ath12k_skb_cb *skb_cb,
			     bool is_mcast)
{
	struct ath12k_ipa *ipa_ctx;
	enum ipa_notelig_reason notelig_reason = NOTELIG_UNKNOWN;
	u16 qmap;
	int ret;

	ipa_ctx = IPA_CTX(ar->ab);
	if (unlikely(!ipa_ctx || !READ_ONCE(ipa_ctx->tx_ready)))
		return -EINVAL;

	qmap = skb_get_queue_mapping(skb);
	if (likely(qmap < IEEE80211_NUM_ACS))
		this_cpu_inc(ipa_tx_pcpu.queue_count[qmap]);

	/* ---- Per-packet eligibility ---- */

	/* Only Ethernet-encap (HW 802.11 encap) — IPA parses Ethernet frames */
	if (unlikely(!(skb_cb->flags & ATH12K_SKB_HW_80211_ENCAP))) {
		notelig_reason = NOTELIG_NO_HW_ENCAP;
		goto not_eligible;
	}

	/* Unicast only — multicast needs per-link copy and GSN for MLO */
	if (unlikely(is_mcast)) {
		notelig_reason = NOTELIG_MCAST;
		goto not_eligible;
	}

	/* EAPOL must reach firmware for key negotiation */
	if (unlikely(skb->protocol == cpu_to_be16(ETH_P_PAE))) {
		notelig_reason = NOTELIG_EAPOL;
		goto not_eligible;
	}

	/* Raw mode: verbatim 802.11 frames; IPA expects Ethernet */
	if (unlikely(test_bit(ATH12K_GROUP_FLAG_RAW_MODE, &ar->ab->ag->flags))) {
		notelig_reason = NOTELIG_RAW_MODE;
		goto not_eligible;
	}

	/* SAWF/SDWF QoS-tagged frames need TCL per-TID queue steering */
	if (unlikely(skb->mark & (SDWF_VALID_MASK | QOS_TAG_MASK))) {
		notelig_reason = NOTELIG_SAWF_SDWF;
		goto not_eligible;
	}

	/* tx_ready guarantees offload_max_pkts > 0 */
	{
		int hi = (int)ipa_ctx->offload_max_pkts;
		int cur = atomic_inc_return(&ipa_ctx->tx_outstanding);

		if (unlikely(cur > hi)) {
			atomic_dec(&ipa_ctx->tx_outstanding);
			this_cpu_inc(ipa_tx_pcpu.qstop_count);
			atomic_set(&ipa_ctx->queues_stopped, 1);
			ath12k_wifi8_ipa_iface_ctx_stop(ipa_ctx);
			this_cpu_inc(ipa_tx_pcpu.total_sw_count);
			dev_kfree_skb_any(skb);
			return 0;
		}
	}

	/* ---- Hand skb to IPA ---- */
	ret = ipa_wdi_offload_tx_dp_per_inst(ipa_ctx->hdl, skb);

	if (likely(!ret)) {
		this_cpu_inc(ipa_tx_pcpu.ipa_count);
		return 0;
	}

	/* Submission failed — undo counter increment */
	atomic_dec(&ipa_ctx->tx_outstanding);

	if (ret == -EAGAIN || ret == -ENOSPC) {
		this_cpu_inc(ipa_tx_pcpu.busy_count);
		atomic_set(&ipa_ctx->queues_stopped, 1);
		ath12k_wifi8_ipa_iface_ctx_stop(ipa_ctx);
		this_cpu_inc(ipa_tx_pcpu.total_sw_count);
		dev_kfree_skb_any(skb);
		return 0;
	}

	this_cpu_inc(ipa_tx_pcpu.total_sw_count);
	if (ath12k_wifi8_dp_ipa_sw_fallback(skb))
		goto drop;
	return ret;

not_eligible:
	this_cpu_inc(ipa_tx_pcpu.notelig_count[notelig_reason]);
	this_cpu_inc(ipa_tx_pcpu.sw_count);
	this_cpu_inc(ipa_tx_pcpu.total_sw_count);
	if (ath12k_wifi8_dp_ipa_sw_fallback(skb))
		goto drop;
	return -EINVAL;

drop:
	dev_kfree_skb_any(skb);
	return 0;
}
EXPORT_SYMBOL(ath12k_wifi8_dp_ipa_xmit);

/**
 * ath12k_wifi8_dp_ipa_w2i() - IPA RX-exception and TX-completion handler
 * @priv: ath12k_ipa context registered at pipe-connect time
 * @evt:  IPA_WRITE_DONE (TX completion) or IPA_RECEIVE (RX exception)
 * @data: skb pointer
 *
 * IPA_WRITE_DONE: a skb previously submitted via
 *   ipa_wdi_offload_tx_dp_per_inst() has been consumed by IPA HW.
 *   Decrement the in-flight counter and wake mac80211 TX queues when
 *   the counter falls to or below the low watermark.
 *
 * IPA_RECEIVE: an RX exception frame has been delivered by IPA.
 *   Look up the peer and hand the frame to mac80211.
 *
 * Context: softirq (GSI NAPI); must not sleep.
 */
static void ath12k_wifi8_dp_ipa_w2i(void *priv,
				    enum ipa_dp_evt_type evt,
				    unsigned long data)
{
	struct sk_buff *skb = (struct sk_buff *)data;
	struct ath12k_ipa *ipa_ctx;
	struct ethhdr *eth;
	struct ath12k_base *cumac_ab;
	struct ath12k_dp *cumac_dp;
	struct ath12k_pdev_dp *cumac_dp_pdev, *dp_pdev;
	struct ath12k *cumac_ar, *ar;
	struct ieee80211_hw *hw;
	struct ath12k_dp_peer *dp_peer;
	struct ath12k_dp_link_peer *dp_link_peer;
	struct ieee80211_rx_status *status;
	struct ath12k_link_vif *cumac_arvif;
	struct ath12k_dp_hw_group *dp_hw_grp;
	struct ieee80211_vif *vif;
	struct wireless_dev *wdev;
	struct net_device *dev;
	int i;
	u16 peer_id;
	u8 vdev_id, hw_link_id;

	/* IPA_WRITE_DONE: TX completion for a skb previously submitted via
	 * ipa_wdi_offload_tx_dp_per_inst().  Handle before IPA_RECEIVE to
	 * keep the TX hot-path branch prediction efficient.
	 */
	if (evt == IPA_WRITE_DONE) {
		ipa_ctx = (struct ath12k_ipa *)priv;
		if (unlikely(!ipa_ctx)) {
			ath12k_ipa_err(NULL, "IPA_WRITE_DONE: ipa_ctx is NULL");
			if (skb)
				dev_kfree_skb_any(skb);
			return;
		}

		if (!skb) {
			if (!atomic_cmpxchg(&ipa_ctx->queues_stopped, 1, 0))
				return;
			this_cpu_inc(ipa_tx_pcpu.pm_wake);
			ath12k_wifi8_ipa_iface_ctx_wake(ipa_ctx);
			return;
		}

		ath12k_wifi8_dp_ipa_tx_complete(ipa_ctx, skb);
		return;
	}

	if (!skb) {
		ath12k_ipa_err(NULL, "skb is NULL");
		return;
	}

	if (evt != IPA_RECEIVE) {
		ath12k_ipa_err(NULL, "ipa gave wrong event: 0x%X", evt);
		goto drop;
	}

	ipa_ctx = (struct ath12k_ipa *)priv;
	if (!ipa_ctx) {
		ath12k_ipa_err(NULL, "ipa_ctx is NULL, dropping pkt");
		if (evt == IPA_RECEIVE)
			dev_kfree_skb_any(skb);
		return;
	}
	ipa_ctx->stats.rx_excep++;

	cumac_ab = READ_ONCE(ipa_ctx->ab);
	if (!cumac_ab) {
		/* Context orphaned after owner SoC removal — drop silently. */
		dev_kfree_skb_any(skb);
		return;
	}
	cumac_dp = ath12k_ab_to_dp(cumac_ab);
	dp_hw_grp = cumac_dp->dp_hw_grp;

	eth = skb_eth_hdr(skb);
	peer_id = ath12k_ipa_cb_get_ta_peer_id((const struct ipa_wdi6_rx_skb_cb *)skb->cb);
	vdev_id = ath12k_ipa_cb_get_vap_id((const struct ipa_wdi6_rx_skb_cb *)skb->cb);
	hw_link_id = ath12k_ipa_cb_get_hw_link_id((const struct ipa_wdi6_rx_skb_cb *)skb->cb);

	rcu_read_lock();

	dp_pdev = ath12k_dp_hw_grp_to_dp_pdev(cumac_dp->dp_hw_grp, hw_link_id);
	if (!dp_pdev) {
		ath12k_ipa_err(cumac_ab, "IPA_W2I: dp_pdev NULL for hw_link_id=%u", hw_link_id);
		rcu_read_unlock();
		goto drop;
	}

	dp_peer = ath12k_dp_peer_find_by_peerid_index(dp_pdev->dp, dp_pdev, peer_id);
	if(!dp_peer) {
		ath12k_ipa_err(cumac_ab, "IPA_W2I: dp_peer NULL for hw_link_id=%u peer_id %u", hw_link_id, peer_id);
		rcu_read_unlock();
		goto drop;
	}

	if (eth->h_proto == cpu_to_be16(ETH_P_PAE)) {
		ipa_ctx->stats.rx_eapol++;
		vif = ath12k_dp_peer_get_vif(dp_peer);
		if (!vif) {
			ath12k_ipa_err(cumac_ab, "IPA_W2I EAPOL: vif NULL peer_id=%u", peer_id);
			rcu_read_unlock();
			goto drop;
		}
		wdev = ieee80211_vif_to_wdev(vif);
		if (!wdev || !wdev->netdev) {
			ath12k_ipa_err(cumac_ab, "IPA_W2I EAPOL: wdev/netdev NULL peer_id=%u", peer_id);
			rcu_read_unlock();
			goto drop;
		}
		dev = wdev->netdev;
		skb->protocol = eth_type_trans(skb, dev);
		cfg80211_rx_control_port(dev, skb, false, -1);
		pr_err_ratelimited("ath12k IPA_W2I: EAPOL delivered via ctrl port peer_id=%u proto=0x%x dev=%s\n",
				   peer_id, be16_to_cpu(eth->h_proto), dev->name);
		rcu_read_unlock();
		return;
	}

/*
	if (!dp_peer->is_authorized) {
		ath12k_ipa_err(cumac_ab, "peer is unauthorized. peer_id=%d src=%pM dst=%pM proto=0x%X dp_peer->addr=%pM",
			       peer_id, eth->h_source, eth->h_dest,
			       cpu_to_be16(eth->h_proto), dp_peer->addr);
		rcu_read_unlock();
		goto drop;
	}
*/
	hw = dp_pdev->hw;
	ar = dp_pdev->ar;
	skb->protocol = eth->h_proto;

	/* reset skb cb and fill with ieee80211_rx_status */
	memset(skb->cb, 0, sizeof(skb->cb));
	status = IEEE80211_SKB_RXCB(skb);

	status->flag |= RX_FLAG_8023;
	status->band = ar->rx_channel->band;

	status->link_id = dp_peer->hw_links[dp_pdev->hw_link_id];
	status->link_valid = true;

	ath12k_dp_ipa_mac80211_rx(hw, dp_peer->sta, skb);
	ipa_ctx->stats.sent_to_mac++;
	rcu_read_unlock();
	return;
drop:
	ipa_ctx->stats.rx_drop_excep++;
	dev_kfree_skb_any(skb);
	return;
}

static u32 ath12k_wifi8_dp_ipa_rx_default_routing(u32 reo_dest, struct ath12k_base *ab)
{
	if (dp_ipa_enable() && !ath12k_cfg_get(ab, ATH12K_INI_DP_IPA_SFE_ENABLE))
		return ATH12K_DP_WIFI8_REO2SW5_RDI;

	return reo_dest;
}

static struct ath12k_ipa_arch_ops ipa_wifi8_arch_ops = {
	.dp_srng_cleanup = ath12k_wifi8_dp_ipa_srng_deinit,
	.dp_srng_setup = ath12k_wifi8_dp_ipa_srng_setup,
	.dp_srng_get_rsrc = ath12k_wifi8_dp_ipa_srng_get_rsrc,
	.dp_rx_default_routing = ath12k_wifi8_dp_ipa_rx_default_routing,
	.dp_rxdma_buf_setup = NULL,
	.dp_get_tx_bank_id = NULL,
	.dp_rx_buf_smmu_map_unmap = ath12k_wifi8_dp_ipa_rx_buf_smmu_map_unmap,
	.dp_srng_rx_init = ath12k_wifi8_dp_ipa_ipa2wbm_idle_buf_ring_init,
	.ipa_set_rx_doorbell_paddr = ath12k_wifi8_dp_ipa_set_rx_doorbell_paddr,
	.ipa_set_tx_doorbell_paddr = ath12k_wifi8_dp_ipa_set_tx_doorbell_paddr,
	.ipa_tx_comp_ring_init_hp = ath12k_wifi8_dp_ipa_tx_comp_ring_init_hp,
	.ipa_tx_buffer_attach = NULL,
	.dp_rx_pipe_set_rdi = ath12k_wifi8_dp_ipa_rx_pipe_set_rdi,
	.ipa_get_wdi_version = ath12k_wifi8_dp_ipa_get_wdi_version,
	.ipa_iface_setup_set_metadata = ath12k_wifi8_dp_ipa_set_metadata,
	.ipa_iface_setup_set_vp_num = ath12k_wifi8_dp_ipa_iface_setup_set_vp_num,
	.ipa_iface_cleanup_vp_num = ath12k_wifi8_dp_ipa_iface_cleanup_vp_num,
	.ipa_iface_setup_set_intf_idx = ath12k_wifi8_dp_ipa_iface_setup_set_intf_idx,
	.ipa_client_connect_ex = NULL,
	.ipa_client_disconnect = NULL,
	.ipa_iface_context_init = ath12k_wifi8_ipa_iface_context_init,
	.ipa_iface_context_deinit = ath12k_wifi8_ipa_iface_context_deinit,
	.ipa_get_session_id = ath12k_wifi8_ipa_get_session_id,
	.ipa_initialize_default = NULL,
	.ipa_uc_offload_enable = NULL,
	.dp_ipa_w2i = ath12k_wifi8_dp_ipa_w2i,
	.debugfs_register = ath12k_wifi8_debugfs_register_tqm2sw6,
	.evt_entry_add = ath12k_wifi8_ipa_evt_entry_add,
	.dp_ssr_teardown = ath12k_wifi8_dp_ipa_deinit,
};

ssize_t
ath12k_wifi8_dump_ipa_ring_stats(struct ath12k_base *ab,
				 struct ath12k_dp_wifi8 *dp_wifi8,
				 char *buf, int size)
{
	struct ath12k_dp_wifi8_ipa *dp_ipa;
	int len = 0;

	if (!ab->is_cumac_chip)
		return 0;

	dp_ipa = ath12k_wifi8_get_ipa_dp(dp_wifi8);
	if (!dp_ipa)
		return 0;

	len += ath12k_hal_dump_ipa_ring_stats(ab, HAL_PPE2TCL,
					      dp_ipa->ipa2tcl_ring.ring_id,
					      "IPA2TCL",
					      buf + len, size - len);

	len += ath12k_hal_dump_ipa_ring_stats(ab, HAL_TQM2PPE,
					      dp_ipa->tqm2ipa_ring.ring_id,
					      "TQM2IPA",
					      buf + len, size - len);

	len += ath12k_hal_dump_ipa_ring_stats(ab, HAL_REO_DST,
					      dp_ipa->reo2sw5.ring_id,
					      "IPA_Reo_dst",
					      buf + len, size - len);

	len += ath12k_hal_dump_ipa_ring_stats(ab, HAL_PPE2WBM_BUF,
					      dp_ipa->ipa2wbm_ring[ATH12K_DP_WIFI8_IPA2WBM_IPA].ring_id,
					      "WBM_IPA_buf_ipa",
					      buf + len, size - len);

	len += ath12k_hal_dump_ipa_ring_stats(ab, HAL_PPE2WBM_BUF,
					      dp_ipa->ipa2wbm_ring[ATH12K_DP_WIFI8_IPA2WBM_HOST].ring_id,
					      "WBM_IPA_buf_host",
					      buf + len, size - len);

	len += ath12k_hal_dump_ipa_ring_stats(ab, HAL_PPE2WBM_IDLE_BUF,
					      dp_ipa->ipa2wbm_idle_buf_ring.ring_id,
					      "WBM_IPA_idle_buf",
					      buf + len, size - len);

	return len;
}

/* One-time IPA ring allocation from umac_alloc; persists across SSR */
int ath12k_wifi8_dp_ipa_alloc(struct ath12k_base *ab)
{
	struct ath12k_dp *dp = ath12k_ab_to_dp(ab);
	struct ath12k_dp_wifi8 *dp_wifi8 = ath12k_get_dp_wifi8(dp);
	u64 orig_dma_mask;
	int ret;

	/* Same INI gate init() uses via ath12k_ipa_update_ipa_config() */
	if (!(ath12k_cfg_get(ab, ATH12K_INI_DP_IPA_OFFLOAD_CONFIG) &
	      ATH12K_IPA_ENABLE_MASK))
		return 0;

	dp_wifi8->extn.ipa = kzalloc(sizeof(*dp_wifi8->extn.ipa), GFP_KERNEL);
	if (!dp_wifi8->extn.ipa)
		return -ENOMEM;

	dp_wifi8->extn.ipa->dp_wifi8 = dp_wifi8;

	/*
	 * Limit phys address within 32 bit space during ring allocation since
	 * IPA cannot handle larger address space.
	 */
	orig_dma_mask = dma_get_mask(ab->dev);
	ret = dma_set_mask_and_coherent(ab->dev, DMA_BIT_MASK(32));
	if (ret) {
		ath12k_ipa_err(ab, "failed to set DMA_BIT_MASK(32): %d", ret);
		dma_set_mask_and_coherent(ab->dev, orig_dma_mask);
		goto err_free_container;
	}

	ret = ath12k_wifi8_dp_rx_ring_alloc_ipa(ab);
	dma_set_mask_and_coherent(ab->dev, orig_dma_mask);
	if (ret) {
		ath12k_ipa_err(ab, "failed to alloc RX rings");
		goto err_free_container;
	}

	ret = ath12k_wifi8_dp_tx_ring_alloc_ipa(ab);
	if (ret) {
		ath12k_ipa_err(ab, "failed to alloc tx ipa extn rings :%d", ret);
		goto err_rx_free;
	}

	return 0;

err_rx_free:
	ath12k_wifi8_dp_rx_ring_free_ipa(ab);
err_free_container:
	kfree(dp_wifi8->extn.ipa);
	dp_wifi8->extn.ipa = NULL;
	return ret;
}

/* Counterpart to ath12k_wifi8_dp_ipa_alloc(), from umac_free */
void ath12k_wifi8_dp_ipa_free(struct ath12k_base *ab)
{
	struct ath12k_dp *dp = ath12k_ab_to_dp(ab);
	struct ath12k_dp_wifi8 *dp_wifi8 = ath12k_get_dp_wifi8(dp);

	if (!dp_wifi8->extn.ipa)
		return;

	ath12k_wifi8_dp_tx_ring_cleanup_ipa(ab);
	ath12k_wifi8_dp_rx_ring_free_ipa(ab);

	kfree(dp_wifi8->extn.ipa);
	dp_wifi8->extn.ipa = NULL;
}

/* Per-cycle teardown of the shared ipa_ctx by its owner. Caller holds
 * g_ipa_teardown_lock; a second caller finds IPA_CTX(ab) NULL.
 */
static void ath12k_wifi8_dp_ipa_teardown_locked(struct ath12k_base *ab)
{
	struct ath12k_ipa *ipa_ctx = IPA_CTX(ab);

	ath12k_wifi8_dp_ipa_tqm2sw6_poller_stop(ab);

	if (!ipa_ctx)
		return;

	ath12k_ipa_cc_deinit(ab);
	ath12k_wifi8_dp_ipa_unset_group_ctx(ipa_ctx, ab);
	ath12k_dp_ipa_plugin_deregister_ops_extn(ab);
}

int
ath12k_wifi8_dp_ipa_init(struct ath12k_base *ab)
{
	int ret;
	struct ath12k_dp *dp = ath12k_ab_to_dp(ab);
	struct ath12k_dp_wifi8 *dp_wifi8 = ath12k_get_dp_wifi8(dp);
	struct ath12k_ipa *ipa_ctx;

	ret = ath12k_dp_ipa_plugin_register_ops_extn(ab);
	if (ret) {
		ath12k_ipa_err(ab, "failed to allocate ipa_ctx");
		return ret;
	}

	ipa_ctx = IPA_CTX(ab);
	ipa_ctx->arch_ops = &ipa_wifi8_arch_ops;

	ath12k_ipa_update_ipa_config(ab);
	if (!dp_ipa_enable())
		return 0;

	/* Allocated by ath12k_wifi8_dp_ipa_alloc() under the same INI gate */
	if (WARN_ON_ONCE(!dp_wifi8->extn.ipa)) {
		ret = -EINVAL;
		goto err_deregister;
	}

	/* Allocate and initialize IPA debug_info */
	ipa_ctx->debug_info = kzalloc(sizeof(struct ath12k_ipa_debug_info),
	                            GFP_KERNEL);
	if (!ipa_ctx->debug_info) {
		ath12k_ipa_err(ab, "Failed to allocate debug_info");
		ret = -ENOMEM;
		goto err_deregister;
	}

	/* Initialize debug_info lock */
	spin_lock_init(&ipa_ctx->debug_info_lock);

	/* Initialize header */
	ipa_ctx->debug_info->cumac_enabled = 1;
	ipa_ctx->debug_info->central_chip_id = ab->device_id;

	/* Count active chips in group */
	if (ab->ag) {
		struct ath12k_hw_group *ag = ab->ag;
		int i;
		ipa_ctx->debug_info->num_active_chips = 0;
		for (i = 0; i < ag->num_devices; i++) {
			if (ag->ab[i] && !ag->ab[i]->is_bypassed)
				ipa_ctx->debug_info->num_active_chips++;
		}
	}

	ath12k_ipa_info(ab, "IPA debug_info initialized: %u chips, size=%zu bytes",
	                ipa_ctx->debug_info->num_active_chips,
	                sizeof(struct ath12k_ipa_debug_info));

	ret = ath12k_wifi8_dp_ipa_set_ipa_ctx_for_all_ab(ipa_ctx);
	if (ret) {
		ath12k_ipa_err(ab, "failed to set ipa_ctx for all ab");
		goto err_deregister;
	}

	ret = ath12k_dp_ipa_register_is_ipa_ready(ab);
	if (ret) {
		ath12k_err(ab, "IPA: ipa init failed");
		goto err_deregister;
	}

	return 0;

err_deregister:
	mutex_lock(&g_ipa_teardown_lock);
	ath12k_wifi8_dp_ipa_teardown_locked(ab);
	mutex_unlock(&g_ipa_teardown_lock);
	return ret;
}

/* Idempotent; a no-op unless @ab is the cumac_dp owner of the shared ctx */
void
ath12k_wifi8_dp_ipa_deinit(struct ath12k_base *ab)
{
	struct ath12k_dp *dp = ath12k_ab_to_dp(ab);
	struct ath12k_dp_hw_group_wifi8 *dp_hw_group_wifi8;

	if (!dp || !dp->dp_hw_grp)
		return;

	dp_hw_group_wifi8 = ath12k_get_dp_hw_group_wifi8(dp->dp_hw_grp);
	if (!dp_hw_group_wifi8 || dp_hw_group_wifi8->cumac_dp != dp)
		return;

	mutex_lock(&g_ipa_teardown_lock);
	ath12k_wifi8_dp_ipa_teardown_locked(ab);
	mutex_unlock(&g_ipa_teardown_lock);
}
