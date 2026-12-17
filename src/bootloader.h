/*
 * Reboot into the Adafruit nRF52 UF2 bootloader: on a 1200 baud touch of
 * the USB port or on request (Bluetooth control point, console command).
 */

#ifndef BOOTLOADER_H
#define BOOTLOADER_H

void bootloader_init(void);

/* Reboot into the UF2 bootloader after a short delay (returns at once) */
void bootloader_enter(void);

#endif /* BOOTLOADER_H */
