/*
 * ZMK compares the layer order with the saved one, and for spare layers (status "reserved") that were
 * never saved the two differ from the start: the keyboard then always says it has unsaved changes.
 * Nothing can have been changed this early, so write the order down once.
 */
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zmk/keymap.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

static void order_work_cb(struct k_work *work)
{
	if (zmk_keymap_check_unsaved_changes() > 0) {
		LOG_INF("spare layers: saving the layer order once");
		zmk_keymap_save_changes();
	}
}
static K_WORK_DELAYABLE_DEFINE(order_work, order_work_cb);

static int layers_init(void)
{
	k_work_reschedule(&order_work, K_SECONDS(1));
	return 0;
}
SYS_INIT(layers_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
