/*
 * Reboot into the Adafruit nRF52 UF2 bootloader, see bootloader.h.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/drivers/uart/cdc_acm.h>
#include <soc.h>

#include "bootloader.h"

#define TOUCH_BAUD	1200
#define UF2_MAGIC	0x57	/* Adafruit nRF52 bootloader: start in UF2 mode */
/* Adafruit nRF52840 bootloader double-reset detection (as used by ESPHome) */
#define DBL_RESET_MEM	((volatile uint32_t *)0x20007F7CUL)
#define DBL_RESET_MAGIC	0x5A1AD5UL

static const struct device *const cdc = DEVICE_DT_GET_ONE(zephyr_cdc_acm_uart);

/*
 * The bootloader checks GPREGRET after a soft reset (0x57 UF2); the
 * double-reset marker in RAM is a second way in, also understood by older
 * versions.
 */
static void reboot_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	*DBL_RESET_MEM = DBL_RESET_MAGIC;
	NRF_POWER->GPREGRET = UF2_MAGIC;
	sys_reboot(SYS_REBOOT_COLD);
}

static K_WORK_DELAYABLE_DEFINE(reboot_work, reboot_work_fn);

void bootloader_enter(void)
{
	/* let the host finish its USB or Bluetooth requests first */
	k_work_schedule(&reboot_work, K_MSEC(300));
}

static void dte_rate_cb(const struct device *dev, uint32_t rate)
{
	ARG_UNUSED(dev);
	if (rate == TOUCH_BAUD) {
		bootloader_enter();
	}
}

void bootloader_init(void)
{
	cdc_acm_dte_rate_callback_set(cdc, dte_rate_cb);
}
