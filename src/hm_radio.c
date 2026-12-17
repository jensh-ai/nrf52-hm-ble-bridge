/*
 * nRF24-compatible Enhanced ShockBurst on the nRF52840 RADIO at 250 kbit/s.
 *
 * The Bluetooth controller (Zephyr's open source link layer) owns the
 * RADIO. To use it in between, the exchange runs in a time slot that the
 * controller grants through its ticker, the same mechanism the flash driver
 * uses to erase and write flash while Bluetooth is active
 * (nrf_flash_sync_exe()). Inside the slot the link layer is idle and the
 * RADIO registers are ours; the link layer sets them up again for its
 * next event.
 *
 * The slot callback runs in interrupt context, so everything here polls
 * events and must not block or print.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/nrf_clock_control.h>
#include <zephyr/random/random.h>
#include <soc.h>
#include <string.h>

#include "soc_flash_nrf.h"
#include "hm_radio.h"

#define RADIO_MODE_NRF_250KBIT	2u	/* deprecated, undocumented on nRF52840 */

#define SLOT_WORK_US		((HM_SLOT_MS - 8) * 1000)	/* margin for switching */
#define RX_DWELL_US		4000	/* per channel while hopping */
#define DISABLE_TIMEOUT_US	200	/* DISABLE takes a few us */
#define TX_TIMEOUT_US		5000	/* ramp-up + 32 bytes at 250 kbit/s: ~1.6 ms */
#define HFCLK_TIMEOUT_MS	100

/* AhoyDTU channel list for HM inverters */
static const uint8_t channels[] = { 3, 23, 40, 61, 75 };
#define CHANNEL_CNT		ARRAY_SIZE(channels)

/* RAM layout for the radio: [0] LENGTH, [1] S1 (PID << 1 | NO_ACK), payload */
static uint8_t tx_buf[2 + HM_MAX_PACKET];
static uint8_t rx_buf[2 + HM_MAX_PACKET];
static uint8_t ack_buf[2];
static uint8_t tx_pid;
static uint32_t radio_timeouts;	/* waits that did not end, see hm_xfer */

/* ---- time ---------------------------------------------------------------- */

/* Hardware cycles (RTC, 32768 Hz); keeps counting while we block interrupts */
static uint32_t now(void)
{
	return k_cycle_get_32();
}

static uint32_t after_us(uint32_t us)
{
	return now() + k_us_to_cyc_ceil32(us);
}

static bool before(uint32_t t, uint32_t deadline)
{
	return (int32_t)(t - deadline) < 0;
}

/* ---- address conversion ---------------------------------------------------- */

static uint8_t bitrev8(uint8_t b)
{
	b = (uint8_t)((b & 0xF0) >> 4 | (b & 0x0F) << 4);
	b = (uint8_t)((b & 0xCC) >> 2 | (b & 0x33) << 2);
	b = (uint8_t)((b & 0xAA) >> 1 | (b & 0x55) << 1);
	return b;
}

/*
 * nRF24 address registers are 5 bytes, LSByte first: { 0x01, id[0..3] }.
 * On air the nRF24 sends id[3], id[2], id[1], id[0], 0x01, MSBit first.
 * The nRF52 sends BASE (LSByte first, LSBit first), then PREFIX.
 */
static uint32_t nrf24_base(const uint8_t id[4])
{
	return (uint32_t)bitrev8(id[3]) |
	       (uint32_t)bitrev8(id[2]) << 8 |
	       (uint32_t)bitrev8(id[1]) << 16 |
	       (uint32_t)bitrev8(id[0]) << 24;
}

/* ---- radio ----------------------------------------------------------------- */

/*
 * Wait for the DISABLED event, at most timeout_us. Every wait in the slot
 * is bounded: the slot runs in interrupt context, and a radio that never
 * reaches the expected state must not hang the whole firmware.
 */
static bool wait_disabled(uint32_t timeout_us)
{
	uint32_t end = after_us(timeout_us);

	while (!NRF_RADIO->EVENTS_DISABLED) {
		if (!before(now(), end)) {
			radio_timeouts++;
			return false;
		}
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
	return true;
}

/* Power cycle: all registers back to reset values, state DISABLED */
static void radio_power_cycle(void)
{
	NRF_RADIO->POWER = 0;
	NRF_RADIO->POWER = 1;
	NRF_RADIO->INTENCLR = 0xFFFFFFFF;
}

static void radio_disable(void)
{
	NRF_RADIO->SHORTS = 0;
	if (NRF_RADIO->STATE == RADIO_STATE_STATE_Disabled) {
		return;
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->TASKS_DISABLE = 1;
	wait_disabled(DISABLE_TIMEOUT_US);
}

static void radio_setup(const struct hm_xfer *x)
{
	radio_power_cycle();

	NRF_RADIO->MODE = RADIO_MODE_NRF_250KBIT;
	NRF_RADIO->TXPOWER = RADIO_TXPOWER_TXPOWER_Pos8dBm;

	/* ESB with dynamic payload length: 6-bit LENGTH + 3-bit S1 (PID, NO_ACK) */
	NRF_RADIO->PCNF0 = (6 << RADIO_PCNF0_LFLEN_Pos) |
			   (0 << RADIO_PCNF0_S0LEN_Pos) |
			   (3 << RADIO_PCNF0_S1LEN_Pos);
	NRF_RADIO->PCNF1 = (HM_MAX_PACKET << RADIO_PCNF1_MAXLEN_Pos) |
			   (0 << RADIO_PCNF1_STATLEN_Pos) |
			   (4 << RADIO_PCNF1_BALEN_Pos) |
			   (RADIO_PCNF1_ENDIAN_Big << RADIO_PCNF1_ENDIAN_Pos) |
			   (RADIO_PCNF1_WHITEEN_Disabled << RADIO_PCNF1_WHITEEN_Pos);

	/* nRF24 CRC: 16 bit, CCITT, init 0xFFFF, address included */
	NRF_RADIO->CRCCNF = (RADIO_CRCCNF_LEN_Two << RADIO_CRCCNF_LEN_Pos) |
			    (RADIO_CRCCNF_SKIPADDR_Include << RADIO_CRCCNF_SKIPADDR_Pos);
	NRF_RADIO->CRCINIT = 0xFFFF;
	NRF_RADIO->CRCPOLY = 0x11021;

	/* logical address 0: inverter, logical address 1: DTU (us) */
	NRF_RADIO->BASE0 = nrf24_base(x->inv);
	NRF_RADIO->BASE1 = nrf24_base(x->dtu);
	NRF_RADIO->PREFIX0 = (uint32_t)bitrev8(0x01) | (uint32_t)bitrev8(0x01) << 8;
	NRF_RADIO->RXADDRESSES = BIT(1);
}

static void radio_shutdown(void)
{
	radio_disable();
	radio_power_cycle();
}

/* Transmit buf to logical address addr and wait until done */
static bool radio_send(uint8_t channel, uint8_t addr, uint8_t *buf)
{
	bool done;

	radio_disable();
	NRF_RADIO->FREQUENCY = channel;
	NRF_RADIO->TXADDRESS = addr;
	NRF_RADIO->PACKETPTR = (uint32_t)buf;
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk;
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->TASKS_TXEN = 1;
	done = wait_disabled(TX_TIMEOUT_US);
	NRF_RADIO->SHORTS = 0;
	if (!done) {
		radio_disable();
	}
	return done;
}

static void radio_rx_start(uint8_t channel)
{
	radio_disable();
	NRF_RADIO->FREQUENCY = channel;
	NRF_RADIO->PACKETPTR = (uint32_t)rx_buf;
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk |
			    RADIO_SHORTS_ADDRESS_RSSISTART_Msk;
	NRF_RADIO->EVENTS_END = 0;
	NRF_RADIO->TASKS_RXEN = 1;
}

/* Continue receiving on the same channel after a CRC error */
static void radio_rx_restart(void)
{
	NRF_RADIO->EVENTS_END = 0;
	NRF_RADIO->TASKS_START = 1;
}

/* Answer a received packet with an empty ESB acknowledgement */
static void send_ack(uint8_t channel, uint8_t s1)
{
	ack_buf[0] = 0;
	ack_buf[1] = s1 & 0x06;	/* same PID */
	radio_send(channel, 1, ack_buf);
}

/* ---- exchange (slot context) ------------------------------------------------ */

static void log_packet(struct hm_xfer *x, uint8_t channel, const uint8_t *pkt,
		       uint8_t len, int frame)
{
	struct hm_rx_log *l;

	if (x->log_cnt >= HM_RX_LOG_MAX) {
		x->log_lost++;
		return;
	}
	l = &x->log[x->log_cnt++];
	l->len = len;
	l->channel = channel;
	l->rssi = x->rssi;
	l->frame = (int8_t)frame;
	memcpy(l->data, pkt, len);
}

static void exchange(struct hm_xfer *x)
{
	uint32_t end = after_us(SLOT_WORK_US);
	uint8_t idx = (x->tx_channel_idx + 3) % CHANNEL_CNT;
	uint8_t pkt[HM_MAX_PACKET];

	radio_setup(x);

	tx_buf[0] = x->tx_len;
	tx_buf[1] = (uint8_t)(tx_pid << 1);	/* NO_ACK = 0: ACK requested */
	tx_pid = (tx_pid + 1) & 0x03;
	memcpy(&tx_buf[2], x->tx, x->tx_len);
	if (!radio_send(channels[x->tx_channel_idx], 0, tx_buf)) {
		radio_shutdown();
		return;
	}

	while (before(now(), end) && !hm_frames_complete(x->frames)) {
		uint32_t hop = after_us(RX_DWELL_US);

		radio_rx_start(channels[idx]);
		while (before(now(), hop) && before(now(), end)) {
			uint8_t len;

			if (!NRF_RADIO->EVENTS_END) {
				continue;
			}
			if (!NRF_RADIO->CRCSTATUS) {
				radio_rx_restart();
				continue;
			}

			len = rx_buf[0] & 0x3F;
			if (len > HM_MAX_PACKET) {
				len = HM_MAX_PACKET;
			}
			memcpy(pkt, &rx_buf[2], len);
			send_ack(channels[idx], rx_buf[1]);

			x->rssi = -(int8_t)NRF_RADIO->RSSISAMPLE;
			x->rx_count++;
			x->rx_channel_idx = idx;
			log_packet(x, channels[idx], pkt, len,
				   hm_frames_add(x->frames, pkt, len, x->inv));

			/* stay on a channel that delivers */
			radio_rx_start(channels[idx]);
			hop = after_us(RX_DWELL_US);
		}
		idx = (idx + 1) % CHANNEL_CNT;
	}

	radio_shutdown();
}

static int slot_handler(void *context)
{
	struct hm_xfer *x = context;

	exchange(x);
	x->ran = true;
	return FLASH_OP_DONE;
}

/* ---- thread API ------------------------------------------------------------- */

uint8_t hm_radio_channel(uint8_t idx)
{
	return channels[idx % CHANNEL_CNT];
}

static struct onoff_manager *hfclk_mgr;

void hm_radio_init(void)
{
	hfclk_mgr = z_nrf_clock_control_get_onoff(CLOCK_CONTROL_NRF_SUBSYS_HF);

	/*
	 * An ESB receiver drops a packet whose PID and CRC equal those of the
	 * previous one. Starting at a random PID after every boot keeps the
	 * first request of a new boot from matching the last one of the
	 * previous boot.
	 */
	tx_pid = (uint8_t)(sys_rand32_get() & 0x03);
}

static int hfclk_request(struct onoff_client *cli)
{
	int res;
	int err;

	sys_notify_init_spinwait(&cli->notify);
	err = onoff_request(hfclk_mgr, cli);
	if (err < 0) {
		return err;
	}
	for (int64_t end = k_uptime_get() + HFCLK_TIMEOUT_MS;;) {
		err = sys_notify_fetch_result(&cli->notify, &res);
		if (err != -EAGAIN) {
			return err ? err : res;
		}
		if (k_uptime_get() > end) {
			onoff_cancel_or_release(hfclk_mgr, cli);
			return -ETIMEDOUT;
		}
	}
}

int hm_radio_exchange(struct hm_xfer *x, bool radio_free)
{
	struct flash_op_desc op = {
		.handler = slot_handler,
		.context = (struct flash_context *)(void *)x,
	};
	struct onoff_client cli;
	int err;

	x->rx_count = 0;
	x->ran = false;
	x->direct = false;
	radio_timeouts = 0;
	x->log_cnt = 0;
	x->log_lost = 0;

	/* The crystal oscillator must run during the whole slot */
	err = hfclk_request(&cli);
	if (err < 0) {
		return -EAGAIN;
	}

	if (radio_free || !nrf_flash_sync_is_required()) {
		/* No Bluetooth activity: the radio is ours */
		x->direct = true;
		k_sched_lock();	/* keep other threads off the ACK timing */
		exchange(x);
		k_sched_unlock();
		x->ran = true;
		err = 0;
	} else {
		nrf_flash_sync_set_context(HM_SLOT_MS * 1000);
		err = nrf_flash_sync_exe(&op);
	}

	onoff_release(hfclk_mgr);
	x->timeouts = (uint8_t)MIN(radio_timeouts, 255U);
	return err;
}
