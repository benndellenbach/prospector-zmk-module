/*
 * What ZMK Studio cannot change: which action a combo has, whether it is on, and what the knob does on
 * each layer, one action per way it turns. Tandem sets them in the same Studio session as the keys, as
 * key positions no keyboard has, so Save, discard and "back to the firmware's keys" cover them too.
 *
 *   layer L, position 0x400 | sensor << 1 | way    turning on layer L; way 0 is the first binding
 *   layer 0, position 0x800 | combo                the combo's action; &none switches it off
 *
 * The keymap file stays the default: setting that again removes the change. The app reads what there is
 * and what is set with tandem_edit_more_page(), see there.
 */
#include <zephyr/init.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/behavior_queue.h>
#include <zmk/combos.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>
#include <zmk/sensors.h>
#include <zmk/virtual_key_position.h>

#include "edit_more.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define EM_TURN 0x400
#define EM_COMBO 0x800

/* An action as it is saved. */
struct em_action {
	uint16_t id;
	uint32_t p1, p2;
} __packed;

/* A change to the keymap file. The action's id stays 0 while there is none. */
struct em_slot {
	struct em_action a;
	bool dirty; /* not saved yet */
};

static struct zmk_behavior_binding to_binding(const struct em_action *a)
{
	return (struct zmk_behavior_binding){
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
		.local_id = a->id,
#endif
		.behavior_dev = zmk_behavior_find_behavior_name_from_local_id(a->id),
		.param1 = a->p1,
		.param2 = a->p2,
	};
}

static struct em_action to_action(const struct zmk_behavior_binding *b)
{
	uint16_t id = b->behavior_dev ? zmk_behavior_get_local_id(b->behavior_dev) : 0;

	return (struct em_action){.id = id == UINT16_MAX ? 0 : id, .p1 = b->param1, .p2 = b->param2};
}

static bool same(const struct em_action *a, const struct em_action *b)
{
	return a->id == b->id && a->p1 == b->p1 && a->p2 == b->p2;
}

static bool is_action(const struct zmk_behavior_binding *b, const char *name)
{
	return b->behavior_dev && strcmp(b->behavior_dev, name) == 0;
}

/* ---- combos --------------------------------------------------------------------------------------- */

#define EM_COMBOS ZMK_COMBOS_LEN

#if EM_COMBOS > 0

#define EM_COMBO_NODE DT_INST(0, zmk_combos)
#define EM_KEYS(n) uint8_t _CONCAT(k_, n)[DT_PROP_LEN(n, key_positions)];
#define EM_MAX_KEYS sizeof(union { DT_FOREACH_CHILD(EM_COMBO_NODE, EM_KEYS) })
#define EM_BIT(n, prop, i) BIT(DT_PROP_BY_IDX(n, prop, i))

struct em_combo {
	uint16_t keys[EM_MAX_KEYS];
	uint8_t count;
	uint32_t layers;
	struct zmk_behavior_binding stock;
};

/* In the order of combo.c: fewest keys first. */
#define EM_ONE(n, len)                                                                             \
	COND_CODE_1(IS_EQ(DT_PROP_LEN(n, key_positions), len),                                     \
		    ({.keys = DT_PROP(n, key_positions),                                           \
		      .count = DT_PROP_LEN(n, key_positions),                                      \
		      .layers = COND_CODE_1(DT_NODE_HAS_PROP(n, layers),                           \
					    (DT_FOREACH_PROP_ELEM_SEP(n, layers, EM_BIT, (|))),    \
					    (0)),                                                  \
		      .stock = ZMK_KEYMAP_EXTRACT_BINDING(0, n)}, ),                               \
		    ())
#define EM_LEN(len, _) DT_FOREACH_CHILD_VARGS(EM_COMBO_NODE, EM_ONE, len)

static const struct em_combo combos[] = {LISTIFY(20, EM_LEN, (), 0)};
BUILD_ASSERT(ARRAY_SIZE(combos) == EM_COMBOS, "not every combo is known");

static struct em_slot combo_slots[EM_COMBOS];
/* What each combo pressed, so letting go matches it when it was changed meanwhile. */
static struct zmk_behavior_binding combo_down[EM_COMBOS];

/* combo.c's own table: which combos each key belongs to. */
#define EM_WORDS DIV_ROUND_UP(EM_COMBOS, 32)
extern uint32_t combo_lookup[ZMK_KEYMAP_LEN][EM_WORDS];

static struct zmk_behavior_binding combo_now(int i)
{
	if (combo_slots[i].a.id) {
		struct zmk_behavior_binding b = to_binding(&combo_slots[i].a);

		if (b.behavior_dev) {
			return b;
		}
	}
	return combos[i].stock;
}

/* A combo that is off leaves the table, so its keys are plain keys without any wait. */
static void combo_table(int i)
{
	struct zmk_behavior_binding b = combo_now(i);
	bool off = combo_slots[i].a.id && is_action(&b, "none");

	for (int k = 0; k < combos[i].count; k++) {
		mem_addr_t row = (mem_addr_t)&combo_lookup[combos[i].keys[k]];

		if (off) {
			sys_bitfield_clear_bit(row, i);
		} else {
			sys_bitfield_set_bit(row, i);
		}
	}
}

int tandem_combo_invoke(const struct zmk_behavior_binding *stock,
			struct zmk_behavior_binding_event event, bool pressed)
{
	int i = (int)event.position - ZMK_VIRTUAL_KEY_POSITION_COMBO(0);

	if (i < 0 || i >= EM_COMBOS) {
		return zmk_behavior_invoke_binding(stock, event, pressed);
	}
	if (pressed) {
		combo_down[i] = combo_now(i);
	}
	return zmk_behavior_invoke_binding(&combo_down[i], event, pressed);
}

/* A combo is saved under its keys and layers, not its number: another combo in the file moves those. */
static uint32_t combo_hash(int i)
{
	uint32_t h = crc32_ieee((const uint8_t *)combos[i].keys, combos[i].count * sizeof(uint16_t));

	return crc32_ieee_update(h, (const uint8_t *)&combos[i].layers, sizeof(uint32_t));
}
#endif /* EM_COMBOS */

/* ---- turning -------------------------------------------------------------------------------------- */

#if ZMK_KEYMAP_HAS_SENSORS

#include <behaviors/behavior_sensor_rotate_common.h>

#define EM_SENSOR(idx, layer)                                                                      \
	{                                                                                          \
		.behavior_dev = DEVICE_DT_NAME(DT_PHANDLE_BY_IDX(layer, sensor_bindings, idx)),    \
		.param1 = COND_CODE_0(DT_PHA_HAS_CELL_AT_IDX(layer, sensor_bindings, idx, param1), \
				      (0), (DT_PHA_BY_IDX(layer, sensor_bindings, idx, param1))),  \
		.param2 = COND_CODE_0(DT_PHA_HAS_CELL_AT_IDX(layer, sensor_bindings, idx, param2), \
				      (0), (DT_PHA_BY_IDX(layer, sensor_bindings, idx, param2))),  \
	}
#define EM_LAYER(n)                                                                                \
	COND_CODE_1(DT_NODE_HAS_PROP(n, sensor_bindings),                                          \
		    ({LISTIFY(DT_PROP_LEN(n, sensor_bindings), EM_SENSOR, (, ), n)}), ({}))

static const struct zmk_behavior_binding turns[ZMK_KEYMAP_LAYERS_LEN][ZMK_KEYMAP_SENSORS_LEN] = {
	DT_FOREACH_CHILD_SEP(DT_INST(0, zmk_keymap), EM_LAYER, (, ))};

static struct em_slot turn_slots[ZMK_KEYMAP_LAYERS_LEN][ZMK_KEYMAP_SENSORS_LEN][2];
static int16_t left_over[ZMK_KEYMAP_LAYERS_LEN][ZMK_KEYMAP_SENSORS_LEN]; /* degrees */
static int8_t steps[ZMK_KEYMAP_LAYERS_LEN][ZMK_KEYMAP_SENSORS_LEN];

/* ZMK's own "tap-ms" for a turn, and long enough for a pointer or wheel to move. */
#define EM_TAP_MS 5
#define EM_AXIS_TAP_MS 100

#define EM_AXIS_NAME(n) DEVICE_DT_NAME(n),
/* A wheel moves in steps, so a click of the knob gives whole ones at once, however fast it is turned:
 * 1 for a value up to 14, 2 up to 24 and so on. ZMK moves it for as long as a key is held, which for a
 * knob comes late and now and then not at all. */
struct em_wheel {
	const char *name;
	uint16_t x, y;
};
#define EM_WHEEL(n) {DEVICE_DT_NAME(n), DT_PROP(n, x_input_code), DT_PROP(n, y_input_code)},
static const struct em_wheel wheels[] = {
	DT_FOREACH_STATUS_OKAY(zmk_behavior_input_two_axis, EM_WHEEL){NULL}};

static int whole_steps(int16_t v, int n)
{
	return v ? (v > 0 ? 1 : -1) * MAX(1, (abs(v) + 5) / 10) * n : 0;
}

static bool wheel_steps(const struct zmk_behavior_binding *b, int n)
{
#if IS_ENABLED(CONFIG_INPUT) /* A keyboard without mouse keys has no wheel. */
	for (const struct em_wheel *w = wheels; w->name; w++) {
		if (!is_action(b, w->name) || w->x != INPUT_REL_HWHEEL || w->y != INPUT_REL_WHEEL) {
			continue;
		}
		const struct device *dev = zmk_behavior_get_binding(b->behavior_dev);
		int x = whole_steps((int16_t)(b->param1 >> 16), n);
		int y = whole_steps((int16_t)b->param1, n);

		if (x) {
			input_report_rel(dev, w->x, x, !y, K_NO_WAIT);
		}
		if (y) {
			input_report_rel(dev, w->y, y, true, K_NO_WAIT);
		}
		return true;
	}
#endif
	return false;
}

static const char *const axis_names[] = {
	DT_FOREACH_STATUS_OKAY(zmk_behavior_input_two_axis, EM_AXIS_NAME) NULL};

static int tap_ms(const struct zmk_behavior_binding *b)
{
	for (int i = 0; axis_names[i]; i++) {
		if (is_action(b, axis_names[i])) {
			return EM_AXIS_TAP_MS;
		}
	}
	return EM_TAP_MS;
}

/* What the keymap file has for turning this way; an empty one when it has none or it cannot be told. */
static struct zmk_behavior_binding turn_stock(int layer, int sensor, int way)
{
	const struct zmk_behavior_binding *s = &turns[layer][sensor];
	const struct device *dev = s->behavior_dev ? zmk_behavior_get_binding(s->behavior_dev) : NULL;

	if (!dev || ((const struct behavior_driver_api *)dev->api)->sensor_binding_process !=
			    zmk_behavior_sensor_rotate_common_process) {
		return (struct zmk_behavior_binding){0};
	}
	const struct behavior_sensor_rotate_config *cfg = dev->config;
	struct zmk_behavior_binding b = way ? cfg->ccw_binding : cfg->cw_binding;

	if (cfg->override_params) {
		b.param1 = way ? s->param2 : s->param1;
	}
	return b;
}

/* keymap.c passes over a layer without anything for the knob; one that got something counts too. */
const struct device *tandem_turn_device(const char *name)
{
	static const struct device nothing;

	return name ? zmk_behavior_get_binding(name) : &nothing;
}

int tandem_turn_accept(struct zmk_behavior_binding *stock, struct zmk_behavior_binding_event event,
		       const struct zmk_sensor_config *config, size_t size,
		       const struct zmk_sensor_channel_data *data)
{
	int sensor = ZMK_SENSOR_POSITION_FROM_VIRTUAL_KEY_POSITION(event.position);
	struct sensor_value v = data[0].value;
	int n;

	/* The same count as ZMK's own sensor behaviors. */
	if (v.val1 == 0) {
		n = v.val2;
	} else {
		int per = 360 / config->triggers_per_rotation;
		int sum = left_over[event.layer][sensor] + v.val1;

		n = sum / per;
		left_over[event.layer][sensor] = sum % per;
	}
	steps[event.layer][sensor] = CLAMP(n, INT8_MIN, INT8_MAX);

	return stock->behavior_dev
		       ? behavior_sensor_keymap_binding_accept_data(stock, event, config, size, data)
		       : 0;
}

int tandem_turn_process(struct zmk_behavior_binding *stock, struct zmk_behavior_binding_event event,
			enum behavior_sensor_binding_process_mode mode)
{
	int sensor = ZMK_SENSOR_POSITION_FROM_VIRTUAL_KEY_POSITION(event.position);
	int n = steps[event.layer][sensor];
	const struct em_slot *slot = &turn_slots[event.layer][sensor][n < 0];
	struct zmk_behavior_binding b = {0};

	steps[event.layer][sensor] = 0;
	if (n && slot->a.id) {
		b = to_binding(&slot->a);
	}
	if (n && !slot->a.id) {
		/* The keymap file's own wheel gets whole steps too. */
		struct zmk_behavior_binding own = turn_stock(event.layer, sensor, n < 0);

		for (const struct em_wheel *w = wheels; own.behavior_dev && w->name; w++) {
			if (is_action(&own, w->name) && w->x == INPUT_REL_HWHEEL &&
			    w->y == INPUT_REL_WHEEL) {
				b = own;
			}
		}
	}
	if (!b.behavior_dev) {
		return stock->behavior_dev ? behavior_sensor_keymap_binding_process(stock, event, mode)
					   : ZMK_BEHAVIOR_TRANSPARENT;
	}
	if (stock->behavior_dev) {
		behavior_sensor_keymap_binding_process(
			stock, event, BEHAVIOR_SENSOR_BINDING_PROCESS_MODE_DISCARD);
	}
	if (mode != BEHAVIOR_SENSOR_BINDING_PROCESS_MODE_TRIGGER || is_action(&b, "transparent")) {
		return ZMK_BEHAVIOR_TRANSPARENT;
	}
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
	event.source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL;
#endif
	if (wheel_steps(&b, abs(n))) {
		return ZMK_BEHAVIOR_OPAQUE;
	}
	for (int i = 0; i < abs(n); i++) {
		zmk_behavior_queue_add(&event, b, true, tap_ms(&b));
		zmk_behavior_queue_add(&event, b, false, 0);
	}
	return ZMK_BEHAVIOR_OPAQUE;
}
#endif /* ZMK_KEYMAP_HAS_SENSORS */

/* ---- setting and saving --------------------------------------------------------------------------- */

/* Every slot in turn, for what is the same for both kinds. NULL after the last one. */
static struct em_slot *slot_at(int n, char *name, size_t size)
{
#if ZMK_KEYMAP_HAS_SENSORS
	int all = ZMK_KEYMAP_LAYERS_LEN * ZMK_KEYMAP_SENSORS_LEN * 2;

	if (n < all) {
		int layer = n / (ZMK_KEYMAP_SENSORS_LEN * 2);
		int turn = n % (ZMK_KEYMAP_SENSORS_LEN * 2);

		snprintf(name, size, "tdmx/t%d/%d", layer, turn);
		return &turn_slots[layer][turn / 2][turn % 2];
	}
	n -= all;
#endif
#if EM_COMBOS > 0
	if (n < EM_COMBOS) {
		snprintf(name, size, "tdmx/c%08x", (unsigned int)combo_hash(n));
		return &combo_slots[n];
	}
#endif
	return NULL;
}

#define EM_NAME 20

static void tables(void)
{
#if EM_COMBOS > 0
	for (int i = 0; i < EM_COMBOS; i++) {
		combo_table(i);
	}
#endif
}

static int put(struct em_slot *slot, struct zmk_behavior_binding binding,
	       struct zmk_behavior_binding stock)
{
	struct em_action a = to_action(&binding);
	struct em_action s = to_action(&stock);

	if (!a.id) {
		return -EINVAL;
	}
	if (same(&a, &s) || (!s.id && is_action(&binding, "transparent"))) {
		a = (struct em_action){0};
	}
	if (!same(&a, &slot->a)) {
		slot->a = a;
		slot->dirty = true;
	}
	return 0;
}

int __real_zmk_keymap_set_layer_binding_at_idx(zmk_keymap_layer_id_t layer, uint16_t position,
					       struct zmk_behavior_binding binding);
int __wrap_zmk_keymap_set_layer_binding_at_idx(zmk_keymap_layer_id_t layer, uint16_t position,
					       struct zmk_behavior_binding binding)
{
	int at = position & 0x3FF;

	switch (position & ~0x3FF) {
#if ZMK_KEYMAP_HAS_SENSORS
	case EM_TURN:
		if (layer >= ZMK_KEYMAP_LAYERS_LEN || at >= ZMK_KEYMAP_SENSORS_LEN * 2) {
			return -EINVAL;
		}
		return put(&turn_slots[layer][at / 2][at % 2], binding, turn_stock(layer, at / 2, at % 2));
#endif
#if EM_COMBOS > 0
	case EM_COMBO: {
		if (at >= EM_COMBOS) {
			return -EINVAL;
		}
		int ret = put(&combo_slots[at], binding, combos[at].stock);

		combo_table(at);
		return ret;
	}
#endif
	case 0:
		return __real_zmk_keymap_set_layer_binding_at_idx(layer, position, binding);
	default:
		return -EINVAL;
	}
}

/*
 * ZMK only takes actions live that describe their values. The wheel and the pointer do not, so nothing
 * could give them back once replaced. Take those as well: any value is a speed to them.
 */
int __real_zmk_behavior_validate_binding(const struct zmk_behavior_binding *binding);
int __wrap_zmk_behavior_validate_binding(const struct zmk_behavior_binding *binding)
{
	int ret = __real_zmk_behavior_validate_binding(binding);

	if (ret < 0) {
		struct behavior_parameter_metadata m = {0};
		const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);

		if (dev && behavior_get_parameter_metadata(dev, &m) == -ENODEV) {
			return 0;
		}
	}
	return ret;
}

int __real_zmk_keymap_check_unsaved_changes(void);
int __wrap_zmk_keymap_check_unsaved_changes(void)
{
	char name[EM_NAME];
	struct em_slot *s;

	for (int n = 0; (s = slot_at(n, name, sizeof(name))) != NULL; n++) {
		if (s->dirty) {
			return 1;
		}
	}
	return __real_zmk_keymap_check_unsaved_changes();
}

int __real_zmk_keymap_save_changes(void);
int __wrap_zmk_keymap_save_changes(void)
{
	char name[EM_NAME];
	struct em_slot *s;
	int ret = __real_zmk_keymap_save_changes();

	for (int n = 0; ret >= 0 && (s = slot_at(n, name, sizeof(name))) != NULL; n++) {
		if (s->dirty) {
			int err = s->a.id ? settings_save_one(name, &s->a, sizeof(s->a))
					  : settings_delete(name);

			if (err < 0) {
				return err;
			}
			s->dirty = false;
		}
	}
	return ret;
}

static void forget(bool saved_too)
{
	char name[EM_NAME];
	struct em_slot *s;

	for (int n = 0; (s = slot_at(n, name, sizeof(name))) != NULL; n++) {
		/* A dirty one may cover a saved one. */
		if (saved_too && (s->a.id || s->dirty)) {
			settings_delete(name);
		}
		*s = (struct em_slot){0};
	}
}

int __real_zmk_keymap_discard_changes(void);
int __wrap_zmk_keymap_discard_changes(void)
{
	forget(false);
	settings_load_subtree("tdmx");
	tables();
	return __real_zmk_keymap_discard_changes();
}

int __real_zmk_keymap_reset_settings(void);
int __wrap_zmk_keymap_reset_settings(void)
{
	forget(true);
	tables();
	return __real_zmk_keymap_reset_settings();
}

static int em_set(const char *name, size_t len, settings_read_cb read_cb, void *arg)
{
	char at[EM_NAME];
	struct em_slot *s;
	struct em_action a;

	if (len != sizeof(a) || read_cb(arg, &a, sizeof(a)) != sizeof(a)) {
		return -EINVAL;
	}
	for (int n = 0; (s = slot_at(n, at, sizeof(at))) != NULL; n++) {
		if (strcmp(at + strlen("tdmx/"), name) == 0) {
			s->a = a;
			s->dirty = false;
			return 0;
		}
	}
	/* Of a combo or layer this firmware no longer has. */
	return 0;
}

static void ready_cb(struct k_work *work) { tables(); }
static K_WORK_DEFINE(ready_work, ready_cb);

/* By now every action has its number. From the queue: key presses are handled there too. */
static int em_commit(void)
{
	k_work_submit(&ready_work);
	return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(tandem_edit_more, "tdmx", NULL, em_set, em_commit, NULL);

/* ---- telling the app ------------------------------------------------------------------------------ */

/*
 * What there is, in pages of at most [size] bytes. A page: u8 format (1), u8 number of pages, then
 * whole records. An action is u16 id, u32, u32; id 0 is none.
 *   turn:  u8 1, u8 layer, u8 sensor << 1 | way, action now, action in the keymap file
 *   combo: u8 2, u8 number, u32 layers (a bit each, 0 is all), u8 keys, that many u8 positions,
 *          action now, action in the keymap file
 */
#define EM_FORMAT 1
#define EM_ACTION 10

static uint8_t *add_action(uint8_t *p, const struct zmk_behavior_binding *b)
{
	struct em_action a = to_action(b);

	sys_put_le16(a.id, p);
	sys_put_le32(a.p1, p + 2);
	sys_put_le32(a.p2, p + 6);
	return p + EM_ACTION;
}

struct em_pages {
	uint8_t *out;
	size_t size, used;
	int page, want;
	size_t got;
};

static void add_record(struct em_pages *w, const uint8_t *rec, size_t len)
{
	if (w->used + len > w->size) {
		w->page++;
		w->used = 2;
	}
	if (w->page == w->want) {
		memcpy(w->out + w->used, rec, len);
		w->got = w->used + len;
	}
	w->used += len;
}

size_t tandem_edit_more_page(int page, uint8_t *out, size_t size)
{
	struct em_pages w = {.out = out, .size = size, .used = 2, .want = page, .got = 2};

#if ZMK_KEYMAP_HAS_SENSORS
	for (int l = 0; l < ZMK_KEYMAP_LAYERS_LEN; l++) {
		for (int t = 0; t < ZMK_KEYMAP_SENSORS_LEN * 2; t++) {
			uint8_t rec[3 + 2 * EM_ACTION] = {1, l, t};
			struct zmk_behavior_binding stock = turn_stock(l, t / 2, t % 2);
			const struct em_slot *s = &turn_slots[l][t / 2][t % 2];
			struct zmk_behavior_binding now = s->a.id ? to_binding(&s->a) : stock;

			add_action(add_action(rec + 3, &now), &stock);
			add_record(&w, rec, sizeof(rec));
		}
	}
#endif
#if EM_COMBOS > 0
	for (int i = 0; i < EM_COMBOS; i++) {
		uint8_t rec[7 + EM_MAX_KEYS + 2 * EM_ACTION] = {2, i};
		uint8_t *p = rec + 7;
		struct zmk_behavior_binding now = combo_now(i);

		sys_put_le32(combos[i].layers, rec + 2);
		rec[6] = combos[i].count;
		for (int k = 0; k < combos[i].count; k++) {
			*p++ = combos[i].keys[k];
		}
		p = add_action(add_action(p, &now), &combos[i].stock);
		add_record(&w, rec, p - rec);
	}
#endif
	out[0] = EM_FORMAT;
	out[1] = w.page + 1;
	return w.got;
}
