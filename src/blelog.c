/*
 * Copy of the console output for Bluetooth, see blelog.h.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk-hooks.h>
#include <zephyr/sys/util.h>

#include "blelog.h"

BUILD_ASSERT(IS_POWER_OF_TWO(BLELOG_SIZE), "BLELOG_SIZE must be a power of two");

static uint8_t ring[BLELOG_SIZE];
static uint32_t head;
static struct k_spinlock lock;
static printk_hook_fn_t next_hook;

static int hook(int c)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	ring[head & (BLELOG_SIZE - 1)] = (uint8_t)c;
	head++;
	k_spin_unlock(&lock, key);

	return next_hook ? next_hook(c) : c;
}

void blelog_init(void)
{
	next_hook = __printk_get_hook();
	__printk_hook_install(hook);
}

uint32_t blelog_head(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint32_t h = head;

	k_spin_unlock(&lock, key);
	return h;
}

size_t blelog_copy(uint32_t *pos, uint8_t *dst, size_t max)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	size_t n = 0;

	if (head - *pos > BLELOG_SIZE) {
		*pos = head - BLELOG_SIZE;	/* overwritten meanwhile */
	}
	while (n < max && *pos != head) {
		dst[n++] = ring[*pos & (BLELOG_SIZE - 1)];
		(*pos)++;
	}
	k_spin_unlock(&lock, key);
	return n;
}
