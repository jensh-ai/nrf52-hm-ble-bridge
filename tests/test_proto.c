/*
 * Host test for src/hm_proto.c with invented example data (the same as in
 * docs/protocol.md). Run with: scripts/build.sh test
 *
 *   cc -Wall -Wextra -Isrc tests/test_proto.c src/hm_proto.c -o test_proto
 *   ./test_proto [-v]     (-v prints the example packets)
 */

#include <stdio.h>
#include <string.h>
#include "hm_proto.h"

static int failures;
static int verbose;

#define CHECK(cond) do { \
	if (!(cond)) { \
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void dump(const char *tag, const uint8_t *p, size_t len)
{
	if (!verbose) {
		return;
	}
	printf("%s", tag);
	for (size_t i = 0; i < len; i++) {
		printf(" %02X", p[i]);
	}
	printf("\n");
}

static void put16(uint8_t *p, unsigned v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, unsigned long v)
{
	put16(p, (unsigned)(v >> 16));
	put16(p + 2, (unsigned)v);
}

/* Invented HM-2ch payload (42 bytes), see docs/protocol.md */
static int example_payload(uint8_t *p)
{
	memset(p, 0, 44);
	put16(&p[0], 0x0001);
	put16(&p[2], 312);	/* DC1 31.2 V */
	put16(&p[4], 512);	/* 5.12 A */
	put16(&p[6], 1597);	/* 159.7 W */
	put16(&p[8], 305);	/* DC2 30.5 V */
	put16(&p[10], 498);	/* 4.98 A */
	put16(&p[12], 1519);	/* 151.9 W */
	put32(&p[14], 123456);	/* DC1 total 123.456 kWh */
	put32(&p[18], 120001);	/* DC2 total 120.001 kWh */
	put16(&p[22], 845);	/* DC1 today 845 Wh */
	put16(&p[24], 812);	/* DC2 today 812 Wh */
	put16(&p[26], 2318);	/* 231.8 V */
	put16(&p[28], 4998);	/* 49.98 Hz */
	put16(&p[30], 2954);	/* 295.4 W */
	put16(&p[32], 0);	/* 0.0 var */
	put16(&p[34], 128);	/* 1.28 A */
	put16(&p[36], 1000);	/* PF 1.000 */
	put16(&p[38], (unsigned)(uint16_t)-35);	/* -3.5 degC */
	put16(&p[40], 7);	/* events */
	put16(&p[42], hm_crc16(p, 42));
	return 44;
}

/* Split a payload into response frames of up to 16 data bytes */
static int make_frames(const uint8_t *payload, int len, const uint8_t inv[4],
		       uint8_t frames[][HM_MAX_PACKET], uint8_t *flen)
{
	int n = (len + 15) / 16;

	for (int i = 0; i < n; i++) {
		int chunk = len - i * 16 < 16 ? len - i * 16 : 16;
		uint8_t *f = frames[i];

		f[0] = HM_RESP_INFO;
		memcpy(&f[1], inv, 4);
		memcpy(&f[5], inv, 4);
		f[9] = (uint8_t)((i + 1) | (i == n - 1 ? HM_LAST_FRAME : 0));
		memcpy(&f[10], &payload[i * 16], (size_t)chunk);
		f[10 + chunk] = hm_crc8(f, (size_t)(10 + chunk));
		flen[i] = (uint8_t)(11 + chunk);
	}
	return n;
}

int main(int argc, char **argv)
{
	uint8_t inv[4], dtu[4] = { 0x83, 0xAB, 0xCD, 0xEF };
	uint8_t pkt[HM_MAX_PACKET], payload[64], out[HM_MAX_PAYLOAD];
	uint8_t frames[4][HM_MAX_PACKET], flen[4];
	struct hm_frames fr;
	struct hm_data d;
	size_t len;
	int n, plen;

	verbose = argc > 1 && strcmp(argv[1], "-v") == 0;

	/* CRCs: known values */
	CHECK(hm_crc16((const uint8_t *)"123456789", 9) == 0x4B37);	/* MODBUS */
	CHECK(hm_crc8((const uint8_t *)"123456789", 9) == 0x31);

	hm_serial_to_id("114112345678", inv);
	CHECK(memcmp(inv, "\x12\x34\x56\x78", 4) == 0);

	len = hm_build_request(pkt, inv, dtu, 0x6B21D519);
	CHECK(len == 27);
	CHECK(pkt[0] == 0x15 && pkt[9] == 0x80 && pkt[10] == 0x0B);
	CHECK(hm_crc8(pkt, 26) == pkt[26]);
	dump("request:", pkt, len);

	len = hm_build_resend(pkt, inv, dtu, 2);
	CHECK(len == 11 && pkt[9] == 0x82);
	dump("resend 2:", pkt, len);

	plen = example_payload(payload);
	n = make_frames(payload, plen, inv, frames, flen);
	CHECK(n == 3);

	/* frames arrive out of order, frame 2 twice */
	hm_frames_reset(&fr);
	CHECK(hm_frames_add(&fr, frames[2], flen[2], inv) == 3);
	CHECK(!hm_frames_complete(&fr));
	CHECK(hm_frames_missing(&fr) == 1);
	CHECK(hm_frames_add(&fr, frames[1], flen[1], inv) == 2);
	CHECK(hm_frames_add(&fr, frames[1], flen[1], inv) == 2);
	CHECK(hm_frames_add(&fr, frames[0], flen[0], inv) == 1);
	CHECK(hm_frames_complete(&fr));
	for (int i = 0; i < n; i++) {
		char tag[16];

		snprintf(tag, sizeof(tag), "frame %d:", i + 1);
		dump(tag, frames[i], flen[i]);
	}

	/* corrupted and foreign packets are ignored */
	frames[0][12] ^= 1;
	CHECK(hm_frames_add(&fr, frames[0], flen[0], inv) == 0);
	frames[0][12] ^= 1;
	CHECK(hm_frames_add(&fr, frames[0], flen[0], dtu) == 0);

	n = hm_frames_assemble(&fr, out, sizeof(out));
	CHECK(n == 42);
	CHECK(hm_decode(out, n, &d) == 0);
	CHECK(d.n_dc == 2);
	CHECK(d.dc[0].udc == 312 && d.dc[0].idc == 512 && d.dc[0].pdc == 1597);
	CHECK(d.dc[0].yt == 123456 && d.dc[0].yd == 845);
	CHECK(d.dc[1].udc == 305 && d.dc[1].idc == 498 && d.dc[1].pdc == 1519);
	CHECK(d.dc[1].yt == 120001 && d.dc[1].yd == 812);
	CHECK(d.uac == 2318 && d.freq == 4998 && d.pac == 2954 && d.q == 0);
	CHECK(d.iac == 128 && d.pf == 1000 && d.temp == -35 && d.evt == 7);

	/* CRC-16 error */
	fr.data[1][0] ^= 1;
	CHECK(hm_frames_assemble(&fr, out, sizeof(out)) == -2);

	/* unknown payload length */
	CHECK(hm_decode(out, 40, &d) == -1);

	printf("%s\n", failures ? "FAILED" : "all tests passed");
	return failures != 0;
}
