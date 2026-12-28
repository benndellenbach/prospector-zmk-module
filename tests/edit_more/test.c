/*
 * Combos and knob turns changed the way a Studio session changes them, on ZMK's own code.
 * tests/edit_more/run.sh builds this for the computer and runs it twice: the second start has to find
 * what the first one saved.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/input/input.h>
#include <zephyr/settings/settings.h>

#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/events/sensor_event.h>
#include <zmk/keymap.h>

size_t tandem_edit_more_page(int page, uint8_t *out, size_t size);

static char seen[200];
static int bad;

static void see(const char *what)
{
	strncat(seen, what, sizeof(seen) - strlen(seen) - 1);
}

static int listener(const zmk_event_t *eh)
{
	const struct zmk_keycode_state_changed *ev = as_zmk_keycode_state_changed(eh);

	if (ev && ev->state) {
		char c = ev->keycode < 0x1E ? 'a' + ev->keycode - 4
			 : ev->keycode < 0x28 ? '0' + (ev->keycode - 0x1D) % 10 : '!';
		see((char[]){c, 0});
	}
	return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(edit_more_test, listener);
ZMK_SUBSCRIPTION(edit_more_test, zmk_keycode_state_changed);

static void wheel_cb(struct input_event *ev, void *user)
{
	for (int i = 0; ev->code == INPUT_REL_WHEEL && i < abs(ev->value); i++) {
		see(ev->value > 0 ? "^" : "v");
	}
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(wheel)), wheel_cb, NULL);

static void expect(const char *name, const char *want)
{
	bool ok = strcmp(seen, want) == 0;

	printf("%s %s: \"%s\"%s%s\n", ok ? "ok  " : "FAIL", name, seen, ok ? "" : " wanted ", ok ? "" : want);
	bad += !ok;
	seen[0] = 0;
}

static void is(const char *name, int got, int want)
{
	printf("%s %s: %d\n", got == want ? "ok  " : "FAIL", name, got);
	bad += got != want;
}

static void key(int position, bool down)
{
	raise_zmk_position_state_changed((struct zmk_position_state_changed){
		.position = position, .state = down, .timestamp = k_uptime_get()});
	k_msleep(5);
}

static void press(const char *keys)
{
	for (const char *k = keys; *k; k++) {
		key(*k - '0', true);
	}
	k_msleep(80);
	for (const char *k = keys; *k; k++) {
		key(*k - '0', false);
	}
	k_msleep(20);
}

static void turn(int degrees)
{
	raise_zmk_sensor_event((struct zmk_sensor_event){
		.channel_data_size = 1, .channel_data = {{.value = {.val1 = degrees}}},
		.timestamp = k_uptime_get(), .sensor_index = 0});
	k_msleep(400);
}

static int set(int layer, int position, const char *what, uint32_t p1, uint32_t p2)
{
	struct zmk_behavior_binding b = {.behavior_dev = what, .param1 = p1, .param2 = p2};
	int ret = zmk_behavior_validate_binding(&b);

	return ret < 0 ? ret : zmk_keymap_set_layer_binding_at_idx(layer, position, b);
}

#define KEY(c) (0x70000 | (4 + (c) - 'a'))
#define TURN(way) (0x400 | (way))
#define COMBO(i) (0x800 | (i))
/* Fewest keys first: esc, two, three. */
#define ESC COMBO(0)
#define TWO COMBO(1)
#define THREE COMBO(2)
#define WHEEL_UP 12

static void pages(const char *name)
{
	uint8_t p[240];
	int n = 1;

	for (int i = 0; i < n; i++) {
		size_t len = tandem_edit_more_page(i, p, sizeof(p));

		n = p[1];
		printf("PAGE %s ", name);
		for (size_t b = 0; b < len; b++) {
			printf("%02x", p[b]);
		}
		printf("\n");
	}
}

static void stock(void)
{
	press("01"); expect("esc combo", "!");
	press("23"); expect("two combo", "2");
	press("012"); expect("three combo", "3");
	turn(18); expect("turn right", "x");
	turn(-18); expect("turn left", "y");
	zmk_keymap_layer_activate(1, false);
	turn(18); expect("a layer without a knob action", "x");
	zmk_keymap_layer_deactivate(1, false);
	zmk_keymap_layer_activate(2, false);
	turn(18); expect("wheel", "v");
	turn(72); expect("wheel, four clicks at once", "vvvv");
	for (int i = 0; i < 10; i++) {
		raise_zmk_sensor_event((struct zmk_sensor_event){
			.channel_data_size = 1, .channel_data = {{.value = {.val1 = 18}}},
			.timestamp = k_uptime_get(), .sensor_index = 0});
		k_msleep(12);
	}
	expect("wheel, ten fast clicks, all there at once", "vvvvvvvvvv");
	k_msleep(300); expect("and none after", "");
	turn(-18); expect("wheel back", "^");
	zmk_keymap_layer_deactivate(2, false);
}

static void changed(void)
{
	press("01"); expect("off: plain keys", "ab");
	press("23"); expect("two is q", "q");
	press("012"); expect("three stays", "3");
	turn(18); expect("right is q", "q");
	turn(-36); expect("left stays, two steps", "yy");
	zmk_keymap_layer_activate(1, false);
	turn(18); expect("layer 1 right falls through", "q");
	turn(-18); expect("layer 1 left is the wheel", "^");
	zmk_keymap_layer_deactivate(1, false);
	zmk_keymap_layer_activate(2, false);
	turn(18); expect("layer 2 right is w", "w");
	turn(-18); expect("layer 2 left stays the wheel", "^");
	zmk_keymap_layer_deactivate(2, false);
}

static void change(void)
{
	is("off", set(0, ESC, "none", 0, 0), 0);
	is("two", set(0, TWO, "tap_kp", KEY('q'), 0), 0);
	is("right", set(0, TURN(0), "key_press", KEY('q'), 0), 0);
	is("layer 1 left", set(1, TURN(1), "wheel", WHEEL_UP, 0), 0);
	is("layer 2 right", set(2, TURN(0), "key_press", KEY('w'), 0), 0);
}

static void run(void *a, void *b, void *c)
{
	k_msleep(100);
	bool second = getenv("SECOND") != NULL;

	if (second) {
		printf("second start\n");
		changed();
		is("nothing to save", zmk_keymap_check_unsaved_changes(), 0);
		is("back to the firmware's", zmk_keymap_reset_settings(), 0);
		is("nothing to save", zmk_keymap_check_unsaved_changes(), 0);
		stock();
		is("discard", zmk_keymap_discard_changes() >= 0, 1);
		stock();
		goto end;
	}
	stock();
	pages("stock");
	is("nothing to save", zmk_keymap_check_unsaved_changes(), 0);
	change();
	is("to save", zmk_keymap_check_unsaved_changes(), 1);
	changed();
	pages("changed");
	is("discard", zmk_keymap_discard_changes() >= 0, 1);
	is("nothing to save", zmk_keymap_check_unsaved_changes(), 0);
	stock();
	change();
	is("save", zmk_keymap_save_changes() >= 0, 1);
	is("nothing to save", zmk_keymap_check_unsaved_changes(), 0);
	/* Changed while it is held: what was pressed is let go. */
	key(2, true); key(3, true); k_msleep(50);
	set(0, TWO, "key_press", KEY('w'), 0);
	key(2, false); key(3, false); k_msleep(50);
	press("23"); expect("changed while held", "qw");
	is("back by hand", set(0, TWO, "key_press", 0x7001F, 0), 0);
	press("23"); expect("the file's own again", "2");
	is("put back to what is saved", set(0, TWO, "tap_kp", KEY('q'), 0), 0);
	is("faster wheel", set(0, TURN(0), "wheel", 30, 0), 0);
	turn(18); expect("three steps", "^^^");
	is("right", set(0, TURN(0), "key_press", KEY('q'), 0), 0);
	is("same layer", set(1, TURN(0), "transparent", 0, 0), 0);
	is("save", zmk_keymap_save_changes() >= 0, 1);
	/* What cannot be. */
	is("no such combo", set(0, COMBO(3), "none", 0, 0), -EINVAL);
	is("no such layer", set(9, TURN(0), "none", 0, 0), -EINVAL);
	is("no such way", set(0, TURN(2), "none", 0, 0), -EINVAL);
	is("no such key", set(0, 4, "none", 0, 0), -EINVAL);
	is("no such action", set(0, ESC, "nothing_here", 0, 0) < 0, 1);
	is("values are still checked", set(0, ESC, "none", 5, 0) < 0, 1);
	is("a key still works", set(0, 0, "key_press", KEY('m'), 0), 0);
	press("0"); expect("key", "m");
	zmk_keymap_discard_changes();
	press("0"); expect("key", "a");
	changed();
end:
	printf("%s\n", bad ? "FAILED" : "ALL OK");
	fflush(stdout);
	exit(bad != 0);
}
K_THREAD_DEFINE(edit_more_test_thread, 16384, run, NULL, NULL, NULL, 5, 0, 0);
