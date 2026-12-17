/*
 * Hoymiles HM protocol: packet building, frame assembly and decoding.
 * Layouts and CRCs follow AhoyDTU (src/hm/hmDefines.h, utils/crc.cpp).
 */

#include <string.h>
#include "hm_proto.h"

uint8_t hm_crc8(const uint8_t *buf, size_t len)
{
	uint8_t crc = 0x00;

	for (size_t i = 0; i < len; i++) {
		crc ^= buf[i];
		for (int b = 0; b < 8; b++) {
			crc = (uint8_t)((crc << 1) ^ ((crc & 0x80) ? 0x01 : 0x00));
		}
	}
	return crc;
}

uint16_t hm_crc16(const uint8_t *buf, size_t len)
{
	uint16_t crc = 0xFFFF;

	for (size_t i = 0; i < len; i++) {
		crc ^= buf[i];
		for (int b = 0; b < 8; b++) {
			crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
		}
	}
	return crc;
}

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static uint16_t get_u16(const uint8_t *p)
{
	return (uint16_t)(p[0] << 8 | p[1]);
}

static uint32_t get_u32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
	       (uint32_t)p[2] << 8 | p[3];
}

static int hex_digit(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

void hm_serial_to_id(const char *serial, uint8_t id[4])
{
	uint32_t v = 0;

	/* The serial is read as hex number; the id is its lower 32 bits */
	for (int i = 0; serial[i] && i < 12; i++) {
		int d = hex_digit(serial[i]);

		if (d < 0) {
			break;
		}
		v = v << 4 | (uint32_t)d;
	}
	put_be32(id, v);
}

static void build_header(uint8_t *p, const uint8_t inv[4], const uint8_t dtu[4],
			 uint8_t frame)
{
	p[0] = HM_TX_REQ_INFO;
	memcpy(&p[1], inv, 4);
	memcpy(&p[5], dtu, 4);
	p[9] = frame;
}

size_t hm_build_request(uint8_t *p, const uint8_t inv[4], const uint8_t dtu[4],
			uint32_t unix_time)
{
	size_t len = 24;
	uint16_t crc;

	memset(p, 0, HM_MAX_PACKET);
	build_header(p, inv, dtu, HM_ALL_FRAMES);
	p[10] = HM_CMD_REALTIME;
	put_be32(&p[12], unix_time);

	crc = hm_crc16(&p[10], len - 10);
	p[len++] = (uint8_t)(crc >> 8);
	p[len++] = (uint8_t)crc;
	p[len] = hm_crc8(p, len);
	return len + 1;
}

size_t hm_build_resend(uint8_t *p, const uint8_t inv[4], const uint8_t dtu[4],
		       uint8_t frame)
{
	build_header(p, inv, dtu, (uint8_t)(HM_ALL_FRAMES | frame));
	p[10] = hm_crc8(p, 10);
	return 11;
}

void hm_frames_reset(struct hm_frames *f)
{
	memset(f, 0, sizeof(*f));
}

int hm_frames_add(struct hm_frames *f, const uint8_t *pkt, size_t len,
		  const uint8_t inv[4])
{
	int frame;
	size_t n;

	if (len < HM_HDR_LEN + 2 || pkt[0] != HM_RESP_INFO) {
		return 0;
	}
	if (memcmp(&pkt[1], inv, 4) != 0) {
		return 0;
	}
	if (hm_crc8(pkt, len - 1) != pkt[len - 1]) {
		return 0;
	}

	frame = pkt[9] & 0x7F;
	if (frame < 1 || frame > HM_MAX_FRAMES) {
		return 0;
	}
	n = len - HM_HDR_LEN - 1;
	memcpy(f->data[frame - 1], &pkt[HM_HDR_LEN], n);
	f->len[frame - 1] = (uint8_t)n;
	f->received |= (uint8_t)(1u << (frame - 1));
	if (pkt[9] & HM_LAST_FRAME) {
		f->last = (uint8_t)frame;
	}
	return frame;
}

bool hm_frames_complete(const struct hm_frames *f)
{
	uint8_t all;

	if (f->last == 0) {
		return false;
	}
	all = (uint8_t)((1u << f->last) - 1);
	return (f->received & all) == all;
}

int hm_frames_missing(const struct hm_frames *f)
{
	for (int i = 0; i < f->last; i++) {
		if (!(f->received & (1u << i))) {
			return i + 1;
		}
	}
	return 0;
}

int hm_frames_assemble(const struct hm_frames *f, uint8_t *payload, size_t size)
{
	size_t len = 0;

	if (!hm_frames_complete(f)) {
		return -1;
	}
	for (int i = 0; i < f->last; i++) {
		if (len + f->len[i] > size) {
			return -1;
		}
		memcpy(&payload[len], f->data[i], f->len[i]);
		len += f->len[i];
	}
	if (len < 2) {
		return -1;
	}
	len -= 2;
	if (hm_crc16(payload, len) != get_u16(&payload[len])) {
		return -2;
	}
	return (int)len;
}

/* Offsets of the AC values, see docs/protocol.md */
struct ac_layout {
	uint8_t uac, freq, pac, q, iac, pf, temp, evt;
};

static void decode_ac(const uint8_t *p, const struct ac_layout *l, struct hm_data *d)
{
	d->uac = get_u16(&p[l->uac]);
	d->freq = get_u16(&p[l->freq]);
	d->pac = get_u16(&p[l->pac]);
	d->q = (int16_t)get_u16(&p[l->q]);
	d->iac = get_u16(&p[l->iac]);
	d->pf = (int16_t)get_u16(&p[l->pf]);
	d->temp = (int16_t)get_u16(&p[l->temp]);
	d->evt = get_u16(&p[l->evt]);
}

static void decode_dc(const uint8_t *p, struct hm_dc *dc, int udc, int idc,
		      int pdc, int yt, int yd)
{
	dc->udc = get_u16(&p[udc]);
	dc->idc = get_u16(&p[idc]);
	dc->pdc = get_u16(&p[pdc]);
	dc->yt = get_u32(&p[yt]);
	dc->yd = get_u16(&p[yd]);
}

int hm_decode(const uint8_t *p, int len, struct hm_data *d)
{
	static const struct ac_layout ac1 = { 14, 16, 18, 20, 22, 24, 26, 28 };
	static const struct ac_layout ac2 = { 26, 28, 30, 32, 34, 36, 38, 40 };
	static const struct ac_layout ac4 = { 46, 48, 50, 52, 54, 56, 58, 60 };

	memset(d, 0, sizeof(*d));

	switch (len) {
	case 30:	/* HM-300/350/400 */
		d->n_dc = 1;
		decode_dc(p, &d->dc[0], 2, 4, 6, 8, 12);
		decode_ac(p, &ac1, d);
		return 0;
	case 42:	/* HM-600/700/800 */
		d->n_dc = 2;
		decode_dc(p, &d->dc[0], 2, 4, 6, 14, 22);
		decode_dc(p, &d->dc[1], 8, 10, 12, 18, 24);
		decode_ac(p, &ac2, d);
		return 0;
	case 62:	/* HM-1200/1500: two inputs share one voltage */
		d->n_dc = 4;
		decode_dc(p, &d->dc[0], 2, 4, 8, 12, 20);
		decode_dc(p, &d->dc[1], 2, 6, 10, 16, 22);
		decode_dc(p, &d->dc[2], 24, 26, 30, 34, 42);
		decode_dc(p, &d->dc[3], 24, 28, 32, 38, 44);
		decode_ac(p, &ac4, d);
		return 0;
	default:
		return -1;
	}
}
