/*
 * Persistent configuration, see hmcfg.h.
 */

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/printk.h>
#include <string.h>
#include <errno.h>

#include "hmcfg.h"

#define KEY_SERIAL	"hm/serial"

K_SEM_DEFINE(hmcfg_changed, 0, 1);

static K_MUTEX_DEFINE(lock);
static char serial[HMCFG_SERIAL_LEN + 1];
static char pending[HMCFG_SERIAL_LEN + 1];
static bool have_pending;

/* Serial number prefixes of HM inverters (HMS/HMT use another radio) */
static const char *const hm_prefixes[] = {
	"1121",	/* HM-300/350/400 */
	"1141",	/* HM-600/700/800 */
	"1161",	/* HM-1000/1200/1500 */
};

static int settings_set(const char *name, size_t len, settings_read_cb read_cb,
			void *cb_arg)
{
	char buf[HMCFG_SERIAL_LEN];
	ssize_t n;

	if (strcmp(name, "serial") != 0) {
		return -ENOENT;
	}
	if (len != HMCFG_SERIAL_LEN) {
		return -EINVAL;
	}
	n = read_cb(cb_arg, buf, sizeof(buf));
	if (n != HMCFG_SERIAL_LEN) {
		return -EIO;
	}
	memcpy(serial, buf, HMCFG_SERIAL_LEN);
	serial[HMCFG_SERIAL_LEN] = '\0';
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(hm, "hm", NULL, settings_set, NULL, NULL);

int hmcfg_init(void)
{
	int err;

	err = settings_subsys_init();
	if (err) {
		return err;
	}
	return settings_load_subtree("hm");
}

bool hmcfg_serial(char *buf)
{
	k_mutex_lock(&lock, K_FOREVER);
	strcpy(buf, serial);
	k_mutex_unlock(&lock);
	return buf[0] != '\0';
}

static bool is_hm_serial(const char *s)
{
	for (size_t i = 0; i < ARRAY_SIZE(hm_prefixes); i++) {
		if (strncmp(s, hm_prefixes[i], 4) == 0) {
			return true;
		}
	}
	return false;
}

int hmcfg_set_serial(const char *s, size_t len)
{
	if (len != HMCFG_SERIAL_LEN) {
		return -EINVAL;
	}
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9') {
			return -EINVAL;
		}
	}
	if (!is_hm_serial(s)) {
		return -ENOTSUP;
	}

	k_mutex_lock(&lock, K_FOREVER);
	memcpy(pending, s, HMCFG_SERIAL_LEN);
	pending[HMCFG_SERIAL_LEN] = '\0';
	have_pending = true;
	k_mutex_unlock(&lock);

	k_sem_give(&hmcfg_changed);
	return 0;
}

bool hmcfg_apply_pending(void)
{
	bool changed;
	int err;

	k_mutex_lock(&lock, K_FOREVER);
	changed = have_pending && strcmp(pending, serial) != 0;
	if (changed) {
		strcpy(serial, pending);
	}
	have_pending = false;
	k_mutex_unlock(&lock);

	if (!changed) {
		return false;
	}
	err = settings_save_one(KEY_SERIAL, serial, HMCFG_SERIAL_LEN);
	if (err) {
		printk("config: saving failed (%d)\n", err);
	}
	return true;
}

bool hmcfg_serial_writable(void)
{
	bool unset;

	k_mutex_lock(&lock, K_FOREVER);
	unset = serial[0] == '\0' && !have_pending;
	k_mutex_unlock(&lock);

	return unset || hmcfg_write_window() > 0;
}

uint32_t hmcfg_write_window(void)
{
	int64_t up = k_uptime_get() / 1000;

	return up < HMCFG_WRITE_WINDOW_S ? (uint32_t)(HMCFG_WRITE_WINDOW_S - up) : 0;
}
