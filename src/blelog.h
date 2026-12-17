/*
 * Copy of the console output for Bluetooth: a printk hook keeps the last
 * BLELOG_SIZE characters in a ring buffer, ble.c sends them as notifications.
 */

#ifndef BLELOG_H
#define BLELOG_H

#include <stddef.h>
#include <stdint.h>

#define BLELOG_SIZE	4096	/* power of two */

/* Chain into printk (call after the console driver has installed its hook) */
void blelog_init(void);

/* Total number of characters written so far */
uint32_t blelog_head(void);

/*
 * Copy up to max characters starting at position *pos and advance *pos.
 * Characters already overwritten are skipped. Returns the count copied.
 */
size_t blelog_copy(uint32_t *pos, uint8_t *dst, size_t max);

#endif /* BLELOG_H */
