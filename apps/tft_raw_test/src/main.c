/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 *
 * Raw WeAct 2.8" TFT test. Ports WeAct's Examples/LCD_Test_STM32F411/Display/lcd.c
 * (reset, controller detection, ILI9341/ST7789 init, solid fills) to plain Zephyr
 * SPI + GPIO calls, bypassing the MIPI DBI, display and LVGL stacks so the panel
 * and wiring can be validated on their own.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <hal/gpio_ll.h>

#define LCD_W 240
#define LCD_H 320

/* Write clock matches lvgl_eth_demo; reads stay slow (ILI9341 read cycle >= 150 ns). */
#define SPI_WRITE_HZ MHZ(8)
#define SPI_READ_HZ  KHZ(1000)

#define STEP_DELAY_MS 3000

/* Guard time around manual CS edges (experiment: SPI "done" vs last bit on the wire). */
#define CS_GUARD_US 5

#define ZEPHYR_USER_NODE DT_PATH(zephyr_user)

static const struct device *spi_dev = DEVICE_DT_GET(DT_NODELABEL(spi2));
static const struct gpio_dt_spec lcd_cs = GPIO_DT_SPEC_GET(ZEPHYR_USER_NODE, lcd_cs_gpios);
static const struct gpio_dt_spec lcd_dc = GPIO_DT_SPEC_GET(ZEPHYR_USER_NODE, lcd_dc_gpios);
static const struct gpio_dt_spec lcd_rst = GPIO_DT_SPEC_GET(ZEPHYR_USER_NODE, lcd_rst_gpios);
static const struct gpio_dt_spec lcd_bl = GPIO_DT_SPEC_GET(ZEPHYR_USER_NODE, lcd_bl_gpios);
static const struct gpio_dt_spec touch_cs = GPIO_DT_SPEC_GET(ZEPHYR_USER_NODE, touch_cs_gpios);
static const struct gpio_dt_spec touch_irq = GPIO_DT_SPEC_GET(ZEPHYR_USER_NODE, touch_irq_gpios);

/* Swappable role -> pad mapping, used by the wiring permutation scan. */
static const struct gpio_dt_spec *cs_pin = &lcd_cs;
static const struct gpio_dt_spec *dc_pin = &lcd_dc;
static const struct gpio_dt_spec *rst_pin = &lcd_rst;

static struct spi_config spi_cfg_write = {
	.frequency = SPI_WRITE_HZ,
	.operation = SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB,
};

static struct spi_config spi_cfg_read = {
	.frequency = SPI_READ_HZ,
	.operation = SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB,
};

static uint8_t line_buf[LCD_W * 2];

static void cs_low(void)
{
	gpio_pin_set_dt(cs_pin, 0);
	k_busy_wait(CS_GUARD_US);
}

static void cs_high(void)
{
	k_busy_wait(CS_GUARD_US);
	gpio_pin_set_dt(cs_pin, 1);
}

static int spi_tx(const uint8_t *buf, size_t len)
{
	const struct spi_buf tx = {.buf = (void *)buf, .len = len};
	const struct spi_buf_set tx_set = {.buffers = &tx, .count = 1};
	int ret = spi_write(spi_dev, &spi_cfg_write, &tx_set);

	if (ret < 0) {
		printk("[ERR] spi_write(%u) = %d\n", (unsigned int)len, ret);
	}
	return ret;
}

/* Mirrors LCD_WR_REG(): one CS frame per command byte. */
static void lcd_wr_reg(uint8_t reg)
{
	gpio_pin_set_dt(dc_pin, 0);
	cs_low();
	spi_tx(&reg, 1);
	cs_high();
}

/* Mirrors LCD_WR_DATA(): one CS frame per parameter byte. */
static void lcd_wr_data(uint8_t data)
{
	gpio_pin_set_dt(dc_pin, 1);
	cs_low();
	spi_tx(&data, 1);
	cs_high();
}

static void lcd_cmd(uint8_t reg, const uint8_t *params, size_t n)
{
	lcd_wr_reg(reg);
	for (size_t i = 0; i < n; i++) {
		lcd_wr_data(params[i]);
	}
}

#define LCD_CMD(reg, ...)                                                                          \
	do {                                                                                       \
		static const uint8_t p_[] = {__VA_ARGS__};                                         \
		lcd_cmd(reg, p_, sizeof(p_));                                                      \
	} while (0)

/*
 * Read 'n' bytes after command 'reg' inside a single CS frame, like
 * LCD_Get_Id(). The command byte is sent with DC low, then DC goes high
 * and the controller clocks the reply out on SDO.
 */
static int lcd_read(uint8_t reg, uint8_t *out, size_t n)
{
	uint8_t zeros[8] = {0};
	const struct spi_buf cmd_buf = {.buf = &reg, .len = 1};
	const struct spi_buf_set cmd_set = {.buffers = &cmd_buf, .count = 1};
	const struct spi_buf tx = {.buf = zeros, .len = n};
	const struct spi_buf rx = {.buf = out, .len = n};
	const struct spi_buf_set tx_set = {.buffers = &tx, .count = 1};
	const struct spi_buf_set rx_set = {.buffers = &rx, .count = 1};
	int ret;

	if (n > sizeof(zeros)) {
		return -EINVAL;
	}

	memset(out, 0, n);
	gpio_pin_set_dt(dc_pin, 0);
	cs_low();
	ret = spi_write(spi_dev, &spi_cfg_read, &cmd_set);
	if (ret == 0) {
		gpio_pin_set_dt(dc_pin, 1);
		ret = spi_transceive(spi_dev, &spi_cfg_read, &tx_set, &rx_set);
	}
	cs_high();

	return ret;
}

static void dump_read(const char *name, uint8_t reg, size_t n)
{
	uint8_t buf[8];

	for (int attempt = 0; attempt < 3; attempt++) {
		int ret = lcd_read(reg, buf, n);

		printk("[ID] %-28s 0x%02X ->", name, reg);
		if (ret < 0) {
			printk(" err %d\n", ret);
			continue;
		}
		for (size_t i = 0; i < n; i++) {
			printk(" %02X", buf[i]);
		}
		printk("\n");
	}
}

/*
 * XPT2046 shares SCK/MOSI/MISO with the LCD (SB1-SB3), so a sane ADC reading
 * proves the bus wiring independently of the LCD controller.
 * Control byte: S | A2..A0 | MODE(0=12 bit) | SER/DFR(1=single-ended) | PD1..PD0.
 */
static int touch_read(uint8_t ctrl, uint16_t *val, uint8_t raw[3])
{
	uint8_t tx_bytes[3] = {ctrl, 0, 0};
	const struct spi_buf tx = {.buf = tx_bytes, .len = 3};
	const struct spi_buf rx = {.buf = raw, .len = 3};
	const struct spi_buf_set tx_set = {.buffers = &tx, .count = 1};
	const struct spi_buf_set rx_set = {.buffers = &rx, .count = 1};
	int ret;

	memset(raw, 0, 3);
	gpio_pin_set_dt(&touch_cs, 0);
	k_busy_wait(CS_GUARD_US);
	ret = spi_transceive(spi_dev, &spi_cfg_read, &tx_set, &rx_set);
	k_busy_wait(CS_GUARD_US);
	gpio_pin_set_dt(&touch_cs, 1);

	*val = (uint16_t)(((raw[1] << 8) | raw[2]) >> 3);
	return ret;
}

static void dump_touch(void)
{
	static const struct {
		const char *name;
		uint8_t ctrl;
	} ch[] = {
		{"TEMP0", 0x84}, {"VBAT", 0xA4}, {"AUX (LDR)", 0xE4}, {"Z1", 0xB0}, {"X", 0xD0},
	};

	for (size_t i = 0; i < ARRAY_SIZE(ch); i++) {
		uint16_t v;
		uint8_t raw[3];
		int ret = touch_read(ch[i].ctrl, &v, raw);

		printk("[XPT] %-9s ctrl 0x%02X -> raw %02X %02X %02X = %4u (ret %d)\n", ch[i].name,
		       ch[i].ctrl, raw[0], raw[1], raw[2], v, ret);
	}
}

/* Drive each control pad low/high with its input buffer enabled and read the pad back. */
static void pad_selftest(void)
{
	static const struct {
		const char *name;
		const struct gpio_dt_spec *spec;
	} pads[] = {
		{"LCD CS  GPIO45", &lcd_cs}, {"T_CS    GPIO46", &touch_cs},
		{"LCD RES GPIO47", &lcd_rst}, {"LCD DC  GPIO48", &lcd_dc},
		{"LCD BL  GPIO49", &lcd_bl},
	};

	for (size_t i = 0; i < ARRAY_SIZE(pads); i++) {
		const struct gpio_dt_spec *g = pads[i].spec;
		int r0, r1;

		gpio_pin_configure_dt(g, GPIO_INPUT | GPIO_OUTPUT_LOW);
		k_busy_wait(50);
		r0 = gpio_pin_get_raw(g->port, g->pin);
		gpio_pin_set_raw(g->port, g->pin, 1);
		k_busy_wait(50);
		r1 = gpio_pin_get_raw(g->port, g->pin);
		printk("[PAD] %s drive 0 -> %d, drive 1 -> %d %s\n", pads[i].name, r0, r1,
		       (r0 == 0 && r1 == 1) ? "OK" : "<-- MISMATCH");
		gpio_pin_configure_dt(g, GPIO_OUTPUT_HIGH);
	}
}

/* Sleep for 'ms' while polling PENIRQ; print X/Y/Z1 while the panel is pressed. */
static void wait_polling_touch(int ms)
{
	for (int t = 0; t < ms; t += 50) {
		if (gpio_pin_get_dt(&touch_irq) == 1) {
			uint16_t x, y, z1;
			uint8_t raw[3];

			touch_read(0xD0, &x, raw);
			touch_read(0x90, &y, raw);
			touch_read(0xB0, &z1, raw);
			printk("[TOUCH] PENIRQ=low X=%4u Y=%4u Z1=%4u\n", x, y, z1);
		}
		k_msleep(50);
	}
}

static void lcd_reset(void)
{
	gpio_pin_set_dt(rst_pin, 0);
	k_msleep(100);
	gpio_pin_set_dt(rst_pin, 1);
	k_msleep(50);
}

/* Copied verbatim from WeAct's _ili9341_init(). */
static void ili9341_init(void)
{
	LCD_CMD(0xCF, 0x00, 0xD9, 0x30);
	LCD_CMD(0xED, 0x64, 0x03, 0x12, 0x81);
	LCD_CMD(0xE8, 0x85, 0x10, 0x78);
	LCD_CMD(0xCB, 0x39, 0x2C, 0x00, 0x34, 0x02);
	LCD_CMD(0xF7, 0x20);
	LCD_CMD(0xEA, 0x00, 0x00);
	LCD_CMD(0xC0, 0x21);       /* Power control: VRH[5:0] */
	LCD_CMD(0xC1, 0x12);       /* Power control: SAP[2:0], BT[3:0] */
	LCD_CMD(0xC5, 0x32, 0x3C); /* VCM control */
	LCD_CMD(0xC7, 0xC1);       /* VCM control 2 */
	LCD_CMD(0x36, 0xA8);       /* Memory access control */
	LCD_CMD(0x3A, 0x55);       /* 16 bpp */
	LCD_CMD(0xB1, 0x00, 0x18);
	LCD_CMD(0xB6, 0x0A, 0xA2); /* Display function control */
	LCD_CMD(0xF2, 0x00);       /* 3Gamma disable */
	LCD_CMD(0x26, 0x01);       /* Gamma curve */
	LCD_CMD(0xE0, 0x0F, 0x20, 0x1E, 0x09, 0x12, 0x0B, 0x50, 0xBA, 0x44, 0x09, 0x14, 0x05,
		0x23, 0x21, 0x00);
	LCD_CMD(0xE1, 0x00, 0x19, 0x19, 0x00, 0x12, 0x07, 0x2D, 0x28, 0x3F, 0x02, 0x0A, 0x08,
		0x25, 0x2D, 0x0F);
	lcd_wr_reg(0x29); /* Display on */
}

/* Copied verbatim from WeAct's _st7789_init(). */
static void st7789_init(void)
{
	LCD_CMD(0xB2, 0x0C, 0x0C, 0x00, 0x33, 0x33);
	LCD_CMD(0xB7, 0x35);
	LCD_CMD(0xBB, 0x35);
	LCD_CMD(0xC0, 0x0C);
	LCD_CMD(0xC2, 0x01);
	LCD_CMD(0xC3, 0x13);
	LCD_CMD(0xC4, 0x20);
	LCD_CMD(0xC6, 0x0F);
	LCD_CMD(0xCA, 0x0F);
	LCD_CMD(0xC8, 0x08);
	LCD_CMD(0x55, 0x90);
	LCD_CMD(0xD0, 0xA4, 0xA1);
	LCD_CMD(0x36, 0x00);
	LCD_CMD(0x3A, 0x05);
	LCD_CMD(0xE0, 0xD0, 0x00, 0x06, 0x09, 0x0B, 0x2A, 0x3C, 0x55, 0x4B, 0x08, 0x16, 0x14,
		0x19, 0x20);
	LCD_CMD(0xE1, 0xD0, 0x00, 0x06, 0x09, 0x0B, 0x29, 0x36, 0x54, 0x4B, 0x0D, 0x16, 0x14,
		0x21, 0x20);
	lcd_wr_reg(0x29);
}

static void lcd_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
	lcd_wr_reg(0x2A);
	lcd_wr_data(x0 >> 8);
	lcd_wr_data(x0 & 0xFF);
	lcd_wr_data(x1 >> 8);
	lcd_wr_data(x1 & 0xFF);

	lcd_wr_reg(0x2B);
	lcd_wr_data(y0 >> 8);
	lcd_wr_data(y0 & 0xFF);
	lcd_wr_data(y1 >> 8);
	lcd_wr_data(y1 & 0xFF);

	lcd_wr_reg(0x2C);
}

/* Fill the screen row by row; 'color_at' returns the RGB565 colour of column x. */
static void lcd_fill(uint16_t (*color_at)(int x, uint16_t arg), uint16_t arg)
{
	for (int x = 0; x < LCD_W; x++) {
		uint16_t c = color_at(x, arg);

		line_buf[2 * x] = c >> 8;
		line_buf[2 * x + 1] = c & 0xFF;
	}

	lcd_set_window(0, 0, LCD_W - 1, LCD_H - 1);
	gpio_pin_set_dt(dc_pin, 1);
	cs_low();
	for (int y = 0; y < LCD_H; y++) {
		if (spi_tx(line_buf, sizeof(line_buf)) < 0) {
			break;
		}
	}
	cs_high();
}

static uint16_t solid(int x, uint16_t color)
{
	ARG_UNUSED(x);
	return color;
}

static uint16_t bars(int x, uint16_t unused)
{
	static const uint16_t colors[] = {
		0xFFFF, /* white */
		0xFFE0, /* yellow */
		0x07FF, /* cyan */
		0x07E0, /* green */
		0xF81F, /* magenta */
		0xF800, /* red */
		0x001F, /* blue */
		0x0000, /* black */
	};

	ARG_UNUSED(unused);
	return colors[(x * ARRAY_SIZE(colors)) / LCD_W];
}

/*
 * Try every assignment of GPIO45/47/48 to the CS/RES/DC roles and report which
 * one makes the ILI9341 answer RDID4 (0xD3 -> xx 00 93 41).
 */
static void wiring_scan(void)
{
	static const struct {
		const char *name;
		const struct gpio_dt_spec *g;
	} pads[] = {{"GPIO45", &lcd_cs}, {"GPIO47", &lcd_rst}, {"GPIO48", &lcd_dc}};
	static const uint8_t perm[6][3] = {
		{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0},
	};

	for (size_t i = 0; i < ARRAY_SIZE(perm); i++) {
		uint8_t d3[4], cm[2];

		cs_pin = pads[perm[i][0]].g;
		rst_pin = pads[perm[i][1]].g;
		dc_pin = pads[perm[i][2]].g;
		for (size_t j = 0; j < ARRAY_SIZE(pads); j++) {
			gpio_pin_configure_dt(pads[j].g, GPIO_OUTPUT_HIGH);
		}

		lcd_reset();
		lcd_wr_reg(0x11);
		k_msleep(120);
		lcd_cmd(0x3A, (const uint8_t[]){0x55}, 1);
		lcd_read(0xD3, d3, sizeof(d3));
		lcd_read(0x0C, cm, sizeof(cm));

		bool hit = (d3[2] == 0x93 && d3[3] == 0x41) || (d3[1] == 0x93 && d3[2] == 0x41);

		printk("[SCAN] CS=%s RES=%s DC=%s -> D3: %02X %02X %02X %02X, 0C: %02X %02X %s\n",
		       pads[perm[i][0]].name, pads[perm[i][1]].name, pads[perm[i][2]].name, d3[0],
		       d3[1], d3[2], d3[3], cm[0], cm[1], hit ? "<-- ILI9341 ANSWERS" : "");
	}

	cs_pin = &lcd_cs;
	rst_pin = &lcd_rst;
	dc_pin = &lcd_dc;
}

static void stage(const char *what)
{
	uint8_t pm[2], md[2], cm[2];

	lcd_read(0x0A, pm, sizeof(pm));
	lcd_read(0x0B, md, sizeof(md));
	lcd_read(0x0C, cm, sizeof(cm));
	printk("[STAGE] %-34s 0A=%02X 0B=%02X 0C=%02X\n", what, pm[0], md[0], cm[0]);
}

static void reinit(void)
{
	lcd_reset();
	lcd_wr_reg(0x11);
	k_msleep(120);
	ili9341_init();
	LCD_CMD(0x36, 0x08);
}

/* Fill one row per CS frame: window + RAMWR + 480 bytes, CS released after each row. */
static void lcd_fill_rows_cs(uint16_t color)
{
	for (int x = 0; x < LCD_W; x++) {
		line_buf[2 * x] = color >> 8;
		line_buf[2 * x + 1] = color & 0xFF;
	}
	for (int y = 0; y < LCD_H; y++) {
		lcd_set_window(0, y, LCD_W - 1, y);
		gpio_pin_set_dt(dc_pin, 1);
		cs_low();
		spi_tx(line_buf, sizeof(line_buf));
		cs_high();
	}
}

static uint8_t rd0a(void)
{
	uint8_t b[2];

	lcd_read(0x0A, b, sizeof(b));
	return b[0];
}

/* Fill in 16-row bands (RAMWR then RAMWR-continue 0x3C), reading RDDPM between bands. */
static void progressive_fill(uint32_t hz, uint16_t color)
{
	spi_cfg_write.frequency = hz;
	for (int x = 0; x < LCD_W; x++) {
		line_buf[2 * x] = color >> 8;
		line_buf[2 * x + 1] = color & 0xFF;
	}
	printk("[PROG] %u kHz: start 0A=%02X\n", hz / 1000U, rd0a());
	lcd_set_window(0, 0, LCD_W - 1, LCD_H - 1);
	for (int y = 0; y < LCD_H; y++) {
		if (y > 0 && (y % 16) == 0) {
			uint8_t pm = rd0a();
			uint16_t aux;
			uint8_t raw[3];

			touch_read(0xE4, &aux, raw);
			printk("[PROG] %u kHz: rows %3d 0A=%02X touchAUX=%u\n", hz / 1000U, y, pm, aux);
			lcd_wr_reg(0x3C); /* memory write continue */
		}
		gpio_pin_set_dt(dc_pin, 1);
		cs_low();
		spi_tx(line_buf, sizeof(line_buf));
		cs_high();
	}
	printk("[PROG] %u kHz: done 0A=%02X\n", hz / 1000U, rd0a());
	spi_cfg_write.frequency = SPI_WRITE_HZ;
}

/*
 * Electrical test: from a freshly initialised panel, clock 'rows' x 480 bytes of
 * 'pattern'. selected=false keeps LCD CS high, so the controller must ignore the
 * traffic; if it still dies, the failure is electrical (supply/ground), not protocol.
 */
static void traffic_test(const char *name, bool selected, uint8_t pattern, int rows)
{
	uint16_t aux_min = 0xFFFF;

	reinit();
	k_msleep(3000);
	uint8_t before = rd0a();

	memset(line_buf, pattern, sizeof(line_buf));
	if (selected) {
		lcd_set_window(0, 0, LCD_W - 1, LCD_H - 1);
		gpio_pin_set_dt(dc_pin, 1);
		cs_low();
	}
	for (int y = 0; y < rows; y++) {
		spi_tx(line_buf, sizeof(line_buf));
	}
	if (selected) {
		cs_high();
	}
	for (int i = 0; i < 4; i++) {
		uint16_t aux;
		uint8_t raw[3];

		touch_read(0xE4, &aux, raw);
		aux_min = MIN(aux_min, aux);
	}
	printk("[ELEC] %-30s rows=%3d 0A before=%02X after=%02X touchAUX(min)=%u\n", name, rows,
	       before, rd0a(), aux_min);
}

/* Module VCC via XPT2046 VBAT (VCC/4) against the internal 2.5 V reference (PD=11). */
static int vcc_mv(void)
{
	uint16_t v;
	uint8_t raw[3];

	touch_read(0xA7, &v, raw); /* power up reference */
	k_busy_wait(100);
	touch_read(0xA7, &v, raw);
	touch_read(0xA4, &v, raw); /* reading with PD=00 powers down again afterwards */
	return (int)v * 2500 * 4 / 4096;
}

static void vcc_watch(void)
{
	int idle = vcc_mv();
	int min_mv = 99999, max_mv = 0;

	memset(line_buf, 0xAA, sizeof(line_buf));
	for (int i = 0; i < 40; i++) {
		for (int r = 0; r < 4; r++) {
			spi_tx(line_buf, sizeof(line_buf)); /* LCD CS high: traffic only */
		}
		int mv = vcc_mv();

		min_mv = MIN(min_mv, mv);
		max_mv = MAX(max_mv, mv);
	}
	k_msleep(500);
	printk("[VCC] idle=%d mV, during SPI traffic min=%d max=%d mV, 500 ms later=%d mV\n", idle,
	       min_mv, max_mv, vcc_mv());
}

/* After traffic with LCD deselected, poll RDDPM without re-init: 08 = chip reset, 9C = state kept. */
static void state_after_traffic(const char *tag)
{
	static const int at_ms[] = {0, 300, 1000, 2000, 4000};
	int elapsed = 0;

	reinit();
	k_msleep(3000);
	printk("[STATE] %s before traffic 0A=%02X\n", tag, rd0a());
	memset(line_buf, 0xAA, sizeof(line_buf));
	for (int y = 0; y < 64; y++) {
		spi_tx(line_buf, sizeof(line_buf));
	}
	for (size_t i = 0; i < ARRAY_SIZE(at_ms); i++) {
		k_msleep(at_ms[i] - elapsed);
		elapsed = at_ms[i];
		printk("[STATE] %s t=%4d ms after traffic 0A=%02X\n", tag, at_ms[i], rd0a());
	}
}

static void set_drive_pins(const uint32_t *pins, size_t n, gpio_drive_cap_t cap)
{
	for (size_t i = 0; i < n; i++) {
		gpio_ll_set_drive_capability(NULL, pins[i], cap);
	}
}

static void set_drive(gpio_drive_cap_t cap)
{
	static const uint32_t pins[] = {35, 36, 45, 47, 48};

	set_drive_pins(pins, ARRAY_SIZE(pins), cap);
}

static void drive_matrix(void)
{
	static const uint32_t sck[] = {36};
	static const uint32_t mosi[] = {35};
	static const uint32_t ctrl[] = {45, 47, 48};

	set_drive(GPIO_DRIVE_CAP_3);
	set_drive_pins(sck, 1, GPIO_DRIVE_CAP_0);
	traffic_test("only SCK drive=0", true, 0xAA, 320);

	set_drive(GPIO_DRIVE_CAP_3);
	set_drive_pins(mosi, 1, GPIO_DRIVE_CAP_0);
	traffic_test("only MOSI drive=0", true, 0xAA, 320);

	set_drive(GPIO_DRIVE_CAP_3);
	set_drive_pins(ctrl, ARRAY_SIZE(ctrl), GPIO_DRIVE_CAP_0);
	traffic_test("only CS/RES/DC drive=0", true, 0xAA, 320);

	set_drive(GPIO_DRIVE_CAP_1);
	traffic_test("all drive=1", true, 0xAA, 320);

	set_drive(GPIO_DRIVE_CAP_2);
	traffic_test("all drive=2", true, 0xAA, 320);

	set_drive(GPIO_DRIVE_CAP_0);
	traffic_test("all drive=0", true, 0xAA, 320);
}

static void recovery_watch(void)
{
	for (int t = 0; t <= 20; t += 2) {
		reinit();
		printk("[RECOV] t=%2ds after reset+init 0A=%02X\n", t, rd0a());
		k_msleep(2000);
	}
}

static void fill_variants(void)
{
	static const uint32_t freqs[] = {MHZ(1), MHZ(2), MHZ(4), MHZ(8)};

	for (size_t i = 0; i < ARRAY_SIZE(freqs); i++) {
		char what[48];

		spi_cfg_write.frequency = freqs[i];
		reinit();
		lcd_fill(solid, 0x07E0);
		snprintk(what, sizeof(what), "burst fill @ %u kHz", freqs[i] / 1000U);
		stage(what);
	}

	spi_cfg_write.frequency = MHZ(8);
	reinit();
	lcd_fill_rows_cs(0x001F);
	stage("per-row CS fill @ 8000 kHz");

	spi_cfg_write.frequency = SPI_WRITE_HZ;
}

/* Replay the bring-up step by step and read status after each step. */
static void stage_probe(void)
{
	lcd_reset();
	stage("after HW reset");
	lcd_wr_reg(0x11);
	k_msleep(120);
	stage("after SLPOUT");
	LCD_CMD(0x3A, 0x55);
	stage("after COLMOD=55");
	lcd_wr_reg(0x29);
	stage("after DISPON");
	ili9341_init();
	stage("after full WeAct ILI9341 init");
	LCD_CMD(0x36, 0x08);
	stage("after MADCTL=08");
	lcd_set_window(0, 0, 9, 9);
	gpio_pin_set_dt(dc_pin, 1);
	cs_low();
	spi_tx(line_buf, 20);
	cs_high();
	stage("after 10-pixel RAMWR");
	lcd_fill(solid, 0xF800);
	stage("after full-screen RED fill");
}

int main(void)
{
	static const struct {
		const char *name;
		uint16_t rgb565;
	} fills[] = {
		{"RED", 0xF800}, {"GREEN", 0x07E0}, {"BLUE", 0x001F},
		{"WHITE", 0xFFFF}, {"BLACK", 0x0000},
	};

	if (!device_is_ready(spi_dev)) {
		printk("[ERR] spi2 not ready\n");
		return 0;
	}

	gpio_pin_configure_dt(&touch_cs, GPIO_OUTPUT_HIGH);
	gpio_pin_configure_dt(&touch_irq, GPIO_INPUT);
	gpio_pin_configure_dt(&lcd_cs, GPIO_OUTPUT_HIGH);
	gpio_pin_configure_dt(&lcd_dc, GPIO_OUTPUT_HIGH);
	gpio_pin_configure_dt(&lcd_rst, GPIO_OUTPUT_HIGH);
	gpio_pin_configure_dt(&lcd_bl, GPIO_OUTPUT_HIGH);

	/* Give the USB-CDC host time to attach so the ID dump is not lost. */
	k_msleep(3000);
	printk("\n[TFT] raw WeAct lcd.c port, write %u Hz, read %u Hz, CS guard %u us\n",
	       (unsigned int)SPI_WRITE_HZ, (unsigned int)SPI_READ_HZ, CS_GUARD_US);

	lcd_reset();
	lcd_wr_reg(0x11); /* Sleep out */
	k_msleep(120);

	/* WeAct LCD_Get_Id(): 00 00 00 => ILI9341, anything else => ST7789 */
	dump_read("RDDID (WeAct LCD_Get_Id)", 0x04, 4);
	dump_read("RDID4 (ILI9341: xx 00 93 41)", 0xD3, 4);
	dump_read("RDDST", 0x09, 5);

	uint8_t id[3];

	lcd_read(0x04, id, sizeof(id));
	bool is_st7789 = (id[0] | id[1] | id[2]) != 0;

	printk("[TFT] WeAct detection picks %s\n", is_st7789 ? "ST7789" : "ILI9341");
	if (is_st7789) {
		st7789_init();
	} else {
		ili9341_init();
	}
	LCD_CMD(0x36, 0x08); /* LCD_direction(0): BGR=1, MY=MX=MV=0 */

	dump_read("RDDPM (expect 9C)", 0x0A, 2);
	dump_read("RDDMADCTL (expect 08)", 0x0B, 2);
	dump_read("RDDCOLMOD (expect 05)", 0x0C, 2);

	while (1) {
		/* Repeat the ID dump each cycle: the USB-CDC port may attach late. */
		printk("[TFT] controller: %s (by WeAct rule)\n", is_st7789 ? "ST7789" : "ILI9341");
		dump_read("RDDID (WeAct LCD_Get_Id)", 0x04, 4);
		dump_read("RDID4 (ILI9341: xx 00 93 41)", 0xD3, 4);
		dump_read("RDDPM (expect 9C)", 0x0A, 2);
		dump_read("RDDMADCTL (expect 08)", 0x0B, 2);
		dump_read("RDDCOLMOD (expect 05)", 0x0C, 2);
		dump_touch();
		pad_selftest();
		wiring_scan();
		drive_matrix();
		set_drive(GPIO_DRIVE_CAP_3);
		state_after_traffic("drive=3");
		set_drive(GPIO_DRIVE_CAP_0);
		state_after_traffic("drive=0");
		traffic_test("drive=0 CS LOW RAMWR 0xAA", true, 0xAA, 64);
		traffic_test("drive=0 CS LOW RAMWR 0xAA", true, 0xAA, 320);
		set_drive(GPIO_DRIVE_CAP_3);
		vcc_watch();
		traffic_test("CS HIGH, data 0x00", false, 0x00, 64);
		traffic_test("CS HIGH, data 0xFF", false, 0xFF, 64);
		traffic_test("CS HIGH, data 0xAA", false, 0xAA, 64);
		traffic_test("CS LOW RAMWR, data 0x00", true, 0x00, 64);
		traffic_test("CS LOW RAMWR, data 0xFF", true, 0xFF, 64);
		traffic_test("CS LOW RAMWR, data 0xAA", true, 0xAA, 64);
		traffic_test("CS LOW RAMWR, data 0xAA", true, 0xAA, 2);
		/* Scan resets the panel: run the documented-wiring init again. */
		lcd_reset();
		lcd_wr_reg(0x11);
		k_msleep(120);
		if (is_st7789) {
			st7789_init();
		} else {
			ili9341_init();
		}
		LCD_CMD(0x36, 0x08);

		for (size_t i = 0; i < ARRAY_SIZE(fills); i++) {
			printk("[TFT] fill %s\n", fills[i].name);
			lcd_fill(solid, fills[i].rgb565);
			wait_polling_touch(STEP_DELAY_MS);
		}
		printk("[TFT] colour bars: white yellow cyan green magenta red blue black\n");
		lcd_fill(bars, 0);
		wait_polling_touch(2 * STEP_DELAY_MS);
	}

	return 0;
}
