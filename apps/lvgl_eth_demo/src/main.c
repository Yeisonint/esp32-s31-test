/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/init.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/icmp.h>
#include <zephyr/net/phy.h>
#include <zephyr/net/net_config.h>
#include <zephyr/net/ssh/common.h>
#include <zephyr/net/ssh/server.h>
#include <lvgl.h>
#include <hal/gpio_ll.h>

#define OLED_WIDTH        128
#define OLED_HEIGHT       32
#define SSH_KEY_SIZE_BITS 2048

#define ZEPHYR_USER_NODE DT_PATH(zephyr_user)

/* WeAct TFT pads (see overlay): SPI2 SCLK/MOSI and the CS/RES/DC GPIOs */
#define TFT_SCLK_GPIO 36
#define TFT_MOSI_GPIO 35
#define TFT_CS_GPIO   45
#define TFT_RES_GPIO  47
#define TFT_DC_GPIO   48

NET_CONFIG_SSH_KEY_BUF_DEFINE_STATIC(ssh_key_buf, SSH_KEY_SIZE_BITS);
NET_CONFIG_SSH_PRIV_KEY_DEFINE_STATIC(ssh_priv_key_cfg,
				      ssh_key_buf, sizeof(ssh_key_buf),
				      "id_rsa", 0,
				      SSH_HOST_KEY_TYPE_RSA, SSH_KEY_SIZE_BITS);
NET_CONFIG_SSH_PUB_KEY_DEFINE_STATIC(ssh_pub_key_cfg,
				     ssh_key_buf, sizeof(ssh_key_buf),
				     "authorized_key_0", 1);
NET_CONFIG_SSH_PASSWORD_AUTH_DEFINE_STATIC(ssh_password_auth,
					   "admin", "admin");

static const struct gpio_dt_spec tft_bl = GPIO_DT_SPEC_GET(ZEPHYR_USER_NODE, tft_bl_gpios);
static const struct gpio_dt_spec touch_cs = GPIO_DT_SPEC_GET(ZEPHYR_USER_NODE, touch_cs_gpios);

static const struct device *tft_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
static const struct device *oled_dev = DEVICE_DT_GET(DT_NODELABEL(ssd1306));
static const struct device *phy_dev = DEVICE_DT_GET(DT_NODELABEL(phy));

static struct display_capabilities oled_cap;
static uint8_t oled_lv_buf[OLED_WIDTH * OLED_HEIGHT * 2];
static uint8_t oled_fb[OLED_WIDTH * (OLED_HEIGHT / 8)];

/* LVGL labels updated when network / ping state changes */
static lv_obj_t *tft_uptime_lbl;
static lv_obj_t *tft_link_lbl;
static lv_obj_t *tft_ip_lbl;
static lv_obj_t *tft_gw_lbl;
static lv_obj_t *tft_ping_lbl;
static lv_obj_t *oled_ip_lbl;
static lv_obj_t *oled_ping_lbl;

static struct net_icmp_ctx icmp_ctx;

static volatile bool net_state_dirty = true;
static volatile bool net_refresh_needed = true;
static volatile bool has_ipv4;
static volatile bool link_up;
static volatile uint32_t ping_ok_count;
static volatile uint32_t ping_fail_count;
static volatile int64_t ping_last_rtt_ms = -1;
static volatile int64_t ping_sent_ms;
static volatile bool ping_in_flight;
static uint16_t ping_seq;

static struct net_mgmt_event_callback if_mgmt_cb;
static struct net_mgmt_event_callback ipv4_mgmt_cb;
static struct net_in_addr gw_in_addr;
static char ip_str[NET_IPV4_ADDR_LEN] = "pending";
static char gw_str[NET_IPV4_ADDR_LEN] = "pending";

/*
 * With the default (strongest) pad drive, the fast SCLK edges ring on the jumper
 * wires and the ILI9341 sees extra clock edges: its serial interface locks up for
 * 1-2 s after any long burst, so pixel data never lands and the panel shows its
 * uninitialised GRAM (white/grey stripes). The XPT2046 on the same bus tolerates
 * it. Weakening the SCLK pad fixes the lock-up; the other TFT lines are weakened
 * too to cut crosstalk into RES. The ESP32 pinctrl binding has no drive-strength
 * property, so set it after SPI2 applied its pinctrl state and the GPIO driver
 * configured the CS pin (CONFIG_SPI_INIT_PRIORITY), and before the MIPI DBI
 * driver configures RES/DC and runs the ILI9341 init (CONFIG_MIPI_DBI_INIT_PRIORITY).
 * The GPIO driver resets drive strength on every gpio_pin_configure(), so the
 * RES/DC pads are weakened again from main() once MIPI DBI has configured them.
 */
static void tft_pads_weaken(void)
{
	gpio_ll_set_drive_capability(NULL, TFT_SCLK_GPIO, GPIO_DRIVE_CAP_0);
	gpio_ll_set_drive_capability(NULL, TFT_MOSI_GPIO, GPIO_DRIVE_CAP_1);
	gpio_ll_set_drive_capability(NULL, TFT_CS_GPIO, GPIO_DRIVE_CAP_1);
	gpio_ll_set_drive_capability(NULL, TFT_RES_GPIO, GPIO_DRIVE_CAP_1);
	gpio_ll_set_drive_capability(NULL, TFT_DC_GPIO, GPIO_DRIVE_CAP_1);
}

static int tft_pads_weaken_init(void)
{
	BUILD_ASSERT(CONFIG_SPI_INIT_PRIORITY < 79 && CONFIG_MIPI_DBI_INIT_PRIORITY > 79,
		     "TFT pad drive fix must run between SPI and MIPI DBI init");

	tft_pads_weaken();
	return 0;
}

SYS_INIT(tft_pads_weaken_init, POST_KERNEL, 79);

static void oled_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
	ARG_UNUSED(area);

	const struct device *dev = (const struct device *)lv_display_get_user_data(disp);
	const uint16_t *rgb565 = (const uint16_t *)px_map;
	bool mono01 = (oled_cap.current_pixel_format == PIXEL_FORMAT_MONO01);
	struct display_buffer_descriptor desc = {
		.buf_size = sizeof(oled_fb),
		.width = OLED_WIDTH,
		.height = OLED_HEIGHT,
		.pitch = OLED_WIDTH,
	};

	memset(oled_fb, mono01 ? 0x00 : 0xFF, sizeof(oled_fb));

	for (int y = 0; y < OLED_HEIGHT; y++) {
		int page = y / 8;
		uint8_t bit = BIT(y & 7);

		for (int x = 0; x < OLED_WIDTH; x++) {
			uint16_t p = rgb565[y * OLED_WIDTH + x];
			uint8_t r = (uint8_t)(((p >> 11) & 0x1F) * 8);
			uint8_t g = (uint8_t)(((p >> 5) & 0x3F) * 4);
			uint8_t b = (uint8_t)((p & 0x1F) * 8);
			bool lit = ((int)r + (int)g + (int)b) > 128;

			if (lit) {
				if (mono01) {
					oled_fb[page * OLED_WIDTH + x] |= bit;
				} else {
					oled_fb[page * OLED_WIDTH + x] &= (uint8_t)~bit;
				}
			}
		}
	}

	display_write(dev, 0, 0, &desc, oled_fb);
	lv_display_flush_ready(disp);
}

static enum net_verdict icmp_reply_cb(struct net_icmp_ctx *ctx,
				      struct net_pkt *pkt,
				      struct net_icmp_ip_hdr *ip_hdr,
				      struct net_icmp_hdr *icmp_hdr,
				      void *user_data)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(pkt);
	ARG_UNUSED(ip_hdr);
	ARG_UNUSED(icmp_hdr);
	ARG_UNUSED(user_data);

	if (ping_in_flight) {
		ping_last_rtt_ms = k_uptime_get() - ping_sent_ms;
		ping_in_flight = false;
		ping_ok_count++;
		net_state_dirty = true;
		printk("[PING] reply seq=%u rtt=%ldms\n",
		       ping_seq, (long)ping_last_rtt_ms);
	}

	return NET_OK;
}

static void net_event_handler(struct net_mgmt_event_callback *cb,
			      uint64_t mgmt_event,
			      struct net_if *iface)
{
	ARG_UNUSED(cb);
	ARG_UNUSED(iface);

	if (mgmt_event == NET_EVENT_IF_UP) {
		link_up = true;
	} else if (mgmt_event == NET_EVENT_IF_DOWN) {
		link_up = false;
	}

	net_refresh_needed = true;
	net_state_dirty = true;
}

static void refresh_ipv4_state(struct net_if *iface)
{
	if (iface == NULL) {
		return;
	}

	struct net_if_config *cfg = net_if_get_config(iface);

	if (cfg == NULL || cfg->ip.ipv4 == NULL) {
		return;
	}

	char next_ip[NET_IPV4_ADDR_LEN] = "pending";
	char next_gw[NET_IPV4_ADDR_LEN] = "pending";
	struct net_in_addr next_gw_addr = {0};
	bool found_ipv4 = false;

	for (int i = 0; i < NET_IF_MAX_IPV4_ADDR; i++) {
		if (!cfg->ip.ipv4->unicast[i].ipv4.is_used) {
			continue;
		}
		if (net_addr_ntop(NET_AF_INET,
				  &cfg->ip.ipv4->unicast[i].ipv4.address.in_addr,
				  next_ip, sizeof(next_ip)) != NULL) {
			found_ipv4 = true;
		}
		next_gw_addr = cfg->ip.ipv4->gw;
		if (next_gw_addr.s_addr != 0) {
			if (net_addr_ntop(NET_AF_INET, &next_gw_addr,
					  next_gw, sizeof(next_gw)) == NULL) {
				strncpy(next_gw, "pending", sizeof(next_gw));
				next_gw[sizeof(next_gw) - 1] = '\0';
			}
		}
		break;
	}

	bool changed = (strcmp(ip_str, next_ip) != 0) ||
		       (strcmp(gw_str, next_gw) != 0) ||
		       (has_ipv4 != found_ipv4);

	if (changed) {
		strncpy(ip_str, next_ip, sizeof(ip_str));
		ip_str[sizeof(ip_str) - 1] = '\0';
		strncpy(gw_str, next_gw, sizeof(gw_str));
		gw_str[sizeof(gw_str) - 1] = '\0';
		gw_in_addr = next_gw_addr;
		has_ipv4 = found_ipv4;
		net_state_dirty = true;
		printk("[NET] IPv4=%s GW=%s\n", ip_str, gw_str);
	}
}

static void build_tft_ui(lv_display_t *tft_disp)
{
	lv_display_set_default(tft_disp);

	lv_obj_t *scr = lv_screen_active();

	lv_obj_set_style_bg_color(scr, lv_color_hex(0x0B1528), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

	lv_obj_t *title = lv_label_create(scr);

	lv_label_set_text(title, "Hello World!");
	lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
	lv_obj_set_style_text_color(title, lv_color_hex(0x00E5FF), 0);
	lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 22);

	lv_obj_t *sub = lv_label_create(scr);

	lv_label_set_text(sub, "ESP32-S31 + ILI9341");
	lv_obj_set_style_text_font(sub, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(sub, lv_color_hex(0xA8C0E0), 0);
	lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 62);

	/* Ticks every second so a frozen panel is obvious at a glance */
	tft_uptime_lbl = lv_label_create(scr);
	lv_label_set_text(tft_uptime_lbl, "Uptime: 0 s");
	lv_obj_set_style_text_font(tft_uptime_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_uptime_lbl, lv_color_hex(0x4ADE80), 0);
	lv_obj_align(tft_uptime_lbl, LV_ALIGN_TOP_MID, 0, 86);

	lv_obj_t *card = lv_obj_create(scr);

	lv_obj_set_size(card, 216, 180);
	lv_obj_align(card, LV_ALIGN_BOTTOM_MID, 0, -24);
	lv_obj_set_style_bg_color(card, lv_color_hex(0x132440), 0);
	lv_obj_set_style_border_color(card, lv_color_hex(0x2B4C7E), 0);
	lv_obj_set_style_border_width(card, 2, 0);
	lv_obj_set_style_radius(card, 10, 0);
	lv_obj_set_style_pad_all(card, 12, 0);

	lv_obj_t *hdr = lv_label_create(card);

	lv_label_set_text(hdr, "Ethernet (RGMII)");
	lv_obj_set_style_text_font(hdr, &lv_font_montserrat_20, 0);
	lv_obj_set_style_text_color(hdr, lv_color_hex(0xFFFFFF), 0);
	lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 0, 0);

	tft_link_lbl = lv_label_create(card);
	lv_label_set_text(tft_link_lbl, "Link: checking...");
	lv_obj_set_style_text_font(tft_link_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_link_lbl, lv_color_hex(0xFFD166), 0);
	lv_obj_align(tft_link_lbl, LV_ALIGN_TOP_LEFT, 0, 36);

	tft_ip_lbl = lv_label_create(card);
	lv_label_set_text(tft_ip_lbl, "IP: pending");
	lv_obj_set_style_text_font(tft_ip_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_ip_lbl, lv_color_hex(0xE0ECFF), 0);
	lv_obj_align(tft_ip_lbl, LV_ALIGN_TOP_LEFT, 0, 64);

	tft_gw_lbl = lv_label_create(card);
	lv_label_set_text(tft_gw_lbl, "GW: pending");
	lv_obj_set_style_text_font(tft_gw_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_gw_lbl, lv_color_hex(0xE0ECFF), 0);
	lv_obj_align(tft_gw_lbl, LV_ALIGN_TOP_LEFT, 0, 92);

	tft_ping_lbl = lv_label_create(card);
	lv_label_set_text(tft_ping_lbl, "Ping: waiting DHCP");
	lv_obj_set_style_text_font(tft_ping_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_ping_lbl, lv_color_hex(0xFFD166), 0);
	lv_obj_align(tft_ping_lbl, LV_ALIGN_TOP_LEFT, 0, 120);
}

static void build_oled_ui(lv_display_t *oled_disp)
{
	lv_display_set_default(oled_disp);

	lv_obj_t *scr = lv_screen_active();

	lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

	lv_obj_t *hello = lv_label_create(scr);

	lv_label_set_text(hello, "Hello World!");
	lv_obj_set_style_text_font(hello, &lv_font_unscii_8, 0);
	lv_obj_set_style_text_color(hello, lv_color_white(), 0);
	lv_obj_align(hello, LV_ALIGN_TOP_LEFT, 0, 0);

	oled_ip_lbl = lv_label_create(scr);
	lv_label_set_text(oled_ip_lbl, "IP: pending");
	lv_obj_set_style_text_font(oled_ip_lbl, &lv_font_unscii_8, 0);
	lv_obj_set_style_text_color(oled_ip_lbl, lv_color_white(), 0);
	lv_obj_align(oled_ip_lbl, LV_ALIGN_TOP_LEFT, 0, 11);

	oled_ping_lbl = lv_label_create(scr);
	lv_label_set_text(oled_ping_lbl, "ETH: waiting...");
	lv_obj_set_style_text_font(oled_ping_lbl, &lv_font_unscii_8, 0);
	lv_obj_set_style_text_color(oled_ping_lbl, lv_color_white(), 0);
	lv_obj_align(oled_ping_lbl, LV_ALIGN_TOP_LEFT, 0, 22);
}

static const char *phy_speed_str(enum phy_link_speed speed)
{
	if (PHY_LINK_IS_SPEED_1000M(speed)) {
		return "1000M";
	}
	if (PHY_LINK_IS_SPEED_100M(speed)) {
		return "100M";
	}
	return "10M";
}

static void update_ui_labels(const struct phy_link_state *link_state,
			     bool has_tft,
			     bool has_oled)
{
	char buf[64];

	if (has_tft) {
		if (link_state->is_up) {
			snprintf(buf, sizeof(buf), "Link: UP (%s)", phy_speed_str(link_state->speed));
			lv_obj_set_style_text_color(tft_link_lbl, lv_color_hex(0x4ADE80), 0);
		} else {
			snprintf(buf, sizeof(buf), "Link: DOWN");
			lv_obj_set_style_text_color(tft_link_lbl, lv_color_hex(0xF87171), 0);
		}
		lv_label_set_text(tft_link_lbl, buf);

		snprintf(buf, sizeof(buf), "IP: %s", ip_str);
		lv_label_set_text(tft_ip_lbl, buf);

		snprintf(buf, sizeof(buf), "GW: %s", gw_str);
		lv_label_set_text(tft_gw_lbl, buf);

		if (ping_ok_count > 0) {
			snprintf(buf, sizeof(buf), "Ping: OK (%ld ms)", (long)ping_last_rtt_ms);
			lv_obj_set_style_text_color(tft_ping_lbl, lv_color_hex(0x4ADE80), 0);
			lv_label_set_text(tft_ping_lbl, buf);
		} else if (has_ipv4) {
			snprintf(buf, sizeof(buf), "Ping: probing GW...");
			lv_obj_set_style_text_color(tft_ping_lbl, lv_color_hex(0xFFD166), 0);
			lv_label_set_text(tft_ping_lbl, buf);
		} else {
			lv_obj_set_style_text_color(tft_ping_lbl, lv_color_hex(0xFFD166), 0);
			lv_label_set_text(tft_ping_lbl, "Ping: waiting DHCP");
		}
	}

	if (has_oled) {
		lv_label_set_text(oled_ip_lbl, has_ipv4 ? ip_str : "IP: pending");

		if (ping_ok_count > 0) {
			snprintf(buf, sizeof(buf), "GW:OK %ldms", (long)ping_last_rtt_ms);
			lv_label_set_text(oled_ping_lbl, buf);
		} else if (has_ipv4) {
			lv_label_set_text(oled_ping_lbl, "ETH: pinging GW");
		} else {
			lv_label_set_text(oled_ping_lbl,
					  link_state->is_up ? "ETH: DHCP..." : "ETH: link down");
		}
	}
}

int main(void)
{
	/* Keep touch CS inactive and turn on TFT backlight */
	gpio_pin_configure_dt(&touch_cs, GPIO_OUTPUT_INACTIVE);
	gpio_pin_configure_dt(&tft_bl, GPIO_OUTPUT_ACTIVE);

	/* MIPI DBI configured RES/DC after the SYS_INIT hook: weaken them again */
	tft_pads_weaken();

	/* Give USB-CDC host time to attach on reboot */
	k_sleep(K_MSEC(2000));

	bool tft_ok = device_is_ready(tft_dev);
	bool oled_ok = device_is_ready(oled_dev);

	if (!tft_ok) {
		printk("[ERR] ILI9341 display device not ready\n");
	} else {
		display_blanking_off(tft_dev);
	}

	if (!oled_ok) {
		printk("[ERR] SSD1306 OLED device not ready\n");
	} else {
		display_get_capabilities(oled_dev, &oled_cap);
		display_blanking_off(oled_dev);
	}

	lv_display_t *tft_disp = tft_ok ? lv_display_get_default() : NULL;
	lv_display_t *oled_disp = NULL;

	if (tft_disp != NULL) {
		build_tft_ui(tft_disp);
	}

	if (oled_ok) {
		oled_disp = lv_display_create(OLED_WIDTH, OLED_HEIGHT);
		if (oled_disp != NULL) {
			lv_display_set_user_data(oled_disp, (void *)oled_dev);
			lv_display_set_color_format(oled_disp, LV_COLOR_FORMAT_RGB565);
			lv_display_set_buffers(oled_disp, oled_lv_buf, NULL, sizeof(oled_lv_buf),
					       LV_DISPLAY_RENDER_MODE_FULL);
			lv_display_set_flush_cb(oled_disp, oled_flush_cb);
			build_oled_ui(oled_disp);
		}
	}

	if (tft_disp != NULL) {
		lv_display_set_default(tft_disp);
	}

	/* Register separate callbacks because IF and IPv4 events use different net_mgmt layers */
	net_mgmt_init_event_callback(&if_mgmt_cb, net_event_handler,
				     NET_EVENT_IF_UP | NET_EVENT_IF_DOWN);
	net_mgmt_add_event_callback(&if_mgmt_cb);

	net_mgmt_init_event_callback(&ipv4_mgmt_cb, net_event_handler,
				     NET_EVENT_IPV4_DHCP_BOUND | NET_EVENT_IPV4_ADDR_ADD);
	net_mgmt_add_event_callback(&ipv4_mgmt_cb);

	int icmp_ret = net_icmp_init_ctx(&icmp_ctx, NET_AF_INET, NET_ICMPV4_ECHO_REPLY, 0,
					 icmp_reply_cb);
	if (icmp_ret < 0) {
		printk("[ERR] net_icmp_init_ctx failed: %d\n", icmp_ret);
	}

	const struct device *eth_dev = DEVICE_DT_GET(DT_NODELABEL(eth));
	struct net_if *iface = net_if_lookup_by_dev(eth_dev);

	if (iface != NULL) {
		link_up = net_if_is_carrier_ok(iface);
		net_dhcpv4_start(iface);
		refresh_ipv4_state(iface);
	} else {
		printk("[ERR] No Ethernet interface found\n");
	}

	int ssh_ret = net_config_init_sshd(NULL, &ssh_priv_key_cfg,
					   &ssh_pub_key_cfg, &ssh_password_auth, 0);
	if (ssh_ret != 0) {
		printk("[ERR] SSH server init failed: %d\n", ssh_ret);
	} else {
		printk("[SSH] Server listening on port %d (user=admin)\n", CONFIG_SSH_PORT);
	}

	bool prev_link_up = false;
	enum phy_link_speed prev_link_speed = 0;
	int64_t next_ping_ms = k_uptime_get() + 1000;
	int64_t next_log_ms = k_uptime_get() + 2000;
	int64_t next_refresh_ms = k_uptime_get() + 500;
	int64_t next_uptime_ms = k_uptime_get();
	bool status_reported = false;

	while (1) {
		int64_t now = k_uptime_get();
		struct phy_link_state link_state = {0};

		if (device_is_ready(phy_dev)) {
			phy_get_link_state(phy_dev, &link_state);
		}

		if (link_state.is_up != prev_link_up || link_state.speed != prev_link_speed) {
			prev_link_up = link_state.is_up;
			prev_link_speed = link_state.speed;
			net_state_dirty = true;
		}

		if (net_refresh_needed || (!has_ipv4 && now >= next_refresh_ms)) {
			net_refresh_needed = false;
			next_refresh_ms = now + 500;
			refresh_ipv4_state(iface);
		}

		/* Expire timed-out ping */
		if (ping_in_flight && (now - ping_sent_ms) > 2000) {
			ping_in_flight = false;
			ping_fail_count++;
			net_state_dirty = true;
			printk("[PING] timeout seq=%u\n", ping_seq);
		}

		/* Periodically ping the router gateway once DHCPv4 has bound an address */
		if (has_ipv4 && gw_in_addr.s_addr != 0 && !ping_in_flight && now >= next_ping_ms) {
			struct net_sockaddr_in dst = {
				.sin_family = NET_AF_INET,
				.sin_addr = gw_in_addr,
			};
			struct net_icmp_ping_params params = {
				.identifier = 0x3153,
				.sequence = ++ping_seq,
				.data_size = 16,
			};

			ping_sent_ms = now;
			ping_in_flight = true;
			int ret = net_icmp_send_echo_request(&icmp_ctx, iface,
							     (struct net_sockaddr *)&dst,
							     &params, NULL);
			if (ret < 0) {
				ping_in_flight = false;
				ping_fail_count++;
				net_state_dirty = true;
				printk("[PING] send failed seq=%u err=%d\n", ping_seq, ret);
			}
			next_ping_ms = now + 5000;
		}

		if (net_state_dirty) {
			net_state_dirty = false;
			update_ui_labels(&link_state, tft_disp != NULL, oled_disp != NULL);
		}

		if (tft_disp != NULL && now >= next_uptime_ms) {
			lv_label_set_text_fmt(tft_uptime_lbl, "Uptime: %lu s",
					      (unsigned long)(now / 1000));
			next_uptime_ms = now + 1000;
		}

		lv_timer_handler();

		if (now >= next_log_ms) {
			printk("[STATUS] TFT=%s OLED=%s ETH_LINK=%s(%s) IP=%s GW=%s PING_OK=%u PING_FAIL=%u RTT=%ldms\n",
			       tft_ok ? "OK" : "ERR",
			       oled_ok ? "OK" : "ERR",
			       link_state.is_up ? "UP" : "DOWN",
			       link_state.is_up ? phy_speed_str(link_state.speed) : "-",
			       ip_str, gw_str, ping_ok_count, ping_fail_count,
			       (long)ping_last_rtt_ms);
			if (has_ipv4 && ping_ok_count > 0) {
				status_reported = true;
			}
			next_log_ms = now + (status_reported ? 30000 : 4000);
		}

		k_sleep(K_MSEC(20));
	}

	return 0;
}
