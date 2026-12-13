/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * HTTP server:
 *   GET  /            web page (gzipped index.html)
 *   GET  /api/status  JSON: uptime, LED, chip temperature, Wi-Fi info
 *   POST /api/led     body "on" | "off" | "toggle"
 *   GET  /api/can     JSON: internal CAN state, bridge nodes, last frames
 *   POST /api/gvret   body "on" | "off" | "toggle": stream frames to SavvyCAN
 *   POST /api/cmd     body "bridge <node> <mask>" | "mirror <node> <0|1|2>" |
 *                          "ping <node>"   (node 1..3, 0 = all nodes;
 *                          mirror 0 = off, 1 = channel A, 2 = channel B)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>

#include <multi_canbridge_protocol.h>
#include "app.h"
#include "can_bus.h"
#include "gvret_server.h"

LOG_MODULE_REGISTER(app_web, LOG_LEVEL_INF);

static const uint8_t index_html_gz[] = {
#include "index.html.gz.inc"
};

static struct http_resource_detail_static index_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_STATIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_encoding = "gzip",
		.content_type = "text/html",
	},
	.static_data = index_html_gz,
	.static_data_len = sizeof(index_html_gz),
};

/* ---- GET /api/status ---- */
static int status_handler(struct http_client_ctx *client, enum http_transaction_status status,
			  const struct http_request_ctx *request_ctx,
			  struct http_response_ctx *response_ctx, void *user_data)
{
	static char buf[256];
	char sta_ip[NET_IPV4_ADDR_LEN];
	char temp[16] = "null";
	int mc;
	int len;

	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}

	if (app_chip_temp_mc(&mc) == 0) {
		snprintf(temp, sizeof(temp), "%d.%d", mc / 1000, (mc < 0 ? -mc : mc) % 1000 / 100);
	}
	wifi_sta_ip(sta_ip, sizeof(sta_ip));

	len = snprintf(buf, sizeof(buf),
		       "{\"board\":\"%s\",\"uptime_ms\":%lld,\"led\":%s,\"temp_c\":%s,"
		       "\"ap_ssid\":\"%s\",\"ap_ip\":\"%s\",\"ap_clients\":%d,\"sta_ip\":\"%s\"}",
		       CONFIG_BOARD_TARGET, (long long)k_uptime_get(),
		       app_led_get() ? "true" : "false", temp, CONFIG_APP_AP_SSID,
		       CONFIG_APP_AP_IP, wifi_ap_clients(), sta_ip);

	response_ctx->body = (const uint8_t *)buf;
	response_ctx->body_len = MIN(len, (int)sizeof(buf) - 1);
	response_ctx->final_chunk = true;
	return 0;
}

static struct http_resource_detail_dynamic status_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "application/json",
	},
	.cb = status_handler,
};

/* ---- POST /api/led ---- */
static int led_handler(struct http_client_ctx *client, enum http_transaction_status status,
		       const struct http_request_ctx *request_ctx,
		       struct http_response_ctx *response_ctx, void *user_data)
{
	static char body[16];
	static size_t cursor;

	if (status == HTTP_SERVER_TRANSACTION_ABORTED ||
	    status == HTTP_SERVER_TRANSACTION_COMPLETE) {
		cursor = 0;
		return 0;
	}

	/* the body can arrive in several chunks */
	if (cursor + request_ctx->data_len >= sizeof(body)) {
		cursor = 0;
		return -ENOMEM;
	}
	memcpy(body + cursor, request_ctx->data, request_ctx->data_len);
	cursor += request_ctx->data_len;

	if (status == HTTP_SERVER_REQUEST_DATA_FINAL) {
		body[cursor] = '\0';
		cursor = 0;

		if (strncmp(body, "on", 2) == 0) {
			app_led_set(true);
		} else if (strncmp(body, "off", 3) == 0) {
			app_led_set(false);
		} else if (strncmp(body, "toggle", 6) == 0) {
			app_led_set(!app_led_get());
		} else {
			response_ctx->status = HTTP_400_BAD_REQUEST;
		}
		LOG_INF("LED -> %s", app_led_get() ? "on" : "off");

		response_ctx->body = (const uint8_t *)(app_led_get() ? "on" : "off");
		response_ctx->body_len = strlen((const char *)response_ctx->body);
		response_ctx->final_chunk = true;
	}
	return 0;
}

static struct http_resource_detail_dynamic led_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_POST),
		.content_type = "text/plain",
	},
	.cb = led_handler,
};

/* ---- GET /api/can ---- */
static int can_state_handler(struct http_client_ctx *client, enum http_transaction_status status,
			     const struct http_request_ctx *request_ctx,
			     struct http_response_ctx *response_ctx, void *user_data)
{
	static char json[4096];   /* 16 log lines + 3 nodes fit with margin */

	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}

	response_ctx->body = (const uint8_t *)json;
	response_ctx->body_len = can_bus_state_json(json, sizeof(json));
	response_ctx->final_chunk = true;
	return 0;
}

static struct http_resource_detail_dynamic can_state_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_type = "application/json",
	},
	.cb = can_state_handler,
};

/* ---- POST /api/cmd ---- */

/* "node" in a text command: 1..3 = that node, 0 = all nodes.
 * Returns the node mask, or 0 for an invalid number. */
static uint8_t node_number_to_mask(unsigned long node_number)
{
	if (node_number == 0) {
		return MULTI_CANBRIDGE_ALL_NODES_MASK;
	}
	if (node_number <= MULTI_CANBRIDGE_NODE_COUNT) {
		return (uint8_t)MULTI_CANBRIDGE_NODE_MASK(node_number);
	}
	return 0;
}

/* Parse "<word> <node> [<number>]" and send the matching command frame(s).
 * Returns 0 on success, -EINVAL for a malformed command, or the CAN error. */
static int run_text_command(const char *text)
{
	char *cursor;
	unsigned long node_number;
	unsigned long argument;
	uint8_t node_mask;
	uint8_t argument_byte;

	if (strncmp(text, "bridge ", 7) == 0) {
		node_number = strtoul(text + 7, &cursor, 10);
		argument = strtoul(cursor, NULL, 10);
		node_mask = node_number_to_mask(node_number);
		if (node_mask == 0) {
			return -EINVAL;
		}
		argument_byte = (uint8_t)(argument & (MULTI_CANBRIDGE_FLAG_BRIDGE_A_TO_B |
						      MULTI_CANBRIDGE_FLAG_BRIDGE_B_TO_A));
		return can_bus_send_command(MULTI_CANBRIDGE_OPCODE_BRIDGE, node_mask, &argument_byte, 1);
	}

	if (strncmp(text, "mirror ", 7) == 0) {
		node_number = strtoul(text + 7, &cursor, 10);
		argument = strtoul(cursor, NULL, 10);
		node_mask = node_number_to_mask(node_number);
		if (node_mask == 0 || argument > MULTI_CANBRIDGE_MIRROR_CHANNEL_B) {
			return -EINVAL;
		}
		if (argument == MULTI_CANBRIDGE_MIRROR_OFF) {
			argument_byte = MULTI_CANBRIDGE_MIRROR_OFF;
			return can_bus_send_command(MULTI_CANBRIDGE_OPCODE_MIRROR, node_mask,
						    &argument_byte, 1);
		}
		/* only one node mirrors at a time: a channel can be chosen for one
		 * node, and all the other nodes are switched off first */
		if (node_number == 0) {
			return -EINVAL;
		}
		uint8_t other_nodes = MULTI_CANBRIDGE_ALL_NODES_MASK & (uint8_t)~node_mask;

		argument_byte = MULTI_CANBRIDGE_MIRROR_OFF;
		int ret = can_bus_send_command(MULTI_CANBRIDGE_OPCODE_MIRROR, other_nodes,
					       &argument_byte, 1);
		if (ret != 0) {
			return ret;
		}
		argument_byte = (uint8_t)argument;
		return can_bus_send_command(MULTI_CANBRIDGE_OPCODE_MIRROR, node_mask, &argument_byte, 1);
	}

	if (strncmp(text, "ping ", 5) == 0) {
		node_mask = node_number_to_mask(strtoul(text + 5, NULL, 10));
		if (node_mask == 0) {
			return -EINVAL;
		}
		return can_bus_send_command(MULTI_CANBRIDGE_OPCODE_PING, node_mask, NULL, 0);
	}
	return -EINVAL;
}

static int command_handler(struct http_client_ctx *client, enum http_transaction_status status,
			   const struct http_request_ctx *request_ctx,
			   struct http_response_ctx *response_ctx, void *user_data)
{
	static char body[32];
	static size_t cursor;

	if (status == HTTP_SERVER_TRANSACTION_ABORTED ||
	    status == HTTP_SERVER_TRANSACTION_COMPLETE) {
		cursor = 0;
		return 0;
	}

	/* the body can arrive in several chunks */
	if (cursor + request_ctx->data_len >= sizeof(body)) {
		cursor = 0;
		return -ENOMEM;
	}
	memcpy(body + cursor, request_ctx->data, request_ctx->data_len);
	cursor += request_ctx->data_len;

	if (status == HTTP_SERVER_REQUEST_DATA_FINAL) {
		body[cursor] = '\0';
		cursor = 0;

		int ret = run_text_command(body);

		LOG_INF("cmd \"%s\" -> %d", body, ret);
		if (ret == -EINVAL) {
			response_ctx->status = HTTP_400_BAD_REQUEST;
			response_ctx->body = (const uint8_t *)"bad command";
		} else if (ret != 0) {
			response_ctx->status = HTTP_500_INTERNAL_SERVER_ERROR;
			response_ctx->body = (const uint8_t *)"can send failed";
		} else {
			response_ctx->body = (const uint8_t *)"ok";
		}
		response_ctx->body_len = strlen((const char *)response_ctx->body);
		response_ctx->final_chunk = true;
	}
	return 0;
}

static struct http_resource_detail_dynamic command_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_POST),
		.content_type = "text/plain",
	},
	.cb = command_handler,
};

/* ---- POST /api/gvret ---- */
static int gvret_handler(struct http_client_ctx *client, enum http_transaction_status status,
			 const struct http_request_ctx *request_ctx,
			 struct http_response_ctx *response_ctx, void *user_data)
{
	static char body[16];
	static size_t cursor;

	if (status == HTTP_SERVER_TRANSACTION_ABORTED ||
	    status == HTTP_SERVER_TRANSACTION_COMPLETE) {
		cursor = 0;
		return 0;
	}

	/* the body can arrive in several chunks */
	if (cursor + request_ctx->data_len >= sizeof(body)) {
		cursor = 0;
		return -ENOMEM;
	}
	memcpy(body + cursor, request_ctx->data, request_ctx->data_len);
	cursor += request_ctx->data_len;

	if (status == HTTP_SERVER_REQUEST_DATA_FINAL) {
		body[cursor] = '\0';
		cursor = 0;

		if (strncmp(body, "on", 2) == 0) {
			gvret_server_set_streaming(true);
		} else if (strncmp(body, "off", 3) == 0) {
			gvret_server_set_streaming(false);
		} else if (strncmp(body, "toggle", 6) == 0) {
			gvret_server_set_streaming(!gvret_server_streaming_enabled());
		} else {
			response_ctx->status = HTTP_400_BAD_REQUEST;
		}
		LOG_INF("GVRET streaming -> %s", gvret_server_streaming_enabled() ? "on" : "off");

		response_ctx->body = (const uint8_t *)(gvret_server_streaming_enabled() ? "on" : "off");
		response_ctx->body_len = strlen((const char *)response_ctx->body);
		response_ctx->final_chunk = true;
	}
	return 0;
}

static struct http_resource_detail_dynamic gvret_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_POST),
		.content_type = "text/plain",
	},
	.cb = gvret_handler,
};

static uint16_t web_port = CONFIG_APP_HTTP_PORT;

HTTP_SERVICE_DEFINE(web_service, NULL, &web_port, CONFIG_HTTP_SERVER_MAX_CLIENTS, 10, NULL, NULL,
		    NULL);

HTTP_RESOURCE_DEFINE(index_res, web_service, "/", &index_detail);
HTTP_RESOURCE_DEFINE(status_res, web_service, "/api/status", &status_detail);
HTTP_RESOURCE_DEFINE(led_res, web_service, "/api/led", &led_detail);
HTTP_RESOURCE_DEFINE(can_state_res, web_service, "/api/can", &can_state_detail);
HTTP_RESOURCE_DEFINE(command_res, web_service, "/api/cmd", &command_detail);
HTTP_RESOURCE_DEFINE(gvret_res, web_service, "/api/gvret", &gvret_detail);
