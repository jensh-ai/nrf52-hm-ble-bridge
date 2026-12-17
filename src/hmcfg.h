/*
 * Persistent configuration: the inverter serial number, stored in flash
 * (Zephyr settings on the storage partition, kept across firmware updates).
 *
 * Changes from Bluetooth or the USB console only become pending here; the
 * polling thread applies and saves them between two radio exchanges, because
 * flash writes and the radio slots use the same link layer mechanism.
 */

#ifndef HMCFG_H
#define HMCFG_H

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>

#define HMCFG_SERIAL_LEN	12
#define HMCFG_WRITE_WINDOW_S	300	/* writes over BLE allowed after boot */

/* Signalled when a new serial number is pending */
extern struct k_sem hmcfg_changed;

int hmcfg_init(void);

/* Current serial number (empty string if none), buf >= 13 bytes */
bool hmcfg_serial(char *buf);

/*
 * Check a serial number (12 digits of a supported HM model) and make it
 * pending. Returns 0, -EINVAL (malformed) or -ENOTSUP (not an HM inverter).
 */
int hmcfg_set_serial(const char *serial, size_t len);

/* Apply and save a pending serial number; true if it changed */
bool hmcfg_apply_pending(void);

/* Seconds left in which BLE writes are accepted, 0 if closed */
uint32_t hmcfg_write_window(void);

/*
 * Whether BLE may set the serial number: always as long as none is
 * configured (first setup needs no reset), otherwise only in the write window.
 */
bool hmcfg_serial_writable(void);

#endif /* HMCFG_H */
