/*
 * nRF24-compatible Enhanced ShockBurst on the nRF52840 RADIO at 250 kbit/s,
 * used in time slots granted by the Bluetooth controller.
 */

#ifndef HM_RADIO_H
#define HM_RADIO_H

#include <stdbool.h>
#include <stdint.h>
#include "hm_proto.h"

#define HM_RX_LOG_MAX		24

/* A received packet, kept for the console (printing is not possible in the slot) */
struct hm_rx_log {
	uint8_t len;
	uint8_t channel;
	int8_t rssi;
	int8_t frame;		/* result of hm_frames_add(): frame number or 0 */
	uint8_t data[HM_MAX_PACKET];
};

/* One exchange with the inverter, executed in a single radio time slot */
struct hm_xfer {
	/* in */
	uint8_t inv[4];
	uint8_t dtu[4];
	uint8_t tx[HM_MAX_PACKET];
	uint8_t tx_len;
	uint8_t tx_channel_idx;
	/* in/out: frames collected so far (kept across slots) */
	struct hm_frames *frames;
	/* out */
	int8_t rssi;		/* last received frame, dBm */
	uint8_t rx_count;	/* packets received in this slot */
	uint8_t rx_channel_idx;	/* channel of the last received frame */
	uint8_t timeouts;	/* radio waits that timed out (should be 0) */
	bool ran;		/* the exchange was executed */
	bool direct;		/* ... without a link layer time slot */
	struct hm_rx_log log[HM_RX_LOG_MAX];
	uint8_t log_cnt;	/* entries in log */
	uint8_t log_lost;	/* packets that did not fit into log */
};

/* RF channel (MHz above 2400) of a channel index */
uint8_t hm_radio_channel(uint8_t idx);

/* Duration of one radio slot */
#define HM_SLOT_MS		60

void hm_radio_init(void);

/*
 * Send xfer->tx and receive response frames (acknowledging each) until
 * the response is complete or the slot ends. Blocks the calling thread.
 *
 * radio_free: the caller made sure the Bluetooth link layer does not use
 * the radio (no connection, advertising stopped); the exchange then runs
 * directly instead of in a link layer time slot.
 *
 * Returns 0, -EAGAIN (crystal oscillator did not start) or the error of
 * the time slot request (-ETIMEDOUT: slot not granted in time).
 */
int hm_radio_exchange(struct hm_xfer *xfer, bool radio_free);

#endif /* HM_RADIO_H */
