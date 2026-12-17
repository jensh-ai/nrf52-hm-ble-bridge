/*
 * Commands on the USB console, see console.h. The USB CDC ACM port is
 * polled by a low priority thread; output goes through printk().
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/printk.h>
#include <string.h>
#include <errno.h>

#include "console.h"
#include "hmcfg.h"
#include "bootloader.h"

#define LINE_MAX	40
#define POLL_MS		20
#define STACK_SIZE	1024
#define PRIORITY	10

static const struct device *const cdc = DEVICE_DT_GET_ONE(zephyr_cdc_acm_uart);

static void cmd_serial(const char *arg)
{
	char serial[HMCFG_SERIAL_LEN + 1];
	int err;

	if (*arg == '\0') {
		printk("serial: %s\n", hmcfg_serial(serial) ? serial : "(not set)");
		return;
	}
	err = hmcfg_set_serial(arg, strlen(arg));
	if (err == -ENOTSUP) {
		printk("serial: not an HM inverter (1121, 1141 or 1161...)\n");
	} else if (err) {
		printk("serial: 12 digits expected\n");
	} else {
		printk("serial: %s, saved with the next poll\n", arg);
	}
}

static void execute(char *line)
{
	char *arg = strchr(line, ' ');

	if (arg) {
		*arg++ = '\0';
		while (*arg == ' ') {
			arg++;
		}
	} else {
		arg = "";
	}

	if (strcmp(line, "serial") == 0) {
		cmd_serial(arg);
	} else if (strcmp(line, "bootloader") == 0) {
		printk("rebooting into the UF2 bootloader\n");
		bootloader_enter();
	} else if (strcmp(line, "help") == 0) {
		printk("commands: serial [<12 digits>], bootloader, help\n");
	} else if (line[0] != '\0') {
		printk("unknown command, try: help\n");
	}
}

static void console_thread(void *p1, void *p2, void *p3)
{
	char line[LINE_MAX];
	size_t len = 0;
	unsigned char c;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	while (1) {
		if (uart_poll_in(cdc, &c) != 0) {
			k_msleep(POLL_MS);
			continue;
		}
		if (c == '\r' || c == '\n') {
			if (len) {
				printk("\n");
				line[len] = '\0';
				execute(line);
				len = 0;
			}
		} else if ((c == '\b' || c == 0x7F) && len) {
			len--;
			printk("\b \b");
		} else if (c >= ' ' && c < 0x7F && len < LINE_MAX - 1) {
			line[len++] = (char)c;
			printk("%c", c);
		}
	}
}

K_THREAD_STACK_DEFINE(console_stack, STACK_SIZE);
static struct k_thread console_tid;

void console_init(void)
{
	k_thread_create(&console_tid, console_stack, K_THREAD_STACK_SIZEOF(console_stack),
			console_thread, NULL, NULL, NULL, PRIORITY, 0, K_NO_WAIT);
}
