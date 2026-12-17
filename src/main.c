/*
 * Hoymiles HM inverter to Bluetooth LE bridge for the nice!nano (nRF52840).
 *
 * Polls a Hoymiles HM inverter directly with the nRF52840 radio
 * (nRF24-compatible Enhanced ShockBurst at 250 kbit/s), prints the decoded
 * values on the USB console and offers them in a GATT service for the
 * Web Bluetooth app in web/. Protocol: docs/protocol.md.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/drivers/uart/cdc_acm.h>
#include <soc.h>
#include <stdlib.h>

#include "hm_proto.h"
#include "hm_radio.h"
#include "ble.h"

/*
 * Inverter serial number as printed on the label (12 digits). Passed in by
 * CMake from the environment variable INVERTER_SERIAL at build time.
 */
#ifndef INVERTER_SERIAL
#error "INVERTER_SERIAL not set: export INVERTER_SERIAL=<12-digit serial>"
#endif

#define POLL_INTERVAL_MS	5000
#define POLL_OFFLINE_MS		30000	/* after FAILS_OFFLINE failed polls */
#define FAILS_OFFLINE		5
#define SLOTS_PER_POLL		4
#define CHANNEL_CNT		5

/* ---- 1200 baud touch: reboot into the UF2 bootloader ---------------------- */

#define TOUCH_BAUD	1200
#define UF2_MAGIC	0x57	/* Adafruit nRF52 bootloader: start in UF2 mode */
/* Adafruit nRF52840 bootloader double-reset detection (as used by ESPHome) */
#define DBL_RESET_MEM	((volatile uint32_t *)0x20007F7CUL)
#define DBL_RESET_MAGIC	0x5A1AD5UL

static const struct device *const cdc = DEVICE_DT_GET_ONE(zephyr_cdc_acm_uart);

/*
 * Reboot into the Adafruit bootloader in UF2 mode. It checks GPREGRET after
 * a soft reset (0x57 UF2); the double-reset marker in RAM is a second way
 * in, also understood by older versions.
 */
static void bootloader_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	*DBL_RESET_MEM = DBL_RESET_MAGIC;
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

/* ---- console output ------------------------------------------------------- */

/* Format a fixed point value, e.g. (2297, 1) -> "229.7" */
static const char *fixed(char *buf, int32_t v, int decimals)
{
	static const int32_t div[] = { 1, 10, 100, 1000 };
	int32_t d = div[decimals];
	uint32_t a = (uint32_t)(v < 0 ? -v : v);

	if (decimals == 0) {
		snprintk(buf, 16, "%d", v);
	} else {
		snprintk(buf, 16, "%s%u.%0*u", v < 0 ? "-" : "",
			 a / d, decimals, a % d);
	}
	return buf;
}

static void print_data(uint32_t poll, const struct hm_data *d, int8_t rssi)
{
	char b[6][16];

	printk("#%u HM-%dch %ddBm  AC %sV %sA %sW %sHz PF %s Q %svar %sC evt %u\n",
	       poll, d->n_dc, rssi,
	       fixed(b[0], d->uac, 1), fixed(b[1], d->iac, 2), fixed(b[2], d->pac, 1),
	       fixed(b[3], d->freq, 2), fixed(b[4], d->pf, 3), fixed(b[5], d->q, 1),
	       fixed(b[0], d->temp, 1), d->evt);
	for (int i = 0; i < d->n_dc; i++) {
		const struct hm_dc *dc = &d->dc[i];

		printk("   DC%d %sV %sA %sW  today %uWh  total %skWh\n", i + 1,
		       fixed(b[1], dc->udc, 1), fixed(b[2], dc->idc, 2),
		       fixed(b[3], dc->pdc, 1), dc->yd, fixed(b[4], (int32_t)dc->yt, 3));
	}
}

/* Raw packets as hex, for analysis */
static void print_hex(const uint8_t *p, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		printk(" %02X", p[i]);
	}
	printk("\n");
}

static void print_exchange(const struct hm_xfer *x)
{
	printk("TX ch%02u:", hm_radio_channel(x->tx_channel_idx));
	print_hex(x->tx, x->tx_len);

	for (int i = 0; i < x->log_cnt; i++) {
		const struct hm_rx_log *l = &x->log[i];

		if (l->frame > 0) {
			printk("RX ch%02u %ddBm len%2u frame %d |", l->channel,
			       l->rssi, l->len, l->frame);
		} else {
			printk("RX ch%02u %ddBm len%2u ignored |", l->channel,
			       l->rssi, l->len);
		}
		print_hex(l->data, l->len);
	}
	if (x->log_lost) {
		printk("RX %u more packets not logged\n", x->log_lost);
	}
}

/* ---- polling -------------------------------------------------------------- */

static struct hm_frames frames;
static struct hm_xfer xfer;
static uint8_t tx_idx;

static int poll_inverter(struct hm_data *d)
{
	uint8_t payload[HM_MAX_PAYLOAD];
	int len;

	hm_frames_reset(&frames);
	xfer.frames = &frames;

	for (int slot = 0; slot < SLOTS_PER_POLL; slot++) {
		int missing = hm_frames_missing(&frames);
		int err;

		if (missing) {
			xfer.tx_len = (uint8_t)hm_build_resend(xfer.tx, xfer.inv,
							       xfer.dtu, (uint8_t)missing);
		} else {
			uint32_t now = (uint32_t)BUILD_EPOCH +
				       (uint32_t)(k_uptime_get() / 1000);

			xfer.tx_len = (uint8_t)hm_build_request(xfer.tx, xfer.inv,
								xfer.dtu, now);
		}
		xfer.tx_channel_idx = tx_idx;

		err = hm_radio_exchange(&xfer);
		if (err) {
			printk("radio slot failed (%d)\n", err);
		} else {
			print_exchange(&xfer);
		}
		if (hm_frames_complete(&frames)) {
			break;
		}
		/* no luck on this channel: try the next one */
		tx_idx = (tx_idx + 1) % CHANNEL_CNT;
	}

	len = hm_frames_assemble(&frames, payload, sizeof(payload));
	if (len < 0) {
		return len;
	}
	return hm_decode(payload, len, d);
}

int main(void)
{
	struct hm_data data;
	uint32_t poll = 0;
	int fails = 0;
	bool have_data = false;
	int err;

	cdc_acm_dte_rate_callback_set(cdc, dte_rate_cb);

	hm_serial_to_id(INVERTER_SERIAL, xfer.inv);
	/* Own DTU serial, derived from the chip so it differs from other DTUs */
	hm_serial_to_id("0", xfer.dtu);
	xfer.dtu[0] = 0x83;
	xfer.dtu[1] = (uint8_t)(NRF_FICR->DEVICEID[0] >> 16);
	xfer.dtu[2] = (uint8_t)(NRF_FICR->DEVICEID[0] >> 8);
	xfer.dtu[3] = (uint8_t)NRF_FICR->DEVICEID[0];

	hm_radio_init();
	err = ble_init();
	if (err) {
		printk("BLE init failed (%d)\n", err);
	}

	k_msleep(3000);	/* time to open the USB terminal */
	printk("\nHoymiles BLE bridge, inverter %s\n", INVERTER_SERIAL);

	while (1) {
		poll++;
		err = poll_inverter(&data);
		if (err == 0) {
			print_data(poll, &data, xfer.rssi);
			ble_update(BLE_STATE_OK, &data, xfer.rssi);
			have_data = true;
			fails = 0;
		} else {
			printk("#%u no complete response (%d, %u packets)\n",
			       poll, err, xfer.rx_count);
			ble_update(have_data ? BLE_STATE_STALE : BLE_STATE_NO_DATA,
				   NULL, 0);
			fails++;
		}
		k_msleep(fails >= FAILS_OFFLINE ? POLL_OFFLINE_MS : POLL_INTERVAL_MS);
	}
	return 0;
}
