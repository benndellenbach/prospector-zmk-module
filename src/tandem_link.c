/*
 * What the part that runs the keyboard and its halves tell each other, besides keys.
 *
 * Lights. In ZMK every part counts its own idle time and keeps its own on or off, so the halves drift
 * apart: one sleeps, misses a command, or wakes with an old state. Here the central decides. One idle
 * time for the whole keyboard, and the whole light state is sent on every change of idle and whenever a
 * half connects. A half that has been without a link for a while goes dark. Turn ZMK's own
 * CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_IDLE and _USB off on every part.
 *
 * Cable. A half says whether it has power on its USB port.
 *
 * Both go over ZMK's own split link, without changes to ZMK: a behavior command with a name only this
 * file knows (an older half ignores it), and two key positions no keyboard has. A half only sends those
 * after the central has greeted it, so an older central never sees them.
 */
#include <zephyr/bluetooth/conn.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <string.h>

#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/split/transport/types.h>

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
#include <zmk/rgb_underglow.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

/* At most 8 letters: that is all the link carries. */
#define TL_NAME "tdmlink"
/* First past every real key: this half has been greeted, and it has power on its USB port. */
#define TL_KNOWN_POSITION 120
#define TL_CABLE_POSITION 121

/* param1: bit 0 lights on, bit 1 lights are part of this, bits 8 to 15 effect. param2: colour. */
#define TL_ON BIT(0)
#define TL_LIGHTS BIT(1)
#define TL_EFFECT(p) (((p) >> 8) & 0xFF)

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)

#include <zmk/activity.h>
#include <zmk/events/activity_state_changed.h>
#include <zmk/split/central.h>
#include <zmk/split/transport/central.h>
#include <zmk/status_advertisement.h>

/* ---- cable ---- */

static uint8_t cables;  /* bit per half: power on its USB port */
static uint8_t greeted; /* bit per half: it is connected and tells about its cable */

uint8_t tandem_link_cables(void) { return cables; }
uint8_t tandem_link_cables_known(void) { return greeted; }

int __real_zmk_split_transport_central_peripheral_event_handler(
	const struct zmk_split_transport_central *transport, uint8_t source,
	struct zmk_split_transport_peripheral_event ev);

int __wrap_zmk_split_transport_central_peripheral_event_handler(
	const struct zmk_split_transport_central *transport, uint8_t source,
	struct zmk_split_transport_peripheral_event ev)
{
	if (ev.type == ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_KEY_POSITION_EVENT &&
	    ev.data.key_position_event.position >= TL_KNOWN_POSITION) {
		/* ZMK releases them by itself when the half goes. */
		if (source < 8) {
			if (ev.data.key_position_event.position == TL_CABLE_POSITION) {
				WRITE_BIT(cables, source, ev.data.key_position_event.pressed);
			} else {
				WRITE_BIT(greeted, source, ev.data.key_position_event.pressed);
			}
#if IS_ENABLED(CONFIG_ZMK_STATUS_ADVERTISEMENT)
			zmk_status_advertisement_update();
#endif
		}
		return 0;
	}
	return __real_zmk_split_transport_central_peripheral_event_handler(transport, source, ev);
}

/* ---- lights ---- */

static void send_state(void)
{
	struct zmk_behavior_binding binding = {.behavior_dev = TL_NAME};
	struct zmk_behavior_binding_event event = {.timestamp = k_uptime_get()};

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
	struct zmk_led_hsb c = zmk_rgb_underglow_calc_hue(0);
	bool on = false;

	if (zmk_rgb_underglow_get_state(&on) == 0) {
		binding.param1 = TL_LIGHTS | (on ? TL_ON : 0) | (zmk_rgb_underglow_calc_effect(0) << 8);
		binding.param2 = (c.h << 16) | (c.s << 8) | c.b;
	}
#endif
	for (int i = 0; i < CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS; i++) {
		zmk_split_central_invoke_behavior(i, &binding, event, true);
	}
}

/* After a half connects ZMK still looks up what it offers, so say it a few times. */
static const uint16_t again_ms[] = {1500, 3000, 6000};
static uint8_t again;
static void hello_work_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(hello_work, hello_work_cb);

static void hello_work_cb(struct k_work *work)
{
	send_state();
	if (++again < ARRAY_SIZE(again_ms)) {
		k_work_reschedule(&hello_work, K_MSEC(again_ms[again]));
	}
}

static void hello(void)
{
	again = 0;
	k_work_reschedule(&hello_work, K_MSEC(again_ms[0]));
}

static void link_security_changed(struct bt_conn *conn, bt_security_t level,
				  enum bt_security_err err)
{
	struct bt_conn_info info;

	if (!err && bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_CENTRAL) {
		hello();
	}
}

BT_CONN_CB_DEFINE(tandem_link_conn) = {
	.security_changed = link_security_changed,
};

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
/* Off because nobody typed, not because someone switched them off. */
static bool resting;
/* What the user chose, kept over a restart: ZMK saves "off" while the keyboard rests. */
static uint8_t chosen = 0xFF;

static void choose_work_cb(struct k_work *work)
{
	settings_save_one("tandem/lights", &chosen, sizeof(chosen));
}
static K_WORK_DELAYABLE_DEFINE(choose_work, choose_work_cb);

static void choose(bool on)
{
	resting = false;
	if (chosen != on) {
		chosen = on;
		k_work_reschedule(&choose_work, K_MSEC(CONFIG_ZMK_SETTINGS_SAVE_DEBOUNCE));
	}
}

int __real_zmk_rgb_underglow_on(void);
int __real_zmk_rgb_underglow_off(void);

/* The light keys come in here. */
int __wrap_zmk_rgb_underglow_on(void)
{
	choose(true);
	return __real_zmk_rgb_underglow_on();
}

int __wrap_zmk_rgb_underglow_off(void)
{
	choose(false);
	return __real_zmk_rgb_underglow_off();
}

static void rest_work_cb(struct k_work *work)
{
	bool on = false;
	bool active = zmk_activity_get_state() == ZMK_ACTIVITY_ACTIVE;

	if (zmk_rgb_underglow_get_state(&on)) {
		return;
	}
	if (!active && on) {
		resting = true;
		__real_zmk_rgb_underglow_off();
	} else if (active && resting) {
		resting = false;
		__real_zmk_rgb_underglow_on();
	} else {
		return;
	}
	send_state();
}
static K_WORK_DEFINE(rest_work, rest_work_cb);

static int link_listener(const zmk_event_t *eh)
{
	/* From the queue: a light key that wakes the keyboard is done with first. */
	k_work_submit(&rest_work);
	return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(tandem_link, link_listener);
ZMK_SUBSCRIPTION(tandem_link, zmk_activity_state_changed);

static int link_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *arg)
{
	if (settings_name_steq(name, "lights", NULL) && len == sizeof(chosen)) {
		return MIN(read_cb(arg, &chosen, sizeof(chosen)), 0);
	}
	return -ENOENT;
}

static void restore_work_cb(struct k_work *work)
{
	bool on = false;

	if (chosen > 1 || zmk_rgb_underglow_get_state(&on) || on == chosen) {
		return;
	}
	if (chosen) {
		__real_zmk_rgb_underglow_on();
	} else {
		__real_zmk_rgb_underglow_off();
	}
	send_state();
}
static K_WORK_DELAYABLE_DEFINE(restore_work, restore_work_cb);

static int link_settings_commit(void)
{
	k_work_reschedule(&restore_work, K_MSEC(500));
	return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(tandem_link, "tandem", NULL, link_settings_set, link_settings_commit,
			       NULL);
#endif /* CONFIG_ZMK_RGB_UNDERGLOW */

#else /* a half */

#include <hal/nrf_power.h>
#include <zmk/events/split_peripheral_status_changed.h>
#include <zmk/split/peripheral.h>
#include <zmk/split/transport/peripheral.h>

#define TL_POLL K_SECONDS(2)
#define TL_DARK K_SECONDS(8)

static bool greeted; /* this central knows the two positions */
static bool cable_now;

static void say(uint8_t position, bool on)
{
	struct zmk_split_transport_peripheral_event ev = {
		.type = ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_KEY_POSITION_EVENT,
		.data = {.key_position_event = {.position = position, .pressed = on}}};

	zmk_split_peripheral_report_event(&ev);
}

static void cable_work_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(cable_work, cable_work_cb);

static void cable_work_cb(struct k_work *work)
{
	bool on = nrf_power_usbregstatus_vbusdet_get(NRF_POWER);

	if (!greeted) {
		return;
	}
	if (on != cable_now) {
		cable_now = on;
		say(TL_CABLE_POSITION, on);
	}
	k_work_reschedule(&cable_work, TL_POLL);
}

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
static void lights(uint32_t p1, uint32_t p2)
{
	struct zmk_led_hsb c = {.h = p2 >> 16, .s = (p2 >> 8) & 0xFF, .b = p2 & 0xFF};
	bool on = false;

	if (!(p1 & TL_LIGHTS) || zmk_rgb_underglow_get_state(&on)) {
		return;
	}
	zmk_rgb_underglow_set_hsb(c);
	if (zmk_rgb_underglow_calc_effect(0) != TL_EFFECT(p1)) {
		zmk_rgb_underglow_select_effect(TL_EFFECT(p1));
	}
	if (on != !!(p1 & TL_ON)) {
		if (on) {
			zmk_rgb_underglow_off();
		} else {
			zmk_rgb_underglow_on();
		}
	}
}

static void dark_work_cb(struct k_work *work)
{
	bool on = false;

	if (!zmk_split_bt_peripheral_is_connected() && zmk_rgb_underglow_get_state(&on) == 0 && on) {
		zmk_rgb_underglow_off();
	}
}
static K_WORK_DELAYABLE_DEFINE(dark_work, dark_work_cb);
#endif

int __real_zmk_split_transport_peripheral_command_handler(
	const struct zmk_split_transport_peripheral *transport,
	struct zmk_split_transport_central_command cmd);

int __wrap_zmk_split_transport_peripheral_command_handler(
	const struct zmk_split_transport_peripheral *transport,
	struct zmk_split_transport_central_command cmd)
{
	if (cmd.type != ZMK_SPLIT_TRANSPORT_CENTRAL_CMD_TYPE_INVOKE_BEHAVIOR ||
	    strncmp(cmd.data.invoke_behavior.behavior_dev, TL_NAME,
		    sizeof(cmd.data.invoke_behavior.behavior_dev))) {
		return __real_zmk_split_transport_peripheral_command_handler(transport, cmd);
	}
#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
	lights(cmd.data.invoke_behavior.param1, cmd.data.invoke_behavior.param2);
#endif
	if (!greeted) {
		greeted = true;
		cable_now = nrf_power_usbregstatus_vbusdet_get(NRF_POWER);
		say(TL_CABLE_POSITION, cable_now);
	}
	/* Again with every greeting: the first may come before the central listens. */
	say(TL_KNOWN_POSITION, true);
	k_work_reschedule(&cable_work, TL_POLL);
	return 0;
}

static int link_listener(const zmk_event_t *eh)
{
	const struct zmk_split_peripheral_status_changed *ev =
		as_zmk_split_peripheral_status_changed(eh);

	if (ev && !ev->connected) {
		if (greeted) {
			/* The next central may be an older one: back to unused. */
			say(TL_CABLE_POSITION, false);
			say(TL_KNOWN_POSITION, false);
		}
		greeted = false;
#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
		k_work_reschedule(&dark_work, TL_DARK);
#endif
	}
	return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(tandem_link, link_listener);
ZMK_SUBSCRIPTION(tandem_link, zmk_split_peripheral_status_changed);

static int link_init(void)
{
#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
	k_work_reschedule(&dark_work, TL_DARK);
#endif
	return 0;
}
SYS_INIT(link_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
#endif
