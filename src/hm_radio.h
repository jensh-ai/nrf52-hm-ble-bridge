/*
 * nRF24-compatible Enhanced ShockBurst on the nRF52840 RADIO at 250 kbit/s,
 * used in time slots granted by the Bluetooth controller.
 */

#ifndef HM_RADIO_H
#define HM_RADIO_H

#include <stdint.h>
#include "hm_proto.h"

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
};

/* Duration of one radio slot */
#define HM_SLOT_MS		60

void hm_radio_init(void);

/*
 * Send xfer->tx and receive response frames (acknowledging each) until
 * the response is complete or the slot ends. Blocks the calling thread.
 * Returns 0 or a negative error code (slot not granted).
 */
int hm_radio_exchange(struct hm_xfer *xfer);

#endif /* HM_RADIO_H */
