/* The simulator keeps ZMK's table of action numbers in read-only memory; the keyboard has it in RAM. */
#include <stdint.h>
#include <zephyr/init.h>

int mprotect(void *at, unsigned long size, int what);
extern char _zmk_behavior_local_id_map_list_start[], _zmk_behavior_local_id_map_list_end[];

static int writable(void)
{
	uintptr_t from = (uintptr_t)_zmk_behavior_local_id_map_list_start & ~4095ul;

	return mprotect((void *)from, (uintptr_t)_zmk_behavior_local_id_map_list_end - from, 3);
}
SYS_INIT(writable, PRE_KERNEL_1, 0);

/* The simulated keyboard has no battery. */
uint8_t zmk_battery_state_of_charge(void) { return 50; }
