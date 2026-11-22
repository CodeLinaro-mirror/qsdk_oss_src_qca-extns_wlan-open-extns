/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 * SPDX-License-Identifier: ISC
 */

#include <linux/version.h>
#include <linux/types.h>
#include <linux/of.h>
#include <linux/module.h>

#include <qca_wifi_nss_plugins.h>
#include <qca_wifi_nss_plugins_ecm.h>

#ifdef QCA_WIFI_NSS_PLUGINS_IPA_FSE
/*
 * qca_wifi_nss_plugins_wifi_set_stream_id()
 *	No-op when IPA FSE owns the datapath; stream_id is not applicable.
 */
static inline void qca_wifi_nss_plugins_wifi_set_stream_id(struct ecm_classifier_wifi_metadata *wifi_metadata,
		struct ath_dp_metadata_param *ath_dp_mdata)
{
}
#else
/*
 * qca_wifi_nss_plugins_wifi_set_stream_id()
 *	If stream_param is valid, extract stream_id and pass it back to ECM
 *	so it can be forwarded to PPE.
 */
static inline void qca_wifi_nss_plugins_wifi_set_stream_id(struct ecm_classifier_wifi_metadata *wifi_metadata,
		struct ath_dp_metadata_param *ath_dp_mdata)
{
	if (ath_dp_mdata->stream_param.valid) {
		wifi_metadata->wifi_mdata.out_stream_id = (uint16_t)ath_dp_mdata->stream_param.stream_id;
		wifi_metadata->wifi_mdata.out_stream_id_valid = (uint8_t)ath_dp_mdata->stream_param.valid;
	}
}
#endif

/*
 * qca_wifi_nss_plugins_get_wifi_metadata()
 *	Fill the wifi metadata and call into wlan driver.
 */
static inline uint32_t qca_wifi_nss_plugins_get_wifi_metadata(struct ecm_classifier_wifi_metadata *wifi_metadata)
{
	struct ath_dp_metadata_param ath_dp_mdata = {0};
	uint32_t skb_mark = 0;

	ath_dp_mdata.mlo_param.in_dest_dev = wifi_metadata->wifi_mdata.dest_dev;
	ath_dp_mdata.mlo_param.in_dest_mac = wifi_metadata->wifi_mdata.dest_mac;
	ath_dp_mdata.mlo_param.out_ppe_ds_node_id = QCA_WIFI_NSS_PLUGINS_METADATA_INVALID_DS_NODE;

	ath_dp_mdata.is_mlo_param_valid = (wifi_metadata->valid_params_flag & ECM_CLASSIFIER_WIFI_MLO_PARAM_VALID);
	ath_dp_mdata.is_sawf_param_valid = 0;

	skb_mark = ath_get_metadata_info(&ath_dp_mdata);

	if (ath_dp_mdata.ast_param.valid) {
		wifi_metadata->wifi_mdata.out_ast_info = ath_dp_mdata.ast_param.ast_info;
		wifi_metadata->wifi_mdata.out_peer_id = ath_dp_mdata.ast_param.hw_peer_id;
		wifi_metadata->wifi_mdata.out_ast_valid = true;
	}

	wifi_metadata->wifi_mdata.out_ppe_ds_node_id = ath_dp_mdata.mlo_param.out_ppe_ds_node_id;

	qca_wifi_nss_plugins_wifi_set_stream_id(wifi_metadata, &ath_dp_mdata);

	return skb_mark;
}

/*
 * Register WiFi related callbacks with ECM WiFi classifier to get the Wi-Fi metadata info.
 */
static struct ecm_classifier_wifi_callbacks qca_wifi_plugin_wifi = {
	.get_wifi_metadata = qca_wifi_nss_plugins_get_wifi_metadata,
};

/*
 * qca_wifi_nss_plugins_wifi_cb_register()
 *	Register WIFI callbacks.
 */
int qca_wifi_nss_plugins_wifi_cb_register(void)
{
	if (ecm_classifier_wifi_callback_register(&qca_wifi_plugin_wifi)) {
		qca_wifi_nss_plugins_warning("ecm wifi classifier Wifi callback registration failed\n");
		return -1;
	}

	qca_wifi_nss_plugins_info_always("Wifi classifier callbacks registered\n");
	return 0;
}

/*
 * qca_wifi_plugin_wifi_cb_unregister()
 *	Unregister Wifi callbacks.
 */
void qca_wifi_nss_plugins_wifi_cb_unregister(void)
{
	ecm_classifier_wifi_callback_unregister();
	qca_wifi_nss_plugins_info_always("Wifi classifier callbacks unregistered\n");
}
