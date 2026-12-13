/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Wi-Fi: SoftAP "MULTI_CANBRIDGE" with a DHCPv4 server, plus an optional
 * station connection to a home network (CONFIG_APP_STA_SSID).
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/dhcpv4_server.h>

#include "app.h"

LOG_MODULE_REGISTER(app_wifi, LOG_LEVEL_INF);

#define WIFI_EVENTS                                                                                \
	(NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT |                        \
	 NET_EVENT_WIFI_AP_ENABLE_RESULT | NET_EVENT_WIFI_AP_STA_CONNECTED |                       \
	 NET_EVENT_WIFI_AP_STA_DISCONNECTED)

#define IPV4_EVENTS (NET_EVENT_IPV4_ADDR_ADD)

static struct net_if *ap_iface;
static struct net_if *sta_iface;
static struct net_mgmt_event_callback wifi_cb;
static struct net_mgmt_event_callback ipv4_cb;
static atomic_t ap_clients;
static bool sta_enabled;

static void sta_connect_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(sta_connect_work, sta_connect_work_fn);

static void wifi_event_handler(struct net_mgmt_event_callback *cb, uint64_t event,
			       struct net_if *iface)
{
	switch (event) {
	case NET_EVENT_WIFI_AP_ENABLE_RESULT:
		LOG_INF("AP \"%s\" is up, open http://%s/", CONFIG_APP_AP_SSID, CONFIG_APP_AP_IP);
		break;
	case NET_EVENT_WIFI_AP_STA_CONNECTED:
		atomic_inc(&ap_clients);
		LOG_INF("AP: client joined (%d)", (int)atomic_get(&ap_clients));
		break;
	case NET_EVENT_WIFI_AP_STA_DISCONNECTED:
		if (atomic_get(&ap_clients) > 0) {
			atomic_dec(&ap_clients);
		}
		LOG_INF("AP: client left (%d)", (int)atomic_get(&ap_clients));
		break;
	case NET_EVENT_WIFI_CONNECT_RESULT: {
		const struct wifi_status *st = cb->info;

		if (st && st->status) {
			LOG_WRN("STA: connect to \"%s\" failed (%d), retry in 10 s",
				CONFIG_APP_STA_SSID, st->status);
			k_work_reschedule(&sta_connect_work, K_SECONDS(10));
		} else {
			LOG_INF("STA: connected to \"%s\", waiting for DHCP", CONFIG_APP_STA_SSID);
		}
		break;
	}
	case NET_EVENT_WIFI_DISCONNECT_RESULT:
		if (sta_enabled) {
			LOG_WRN("STA: disconnected, reconnect in 5 s");
			k_work_reschedule(&sta_connect_work, K_SECONDS(5));
		}
		break;
	default:
		break;
	}
}

static void ipv4_event_handler(struct net_mgmt_event_callback *cb, uint64_t event,
			       struct net_if *iface)
{
	if (iface == sta_iface) {
		char ip[NET_IPV4_ADDR_LEN];

		wifi_sta_ip(ip, sizeof(ip));
		if (ip[0]) {
			LOG_INF("STA: got %s, page is also at http://%s/", ip, ip);
		}
	}
}

static int ap_start(void)
{
	static struct wifi_connect_req_params ap = {0};
	struct net_in_addr addr, mask;
	int ret;

	if (net_addr_pton(NET_AF_INET, CONFIG_APP_AP_IP, &addr) ||
	    net_addr_pton(NET_AF_INET, CONFIG_APP_AP_NETMASK, &mask)) {
		LOG_ERR("bad AP IP/netmask in Kconfig");
		return -EINVAL;
	}

	net_if_ipv4_set_gw(ap_iface, &addr);
	if (net_if_ipv4_addr_add(ap_iface, &addr, NET_ADDR_MANUAL, 0) == NULL) {
		LOG_ERR("cannot set AP address");
	}
	net_if_ipv4_set_netmask_by_addr(ap_iface, &addr, &mask);

	/* DHCP pool starts at .10 */
	addr.s4_addr[3] += 9;
	ret = net_dhcpv4_server_start(ap_iface, &addr);
	if (ret) {
		LOG_ERR("DHCPv4 server start failed (%d)", ret);
	}

	ap.ssid = (const uint8_t *)CONFIG_APP_AP_SSID;
	ap.ssid_length = sizeof(CONFIG_APP_AP_SSID) - 1;
	ap.psk = (const uint8_t *)CONFIG_APP_AP_PSK;
	ap.psk_length = sizeof(CONFIG_APP_AP_PSK) - 1;
	ap.security = ap.psk_length ? WIFI_SECURITY_TYPE_PSK : WIFI_SECURITY_TYPE_NONE;
	ap.channel = WIFI_CHANNEL_ANY;
	ap.band = WIFI_FREQ_BAND_2_4_GHZ;

	ret = net_mgmt(NET_REQUEST_WIFI_AP_ENABLE, ap_iface, &ap, sizeof(ap));
	if (ret) {
		LOG_ERR("AP enable failed (%d)", ret);
	}
	return ret;
}

static void sta_connect_work_fn(struct k_work *work)
{
	static struct wifi_connect_req_params sta = {0};
	int ret;

	sta.ssid = (const uint8_t *)CONFIG_APP_STA_SSID;
	sta.ssid_length = sizeof(CONFIG_APP_STA_SSID) - 1;
	sta.psk = (const uint8_t *)CONFIG_APP_STA_PSK;
	sta.psk_length = sizeof(CONFIG_APP_STA_PSK) - 1;
	sta.security = sta.psk_length ? WIFI_SECURITY_TYPE_PSK : WIFI_SECURITY_TYPE_NONE;
	sta.channel = WIFI_CHANNEL_ANY;
	sta.band = WIFI_FREQ_BAND_2_4_GHZ;

	LOG_INF("STA: connecting to \"%s\"", CONFIG_APP_STA_SSID);
	ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, sta_iface, &sta, sizeof(sta));
	if (ret) {
		LOG_WRN("STA: connect request failed (%d), retry in 10 s", ret);
		k_work_reschedule(&sta_connect_work, K_SECONDS(10));
	}
}

int wifi_start(void)
{
	ap_iface = net_if_get_wifi_sap();
	sta_iface = net_if_get_wifi_sta();

	if (ap_iface == NULL) {
		LOG_ERR("no SoftAP interface");
		return -ENODEV;
	}

	net_mgmt_init_event_callback(&wifi_cb, wifi_event_handler, WIFI_EVENTS);
	net_mgmt_add_event_callback(&wifi_cb);
	net_mgmt_init_event_callback(&ipv4_cb, ipv4_event_handler, IPV4_EVENTS);
	net_mgmt_add_event_callback(&ipv4_cb);

	ap_start();

	if (sizeof(CONFIG_APP_STA_SSID) > 1 && sta_iface != NULL) {
		sta_enabled = true;
		net_dhcpv4_start(sta_iface);
		k_work_schedule(&sta_connect_work, K_SECONDS(2));
	}

	return 0;
}

void wifi_sta_ip(char *buf, size_t len)
{
	buf[0] = '\0';

	if (sta_iface == NULL || sta_iface->config.ip.ipv4 == NULL) {
		return;
	}

	ARRAY_FOR_EACH(sta_iface->config.ip.ipv4->unicast, i) {
		struct net_if_addr_ipv4 *u = &sta_iface->config.ip.ipv4->unicast[i];

		if (u->ipv4.is_used && u->ipv4.address.family == NET_AF_INET) {
			net_addr_ntop(NET_AF_INET, &u->ipv4.address.in_addr, buf, len);
			return;
		}
	}
}

int wifi_ap_clients(void)
{
	return (int)atomic_get(&ap_clients);
}
