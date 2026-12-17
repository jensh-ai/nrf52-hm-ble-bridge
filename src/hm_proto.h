/*
 * Hoymiles HM protocol: packet building, frame assembly and decoding.
 * Portable C without Zephyr dependencies (also built by the host test).
 * See docs/protocol.md.
 */

#ifndef HM_PROTO_H
#define HM_PROTO_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define HM_MAX_PACKET		32	/* ESB payload limit */
#define HM_HDR_LEN		10	/* type, 2x id, frame */
#define HM_MAX_FRAMES		8
#define HM_FRAME_DATA		(HM_MAX_PACKET - HM_HDR_LEN - 1)
#define HM_MAX_PAYLOAD		(HM_MAX_FRAMES * HM_FRAME_DATA)
#define HM_MAX_DC		4

#define HM_TX_REQ_INFO		0x15
#define HM_RESP_INFO		0x95	/* HM_TX_REQ_INFO | 0x80 */
#define HM_ALL_FRAMES		0x80
#define HM_LAST_FRAME		0x80
#define HM_CMD_REALTIME		0x0B	/* RealTimeRunData_Debug */

/* One DC input (PV module) */
struct hm_dc {
	uint16_t udc;		/* 0.1 V */
	uint16_t idc;		/* 0.01 A */
	uint16_t pdc;		/* 0.1 W */
	uint16_t yd;		/* Wh today */
	uint32_t yt;		/* Wh total */
};

/* Decoded RealTimeRunData_Debug response */
struct hm_data {
	uint8_t n_dc;		/* 1, 2 or 4 inputs */
	uint16_t uac;		/* 0.1 V */
	uint16_t iac;		/* 0.01 A */
	uint16_t pac;		/* 0.1 W */
	int16_t q;		/* 0.1 var */
	uint16_t freq;		/* 0.01 Hz */
	int16_t pf;		/* 0.001 */
	int16_t temp;		/* 0.1 degC */
	uint16_t evt;		/* event counter */
	struct hm_dc dc[HM_MAX_DC];
};

/* Frames of one response, collected in any order */
struct hm_frames {
	uint8_t data[HM_MAX_FRAMES][HM_FRAME_DATA];
	uint8_t len[HM_MAX_FRAMES];
	uint8_t received;	/* bit n: frame n + 1 received */
	uint8_t last;		/* number of the last frame, 0 = unknown */
};

uint8_t hm_crc8(const uint8_t *buf, size_t len);
uint16_t hm_crc16(const uint8_t *buf, size_t len);

/* Serial number string (12 hex digits) -> 4 byte radio id */
void hm_serial_to_id(const char *serial, uint8_t id[4]);

/* Build the RealTimeRunData_Debug request, returns its length (27) */
size_t hm_build_request(uint8_t *p, const uint8_t inv[4], const uint8_t dtu[4],
			uint32_t unix_time);

/* Build a request for one missing frame (1-based), returns its length (11) */
size_t hm_build_resend(uint8_t *p, const uint8_t inv[4], const uint8_t dtu[4],
		       uint8_t frame);

void hm_frames_reset(struct hm_frames *f);

/*
 * Check one received packet and store it if it is a response frame from
 * the inverter. Returns the frame number (1-based) or 0 if it was ignored.
 */
int hm_frames_add(struct hm_frames *f, const uint8_t *pkt, size_t len,
		  const uint8_t inv[4]);

bool hm_frames_complete(const struct hm_frames *f);

/* First missing frame (1-based), 0 if the last frame is not known yet */
int hm_frames_missing(const struct hm_frames *f);

/*
 * Concatenate the frames and check the CRC-16. Returns the payload length
 * without CRC-16, or a negative value on error.
 */
int hm_frames_assemble(const struct hm_frames *f, uint8_t *payload, size_t size);

/* Decode an assembled payload (30, 42 or 62 bytes). Returns 0 or -1. */
int hm_decode(const uint8_t *payload, int len, struct hm_data *d);

#endif /* HM_PROTO_H */
