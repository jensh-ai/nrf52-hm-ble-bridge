/*
 * Hoymiles HM probe for nRF52840 (nice!nano), Zephyr / nRF Connect SDK.
 *
 * Sends a "RealTimeRunData_Debug" request (0x15 / 0x0B) to a Hoymiles HM
 * inverter using the nRF24-compatible Enhanced ShockBurst air format at
 * 250 kbit/s and prints every received frame as hex on the USB console.
 *
 * Protocol details taken from AhoyDTU (src/hm/Radio.h, NrfRadio.h,
 * hmInverter.h, utils/crc.cpp).
 *
 * NOTE: 250 kbit/s (RADIO->MODE = 2, "Nrf_250Kbit") is undocumented on the
 * nRF52840. This firmware is the experiment to find out if it still works.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/drivers/uart/cdc_acm.h>
#include <soc.h>
#include <string.h>
#include <stdlib.h>

/* ---- configuration ------------------------------------------------------ */

/*
 * Inverter serial number as printed on the label (12 digits). Passed in by
 * CMake from the environment variable INVERTER_SERIAL at build time.
 */
#ifndef INVERTER_SERIAL
#error "INVERTER_SERIAL not set: export INVERTER_SERIAL=<12-digit serial>"
#endif

/* Our own (fake) DTU serial; AhoyDTU uses 0x8xxxxxxx */
#define DTU_SERIAL		0x81001765u

/* Unix time of the build (set by CMake); the inverter only logs it */
#define UNIX_TIME_BASE		((uint32_t)BUILD_EPOCH)

#define RADIO_MODE_NRF_250KBIT	2u		/* deprecated / undocumented */

#define RX_WINDOW_MS		500		/* listen time after each request */
#define RX_HOP_MS		5		/* time per RX channel */
#define REQUEST_PERIOD_MS	2000

/* ---- protocol constants (from AhoyDTU) ---------------------------------- */

#define TX_REQ_INFO		0x15
#define ALL_FRAMES		0x80
#define CMD_REALTIME_DEBUG	0x0B

static const uint8_t rf_channels[] = { 3, 23, 40, 61, 75 };
#define RF_CHANNEL_CNT		ARRAY_SIZE(rf_channels)

/* ---- buffers ------------------------------------------------------------ */

/* RAM layout for the radio: [0] LENGTH, [1] S1 (PID/NO_ACK), [2..] payload */
static uint8_t tx_buf[2 + 32];
static uint8_t rx_buf[2 + 32];

static uint8_t inv_id[4];	/* last 8 serial digits as 4 bytes */
static uint8_t dtu_id[4];
static uint8_t pid;

/* ---- helpers ------------------------------------------------------------ */

static uint8_t bitrev8(uint8_t b)
{
	b = (b & 0xF0) >> 4 | (b & 0x0F) << 4;
	b = (b & 0xCC) >> 2 | (b & 0x33) << 2;
	b = (b & 0xAA) >> 1 | (b & 0x55) << 1;
	return b;
}

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = v >> 24;
	p[1] = v >> 16;
	p[2] = v >> 8;
	p[3] = v;
}

/* CRC-8, poly 0x01, init 0x00 (AhoyDTU crc8) */
static uint8_t crc8(const uint8_t *buf, size_t len)
{
	uint8_t crc = 0x00;

	for (size_t i = 0; i < len; i++) {
		crc ^= buf[i];
		for (int b = 0; b < 8; b++) {
			crc = (crc << 1) ^ ((crc & 0x80) ? 0x01 : 0x00);
		}
	}
	return crc;
}

/* CRC-16/MODBUS, poly 0xA001 reflected, init 0xFFFF (AhoyDTU crc16) */
static uint16_t crc16(const uint8_t *buf, size_t len)
{
	uint16_t crc = 0xFFFF;

	for (size_t i = 0; i < len; i++) {
		crc ^= buf[i];
		for (int b = 0; b < 8; b++) {
			crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
		}
	}
	return crc;
}

static void dump(const char *tag, const uint8_t *p, size_t len)
{
	printk("%s", tag);
	for (size_t i = 0; i < len; i++) {
		printk(" %02X", p[i]);
	}
	printk("\n");
}

/*
 * nRF24 address registers are 5 bytes, LSByte first: r[0..4].
 * AhoyDTU uses r = { 0x01, id[0], id[1], id[2], id[3] }.
 * On air the nRF24 sends r[4] .. r[0], each byte MSBit first.
 * The nRF52 sends BASE (LSByte first, LSBit first), then PREFIX,
 * so every byte has to be bit-reversed and the order mapped accordingly.
 */
static uint32_t nrf24_base(const uint8_t id[4])
{
	/* r[4] = id[3] goes on air first -> BASE byte 0 */
	return (uint32_t)bitrev8(id[3]) |
	       (uint32_t)bitrev8(id[2]) << 8 |
	       (uint32_t)bitrev8(id[1]) << 16 |
	       (uint32_t)bitrev8(id[0]) << 24;
}

/* ---- radio -------------------------------------------------------------- */

static void hfclk_start(void)
{
	NRF_CLOCK->EVENTS_HFCLKSTARTED = 0;
	NRF_CLOCK->TASKS_HFCLKSTART = 1;
	while (!NRF_CLOCK->EVENTS_HFCLKSTARTED) {
	}
}

static void radio_disable(void)
{
	NRF_RADIO->SHORTS = 0;
	if (NRF_RADIO->STATE == RADIO_STATE_STATE_Disabled) {
		return;
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->TASKS_DISABLE = 1;
	while (!NRF_RADIO->EVENTS_DISABLED) {
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
}

static void radio_init(void)
{
	NRF_RADIO->POWER = 1;
	radio_disable();

	NRF_RADIO->MODE = RADIO_MODE_NRF_250KBIT;
	NRF_RADIO->TXPOWER = RADIO_TXPOWER_TXPOWER_Pos8dBm;

	/* ESB with dynamic payload length: 6-bit LENGTH + 3-bit S1 (PID, NO_ACK) */
	NRF_RADIO->PCNF0 = (6 << RADIO_PCNF0_LFLEN_Pos) |
			   (0 << RADIO_PCNF0_S0LEN_Pos) |
			   (3 << RADIO_PCNF0_S1LEN_Pos);

	NRF_RADIO->PCNF1 = (32 << RADIO_PCNF1_MAXLEN_Pos) |
			   (0 << RADIO_PCNF1_STATLEN_Pos) |
			   (4 << RADIO_PCNF1_BALEN_Pos) |
			   (RADIO_PCNF1_ENDIAN_Big << RADIO_PCNF1_ENDIAN_Pos) |
			   (RADIO_PCNF1_WHITEEN_Disabled << RADIO_PCNF1_WHITEEN_Pos);

	/* nRF24 CRC: 16 bit, CCITT, init 0xFFFF, address included */
	NRF_RADIO->CRCCNF = (RADIO_CRCCNF_LEN_Two << RADIO_CRCCNF_LEN_Pos) |
			    (RADIO_CRCCNF_SKIPADDR_Include << RADIO_CRCCNF_SKIPADDR_Pos);
	NRF_RADIO->CRCINIT = 0xFFFF;
	NRF_RADIO->CRCPOLY = 0x11021;

	/* logical address 0: inverter (TX), logical address 1: DTU (RX) */
	NRF_RADIO->BASE0 = nrf24_base(inv_id);
	NRF_RADIO->BASE1 = nrf24_base(dtu_id);
	NRF_RADIO->PREFIX0 = (uint32_t)bitrev8(0x01) << 0 |	/* AP0 */
			     (uint32_t)bitrev8(0x01) << 8;	/* AP1 */
	NRF_RADIO->TXADDRESS = 0;
	NRF_RADIO->RXADDRESSES = BIT(1);
}

static void radio_tx(uint8_t channel, const uint8_t *data, uint8_t len)
{
	radio_disable();
	NRF_RADIO->FREQUENCY = channel;

	tx_buf[0] = len;
	tx_buf[1] = (pid << 1) | 0;	/* NO_ACK = 0: request ACK like AhoyDTU */
	pid = (pid + 1) & 0x03;
	memcpy(&tx_buf[2], data, len);

	NRF_RADIO->PACKETPTR = (uint32_t)tx_buf;
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk;
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->TASKS_TXEN = 1;
	while (!NRF_RADIO->EVENTS_DISABLED) {
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->SHORTS = 0;
}

static void radio_rx_start(uint8_t channel)
{
	radio_disable();
	NRF_RADIO->FREQUENCY = channel;
	NRF_RADIO->PACKETPTR = (uint32_t)rx_buf;
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk |
			    RADIO_SHORTS_END_START_Msk |
			    RADIO_SHORTS_ADDRESS_RSSISTART_Msk;
	NRF_RADIO->EVENTS_END = 0;
	NRF_RADIO->TASKS_RXEN = 1;
}

/* ---- 1200 baud touch: reboot into the UF2 bootloader ------------------- */

#define TOUCH_BAUD	1200
#define UF2_MAGIC	0x57	/* Adafruit nRF52 bootloader: start in UF2 mode */

static const struct device *const cdc = DEVICE_DT_GET_ONE(zephyr_cdc_acm_uart);

static void bootloader_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	NRF_POWER->GPREGRET = UF2_MAGIC;
	sys_reboot(SYS_REBOOT_COLD);
}

static K_WORK_DELAYABLE_DEFINE(bootloader_work, bootloader_work_fn);

static void dte_rate_cb(const struct device *dev, uint32_t rate)
{
	ARG_UNUSED(dev);
	if (rate == TOUCH_BAUD) {
		/* let the host finish its USB requests first */
		k_work_schedule(&bootloader_work, K_MSEC(200));
	}
}

/* ---- protocol ----------------------------------------------------------- */

static uint8_t build_request(uint8_t *p)
{
	uint8_t len;

	memset(p, 0, 32);
	p[0] = TX_REQ_INFO;
	memcpy(&p[1], inv_id, 4);
	memcpy(&p[5], dtu_id, 4);
	p[9] = ALL_FRAMES;
	p[10] = CMD_REALTIME_DEBUG;
	put_be32(&p[12], UNIX_TIME_BASE + (uint32_t)(k_uptime_get() / 1000));
	len = 24;

	uint16_t c16 = crc16(&p[10], len - 10);

	p[len++] = c16 >> 8;
	p[len++] = c16 & 0xFF;
	p[len] = crc8(p, len);
	len++;
	return len;	/* 27 */
}

static void handle_rx(uint8_t channel)
{
	uint8_t len = rx_buf[0] & 0x3F;
	uint8_t rssi = NRF_RADIO->RSSISAMPLE;
	uint8_t frame[32];

	if (len == 0 || len > 32) {
		return;
	}
	memcpy(frame, &rx_buf[2], len);

	bool ours = memcmp(&frame[1], inv_id, 4) == 0;
	bool crc_ok = crc8(frame, len - 1) == frame[len - 1];

	printk("RX ch%02u -%udBm len%2u %s%s frame %u%s |",
	       channel, rssi, len,
	       ours ? "" : "OTHER ",
	       crc_ok ? "crc8 ok" : "crc8 BAD",
	       frame[9] & 0x7F, (frame[9] & 0x80) ? " (last)" : "");
	for (uint8_t i = 0; i < len; i++) {
		printk(" %02X", frame[i]);
	}
	printk("\n");
}

static void listen(uint8_t tx_idx)
{
	/* AhoyDTU (HM): rx = tx + 3, then alternates with rx + 4 */
	uint8_t rx_idx[2] = {
		(tx_idx + 3) % RF_CHANNEL_CNT,
		(tx_idx + 3 + 4) % RF_CHANNEL_CNT,
	};
	int64_t end = k_uptime_get() + RX_WINDOW_MS;
	int sel = 0;

	while (k_uptime_get() < end) {
		uint8_t ch = rf_channels[rx_idx[sel]];
		int64_t hop = k_uptime_get() + RX_HOP_MS;

		radio_rx_start(ch);
		while (k_uptime_get() < hop) {
			if (NRF_RADIO->EVENTS_END) {
				NRF_RADIO->EVENTS_END = 0;
				if (NRF_RADIO->CRCSTATUS) {
					handle_rx(ch);
					/* stay on a channel that delivers */
					hop = k_uptime_get() + RX_HOP_MS;
				}
			}
		}
		sel ^= 1;
	}
	radio_disable();
}

int main(void)
{
	uint64_t serial = strtoull(INVERTER_SERIAL, NULL, 16);
	uint8_t req[32];
	uint8_t tx_idx = 0;

	put_be32(inv_id, (uint32_t)serial);
	put_be32(dtu_id, DTU_SERIAL);

	cdc_acm_dte_rate_callback_set(cdc, dte_rate_cb);

	k_msleep(3000);	/* time to open the USB terminal */
	printk("\nHoymiles probe, inverter %s, MODE=%u (250 kbit/s)\n",
	       INVERTER_SERIAL, RADIO_MODE_NRF_250KBIT);

	hfclk_start();
	radio_init();

	while (1) {
		uint8_t len = build_request(req);

		printk("TX ch%02u:", rf_channels[tx_idx]);
		dump("", req, len);

		radio_tx(rf_channels[tx_idx], req, len);
		listen(tx_idx);

		tx_idx = (tx_idx + 1) % RF_CHANNEL_CNT;
		k_msleep(REQUEST_PERIOD_MS);
	}
	return 0;
}
