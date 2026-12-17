/*
 * Commands on the USB console:
 *
 *   serial               show the inverter serial number
 *   serial <12 digits>   set and save the inverter serial number
 *   bootloader           reboot into the UF2 bootloader
 *   help
 */

#ifndef CONSOLE_H
#define CONSOLE_H

void console_init(void);

#endif /* CONSOLE_H */
