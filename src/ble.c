/*
 * Bluetooth LE GATT service with the inverter data.
 *
 * Data characteristic (read, notify): the binary record described in
 * docs/protocol.md, little endian. A notification carries only the 4-byte
 * sequence number; the client then reads the characteristic, which works
 * with any ATT MTU (long read).
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <string.h>

#include "ble.h"
#include "hmcfg.h"
#include "bootloader.h"
#include "blelog.h"

#define RECORD_VERSION		1
#define RECORD_HDR_LEN		16
#define RECORD_AC_LEN		16
#define RECORD_DC_LEN		12
#define RECORD_MAX_LEN		(RECORD_HDR_LEN + RECORD_AC_LEN + HM_MAX_DC * RECORD_DC_LEN)

/* Advertising interval 500..600 ms: leaves the radio mostly free */
#define ADV_INT_MIN		800	/* 0.625 ms units */
#define ADV_INT_MAX		960

#define SVC_UUID_VAL	BT_UUID_128_ENCODE(0xcdc20001, 0x500c, 0x4445, 0x9023, 0x0b9e91358410)
#define DATA_UUID_VAL	BT_UUID_128_ENCODE(0xcdc20002, 0x500c, 0x4445, 0x9023, 0x0b9e91358410)
#define CFG_UUID_VAL	BT_UUID_128_ENCODE(0xcdc20003, 0x500c, 0x4445, 0x9023, 0x0b9e91358410)
#define CTRL_UUID_VAL	BT_UUID_128_ENCODE(0xcdc20004, 0x500c, 0x4445, 0x9023, 0x0b9e91358410)
#define LOG_UUID_VAL	BT_UUID_128_ENCODE(0xcdc20005, 0x500c, 0x4445, 0x9023, 0x0b9e91358410)

#define LOG_CHUNK_MAX		244	/* ATT MTU 247 - 3 */
#define LOG_PERIOD_MS		200	/* check for new console output */
#define LOG_BUSY_MS		20	/* more output pending */

#define CFG_RECORD_VERSION	1
#define CFG_RECORD_LEN		32
#define CFG_FLAG_SERIAL		BIT(0)
#define CFG_FLAG_WRITABLE	BIT(1)
#define FW_VERSION_LEN		16

#define CTRL_BOOTLOADER		0x01	/* reboot into the UF2 bootloader */

static struct bt_uuid_128 svc_uuid = BT_UUID_INIT_128(SVC_UUID_VAL);
static struct bt_uuid_128 data_uuid = BT_UUID_INIT_128(DATA_UUID_VAL);
static struct bt_uuid_128 cfg_uuid = BT_UUID_INIT_128(CFG_UUID_VAL);
static struct bt_uuid_128 ctrl_uuid = BT_UUID_INIT_128(CTRL_UUID_VAL);
static struct bt_uuid_128 log_uuid = BT_UUID_INIT_128(LOG_UUID_VAL);

static struct bt_conn *cur_conn;
static bool log_enabled;
static uint32_t log_pos;

static void log_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(log_work, log_work_fn);

static K_MUTEX_DEFINE(record_lock);
static uint8_t record[RECORD_MAX_LEN];
static uint16_t record_len = RECORD_HDR_LEN;
static uint32_t record_seq;
static uint32_t record_time;

static ssize_t read_data(struct bt_conn *conn, const struct bt_gatt_attr *attr,
			 void *buf, uint16_t len, uint16_t offset)
{
	uint8_t copy[RECORD_MAX_LEN];
	uint16_t n;

	k_mutex_lock(&record_lock, K_FOREVER);
	/* age of the values in seconds, filled in at read time */
	sys_put_le32((uint32_t)(k_uptime_get() / 1000) - record_time, &record[12]);
	n = record_len;
	memcpy(copy, record, n);
	k_mutex_unlock(&record_lock);

	return bt_gatt_attr_read(conn, attr, buf, len, offset, copy, n);
}

/*
 * Configuration record: version, flags, seconds left for writes (LE),
 * serial number (12 ASCII digits or zeros), firmware version (ASCII).
 */
static ssize_t read_cfg(struct bt_conn *conn, const struct bt_gatt_attr *attr,
			void *buf, uint16_t len, uint16_t offset)
{
	uint8_t rec[CFG_RECORD_LEN] = { 0 };
	char serial[HMCFG_SERIAL_LEN + 1];
	uint32_t window = hmcfg_write_window();

	rec[0] = CFG_RECORD_VERSION;
	if (hmcfg_serial(serial)) {
		rec[1] |= CFG_FLAG_SERIAL;
		memcpy(&rec[4], serial, HMCFG_SERIAL_LEN);
	}
	if (hmcfg_serial_writable()) {
		rec[1] |= CFG_FLAG_WRITABLE;
	}
	sys_put_le16((uint16_t)window, &rec[2]);
	memcpy(&rec[16], FW_VERSION, MIN(sizeof(FW_VERSION) - 1, FW_VERSION_LEN));

	return bt_gatt_attr_read(conn, attr, buf, len, offset, rec, sizeof(rec));
}

/* Write: the serial number as 12 ASCII digits */
static ssize_t write_cfg(struct bt_conn *conn, const struct bt_gatt_attr *attr,
			 const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
	ARG_UNUSED(conn);
	ARG_UNUSED(attr);
	ARG_UNUSED(flags);

	if (offset != 0) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (!hmcfg_serial_writable()) {
		return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
	}
	if (hmcfg_set_serial(buf, len) != 0) {
		return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
	}
	return len;
}

/* Control point: one opcode byte */
static ssize_t write_ctrl(struct bt_conn *conn, const struct bt_gatt_attr *attr,
			  const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
	const uint8_t *op = buf;

	ARG_UNUSED(conn);
	ARG_UNUSED(attr);
	ARG_UNUSED(flags);

	if (offset != 0 || len != 1) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}
	if (!hmcfg_write_window()) {
		return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
	}
	if (op[0] != CTRL_BOOTLOADER) {
		return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
	}
	printk("BLE: rebooting into the UF2 bootloader\n");
	bootloader_enter();
	return len;
}

/*
 * Console log: notifications carry the console output as plain text, in
 * chunks of up to ATT MTU - 3 bytes. Subscribing first sends what is still
 * in the ring buffer (up to BLELOG_SIZE characters).
 */
static void log_ccc_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	ARG_UNUSED(attr);

	log_enabled = value == BT_GATT_CCC_NOTIFY;
	if (log_enabled) {
		uint32_t head = blelog_head();

		log_pos = head > BLELOG_SIZE ? head - BLELOG_SIZE : 0;
		k_work_reschedule(&log_work, K_NO_WAIT);
	}
}

static void ccc_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	ARG_UNUSED(attr);
	ARG_UNUSED(value);
}

BT_GATT_SERVICE_DEFINE(hm_svc,
	BT_GATT_PRIMARY_SERVICE(&svc_uuid),
	BT_GATT_CHARACTERISTIC(&data_uuid.uuid,
			       BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
			       BT_GATT_PERM_READ, read_data, NULL, NULL),
	BT_GATT_CCC(ccc_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
	BT_GATT_CHARACTERISTIC(&cfg_uuid.uuid,
			       BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,
			       BT_GATT_PERM_READ | BT_GATT_PERM_WRITE,
			       read_cfg, write_cfg, NULL),
	BT_GATT_CHARACTERISTIC(&ctrl_uuid.uuid, BT_GATT_CHRC_WRITE,
			       BT_GATT_PERM_WRITE, NULL, write_ctrl, NULL),
	BT_GATT_CHARACTERISTIC(&log_uuid.uuid, BT_GATT_CHRC_NOTIFY,
			       BT_GATT_PERM_NONE, NULL, NULL, NULL),
	BT_GATT_CCC(log_ccc_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
);

#define LOG_ATTR	(&hm_svc.attrs[8])

static void log_work_fn(struct k_work *work)
{
	uint8_t chunk[LOG_CHUNK_MAX];
	uint32_t pos = log_pos;
	size_t max;
	size_t n;

	ARG_UNUSED(work);
	if (!log_enabled || !cur_conn) {
		return;
	}

	max = MIN((size_t)bt_gatt_get_mtu(cur_conn) - 3, sizeof(chunk));
	n = blelog_copy(&pos, chunk, max);
	if (n && bt_gatt_notify(cur_conn, LOG_ATTR, chunk, (uint16_t)n) == 0) {
		log_pos = pos;	/* sent; otherwise retry the same chunk later */
	}
	k_work_reschedule(&log_work,
			  K_MSEC(pos != blelog_head() ? LOG_BUSY_MS : LOG_PERIOD_MS));
}

static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, SVC_UUID_VAL),
};

static const struct bt_data sd[] = {
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME,
		sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

static bool adv_paused;

static void count_conn(struct bt_conn *conn, void *data)
{
	ARG_UNUSED(conn);
	(*(int *)data)++;
}

static void adv_start(struct k_work *work);

bool ble_radio_pause(void)
{
	int conns = 0;

	if (cur_conn) {
		return false;
	}
	if (bt_le_adv_stop() != 0) {
		return false;
	}
	adv_paused = true;

	/* a connection may have been set up just before advertising stopped */
	bt_conn_foreach(BT_CONN_TYPE_LE, count_conn, &conns);
	if (conns) {
		ble_radio_resume();
		return false;
	}
	return true;
}

void ble_radio_resume(void)
{
	if (adv_paused) {
		adv_paused = false;
		adv_start(NULL);
	}
}

static void adv_start(struct k_work *work)
{
	static const struct bt_le_adv_param param =
		BT_LE_ADV_PARAM_INIT(BT_LE_ADV_OPT_CONN, ADV_INT_MIN, ADV_INT_MAX, NULL);
	int err;

	ARG_UNUSED(work);
	if (adv_paused) {
		return;	/* ble_radio_resume() restarts it */
	}
	err = bt_le_adv_start(&param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
	if (err && err != -EALREADY) {
		printk("BLE: advertising failed (%d)\n", err);
	}
}

static K_WORK_DEFINE(adv_work, adv_start);

static void connected(struct bt_conn *conn, uint8_t err)
{
	if (err) {
		printk("BLE: connection failed (0x%02x)\n", err);
		return;
	}
	if (!cur_conn) {
		cur_conn = bt_conn_ref(conn);
	}
	printk("BLE: connected\n");
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	if (cur_conn == conn) {
		bt_conn_unref(cur_conn);
		cur_conn = NULL;
	}
	log_enabled = false;
	printk("BLE: disconnected (0x%02x)\n", reason);
}

/* The connection object is free again: advertise for the next client */
static void recycled(void)
{
	k_work_submit(&adv_work);
}

BT_CONN_CB_DEFINE(conn_cb) = {
	.connected = connected,
	.disconnected = disconnected,
	.recycled = recycled,
};

static void put_record(enum ble_state state, const struct hm_data *d, int8_t rssi)
{
	uint8_t *p = record;

	p[0] = RECORD_VERSION;
	p[2] = (uint8_t)state;
	sys_put_le32(record_seq, &p[4]);
	if (!d) {
		return;
	}

	p[1] = d->n_dc;
	p[3] = (uint8_t)rssi;
	record_time = (uint32_t)(k_uptime_get() / 1000);
	sys_put_le32(record_time, &p[8]);

	p = &record[RECORD_HDR_LEN];
	sys_put_le16(d->uac, &p[0]);
	sys_put_le16(d->iac, &p[2]);
	sys_put_le16(d->pac, &p[4]);
	sys_put_le16((uint16_t)d->q, &p[6]);
	sys_put_le16(d->freq, &p[8]);
	sys_put_le16((uint16_t)d->pf, &p[10]);
	sys_put_le16((uint16_t)d->temp, &p[12]);
	sys_put_le16(d->evt, &p[14]);

	for (int i = 0; i < d->n_dc; i++) {
		p = &record[RECORD_HDR_LEN + RECORD_AC_LEN + i * RECORD_DC_LEN];
		sys_put_le16(d->dc[i].udc, &p[0]);
		sys_put_le16(d->dc[i].idc, &p[2]);
		sys_put_le16(d->dc[i].pdc, &p[4]);
		sys_put_le16(d->dc[i].yd, &p[6]);
		sys_put_le32(d->dc[i].yt, &p[8]);
	}
	record_len = RECORD_HDR_LEN + RECORD_AC_LEN + d->n_dc * RECORD_DC_LEN;
}

void ble_update(enum ble_state state, const struct hm_data *d, int8_t rssi)
{
	uint8_t seq[4];

	k_mutex_lock(&record_lock, K_FOREVER);
	record_seq++;
	put_record(state, d, rssi);
	sys_put_le32(record_seq, seq);
	k_mutex_unlock(&record_lock);

	/* -ENOTCONN etc. are fine: nobody subscribed */
	(void)bt_gatt_notify(NULL, &hm_svc.attrs[1], seq, sizeof(seq));
}

int ble_init(void)
{
	int err;

	k_mutex_lock(&record_lock, K_FOREVER);
	put_record(BLE_STATE_NO_DATA, NULL, 0);
	k_mutex_unlock(&record_lock);

	err = bt_enable(NULL);
	if (err) {
		return err;
	}
	adv_start(NULL);
	return 0;
}
