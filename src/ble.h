/*
 * Bluetooth LE GATT service with the inverter data, see docs/protocol.md.
 */

#ifndef BLE_H
#define BLE_H

#include <stdint.h>
#include "hm_proto.h"

/* State byte of the data characteristic */
enum ble_state {
	BLE_STATE_NO_DATA = 0,	/* no response since boot */
	BLE_STATE_OK = 1,	/* last poll answered */
	BLE_STATE_STALE = 2,	/* last poll failed, values are older */
	BLE_STATE_NO_SERIAL = 3,	/* no inverter serial number configured */
};

int ble_init(void);

/*
 * Free the radio for a moment: if no client is connected, stop advertising
 * and return true; then the radio is unused until ble_radio_resume().
 * Returns false while connected (use a link layer time slot instead).
 */
bool ble_radio_pause(void);
void ble_radio_resume(void);

/* Publish a new data set (or only a new state with d == NULL) */
void ble_update(enum ble_state state, const struct hm_data *d, int8_t rssi);

#endif /* BLE_H */
