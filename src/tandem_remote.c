/*
 * Tandem remote input, test branch (Dec 9 2026).
 *
 * A small GATT service so the Tandem app on a phone can send key presses and mouse movement
 * through the dongle to whatever host the dongle is on. Idea and message shapes follow NEXUS
 * Remote Input (vaibhav8600-rgb/nexus, MIT); this file is a much smaller rewrite for ZMK main.
 *
 * First test: pair the phone like any host (pick a free profile on the keyboard), connect from
 * the Tandem app, write a key or a mouse move and watch it arrive on the active endpoint.
 * Writes need an encrypted link (BT_GATT_PERM_WRITE_ENCRYPT), so an unpaired phone is refused.
 * Held keys are released when the phone disconnects.
 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <zmk/ble.h>
#include <zmk/behavior.h>
#include <zmk/endpoints.h>
#if IS_ENABLED(CONFIG_ZMK_USB)
#include <zmk/usb.h>
#endif
#include <zmk/events/keycode_state_changed.h>
#include <zmk/hid.h>

#if IS_ENABLED(CONFIG_TANDEM_STUDIO_GUEST)
#include "studio_guest.h"
#endif
#if IS_ENABLED(CONFIG_TANDEM_TWO_SYSTEMS)
#define TANDEM_TWO_SYSTEMS_SELF
#include "two_systems.h"
#endif

LOG_MODULE_REGISTER(tandem_remote, CONFIG_ZMK_LOG_LEVEL);

#define TR_UUID(n) BT_UUID_128_ENCODE(0x7d1e0000 + (n), 0x7a11, 0x4e5b, 0x9c3d, 0x54616e64656d)

static const struct bt_uuid_128 tr_svc = BT_UUID_INIT_128(TR_UUID(1));
static const struct bt_uuid_128 tr_key = BT_UUID_INIT_128(TR_UUID(2));
static const struct bt_uuid_128 tr_mouse = BT_UUID_INIT_128(TR_UUID(3));
static const struct bt_uuid_128 tr_status = BT_UUID_INIT_128(TR_UUID(4));
static const struct bt_uuid_128 tr_command = BT_UUID_INIT_128(TR_UUID(5));
#if IS_ENABLED(CONFIG_TANDEM_EDIT_MORE)
static const struct bt_uuid_128 tr_more = BT_UUID_INIT_128(TR_UUID(6));
#endif

#define TR_MAX_HELD 6
#define TR_VERSION 1

static uint32_t held[TR_MAX_HELD];

/*
 * Mouse output. The write handler only adds movement up; one work item sends it. A busy host
 * link then never holds up the Bluetooth receive thread, and movement that waited goes out as
 * one combined report instead of a backlog of old ones. A new segment starts when the buttons
 * change, so a click or a drag keeps its order.
 */
#define TR_SEGMENTS 8
#define TR_PACE_MS 8
#define TR_QUEUE_POLL_MS 4
#define TR_QUEUE_WAIT_MS 200
#define TR_FAIL_DROP_MS 500

struct tr_segment {
	int32_t dx, dy, wheel;
	uint8_t buttons;
};

static struct tr_segment segs[TR_SEGMENTS];
static uint8_t seg_head, seg_count;
static uint8_t buttons_queued; /* newest button state received */
static uint8_t mouse_buttons_sent; /* button state applied to the HID report; work item only */
static struct k_spinlock seg_lock;

#if IS_ENABLED(CONFIG_ZMK_BLE)
/* ZMK's queue of mouse reports waiting for the host's Bluetooth link (app/src/hog.c). */
extern struct k_msgq zmk_hog_mouse_msgq;
#endif

static void mouse_work_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(mouse_work, mouse_work_cb);

static void mouse_enqueue(uint8_t buttons, int16_t dx, int16_t dy, int8_t wheel)
{
	k_spinlock_key_t key = k_spin_lock(&seg_lock);
	struct tr_segment *s = NULL;

	if (seg_count) {
		s = &segs[(seg_head + seg_count - 1) % TR_SEGMENTS];
		if (s->buttons != buttons && seg_count < TR_SEGMENTS) {
			s = NULL;
		}
	}
	if (!s) {
		s = &segs[(seg_head + seg_count) % TR_SEGMENTS];
		*s = (struct tr_segment){0};
		seg_count++;
	}
	s->buttons = buttons;
	s->dx += dx;
	s->dy += dy;
	s->wheel += wheel;
	buttons_queued = buttons;
	k_spin_unlock(&seg_lock, key);

	/* Does nothing when a send is already scheduled, which keeps the pace. */
	k_work_schedule(&mouse_work, K_NO_WAIT);
}

static void mouse_work_cb(struct k_work *work)
{
	static int64_t waiting_since, failing_since;
	int64_t now = k_uptime_get();

#if IS_ENABLED(CONFIG_ZMK_BLE)
	/* The host has not taken the last report yet: keep adding up instead of queueing more. */
	if (k_msgq_num_used_get(&zmk_hog_mouse_msgq) > 0) {
		if (!waiting_since) {
			waiting_since = now;
		}
		/* Not for ever: a report left behind by a lost host only moves on a new send. */
		if (now - waiting_since < TR_QUEUE_WAIT_MS) {
			k_work_reschedule(&mouse_work, K_MSEC(TR_QUEUE_POLL_MS));
			return;
		}
	}
	waiting_since = 0;
#endif

	k_spinlock_key_t key = k_spin_lock(&seg_lock);

	if (!seg_count) {
		k_spin_unlock(&seg_lock, key);
		return;
	}
	struct tr_segment *s = &segs[seg_head];
	int16_t x = CLAMP(s->dx, -INT16_MAX, INT16_MAX);
	int16_t y = CLAMP(s->dy, -INT16_MAX, INT16_MAX);
	int16_t w = CLAMP(s->wheel, -INT16_MAX, INT16_MAX);
	uint8_t buttons = s->buttons;

	s->dx -= x;
	s->dy -= y;
	s->wheel -= w;
	k_spin_unlock(&seg_lock, key);

	uint8_t changed = buttons ^ mouse_buttons_sent;

	if (changed & buttons) {
		zmk_hid_mouse_buttons_press(changed & buttons);
	}
	if (changed & mouse_buttons_sent) {
		zmk_hid_mouse_buttons_release(changed & mouse_buttons_sent);
	}
	mouse_buttons_sent = buttons;
	zmk_hid_mouse_movement_set(x, y);
	zmk_hid_mouse_scroll_set(0, w);
	int err = zmk_endpoint_send_mouse_report();

	zmk_hid_mouse_movement_set(0, 0);
	zmk_hid_mouse_scroll_set(0, 0);

	bool give_up = false;

	if (err) {
		if (!failing_since) {
			failing_since = now;
		}
		give_up = now - failing_since >= TR_FAIL_DROP_MS;
	} else {
		failing_since = 0;
	}

	key = k_spin_lock(&seg_lock);
	s = &segs[seg_head];
	if (err) {
		/* Not sent: keep the movement. With no host for a while, drop it, not the buttons. */
		s->dx = give_up ? 0 : s->dx + x;
		s->dy = give_up ? 0 : s->dy + y;
		s->wheel = give_up ? 0 : s->wheel + w;
	}
	if ((!err || give_up) && !s->dx && !s->dy && !s->wheel) {
		/* A newer button state may have been merged in when the list was full. */
		if (s->buttons == buttons || give_up) {
			seg_head = (seg_head + 1) % TR_SEGMENTS;
			seg_count--;
		}
	}
	bool more = seg_count > 0;

	k_spin_unlock(&seg_lock, key);
	if (give_up) {
		failing_since = 0;
	}
	if (more) {
		k_work_reschedule(&mouse_work, K_MSEC(TR_PACE_MS));
	}
}

/*
 * The phone's connection, noted when it reads the status or writes. Used to ask for a link with
 * no peripheral latency (the phone sends to us, so skipped check-ins delay it; ZMK's default
 * asks every host for 30), and so that only the phone leaving releases what it holds.
 */
static struct bt_conn *remote_conn;
static struct k_spinlock conn_lock;

static void param_work_cb(struct k_work *work)
{
	k_spinlock_key_t key = k_spin_lock(&conn_lock);
	struct bt_conn *conn = remote_conn ? bt_conn_ref(remote_conn) : NULL;

	k_spin_unlock(&conn_lock, key);
	if (!conn) {
		return;
	}
	/* 7.5 to 15 ms, no latency, 4 s timeout. Sent now, or in place of the default at 5 s. */
	int err = bt_conn_le_param_update(conn, BT_LE_CONN_PARAM(6, 12, 0, 400));

	if (err) {
		LOG_WRN("tandem remote: link parameter request failed (%d)", err);
	}
	bt_conn_unref(conn);
}

static K_WORK_DEFINE(param_work, param_work_cb);

static void claim(struct bt_conn *conn)
{
	k_spinlock_key_t key = k_spin_lock(&conn_lock);
	struct bt_conn *old = remote_conn;

	if (old == conn) {
		k_spin_unlock(&conn_lock, key);
		return;
	}
	remote_conn = bt_conn_ref(conn);
	k_spin_unlock(&conn_lock, key);
	if (old) {
		bt_conn_unref(old);
	}
	k_work_submit(&param_work);
}

static void held_add(uint32_t code)
{
	for (int i = 0; i < TR_MAX_HELD; i++) {
		if (held[i] == code) {
			return;
		}
	}
	for (int i = 0; i < TR_MAX_HELD; i++) {
		if (held[i] == 0) {
			held[i] = code;
			return;
		}
	}
}

static void held_remove(uint32_t code)
{
	for (int i = 0; i < TR_MAX_HELD; i++) {
		if (held[i] == code) {
			held[i] = 0;
		}
	}
}

static void release_all(void)
{
	for (int i = 0; i < TR_MAX_HELD; i++) {
		if (held[i]) {
			raise_zmk_keycode_state_changed_from_encoded(held[i], false, k_uptime_get());
			held[i] = 0;
		}
	}
	if (buttons_queued) {
		mouse_enqueue(0, 0, 0, 0);
	}
}

/* Key: 5 bytes. u32 little-endian encoded keycode (usage page in the high half), u8 state (1 down, 0 up). */
static ssize_t write_key(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			 uint16_t len, uint16_t offset, uint8_t flags)
{
	const uint8_t *b = buf;

	if (offset) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (len != 5) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}
	uint32_t code = sys_get_le32(b);
	bool down = b[4] != 0;

	claim(conn);

	if (code == 0) {
		return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
	}
	if (down) {
		held_add(code);
	} else {
		held_remove(code);
	}
	raise_zmk_keycode_state_changed_from_encoded(code, down, k_uptime_get());
	return len;
}

/* Mouse: 6 bytes. u8 buttons (bit 0 left, 1 right, 2 middle), s16 dx, s16 dy, s8 wheel. */
static ssize_t write_mouse(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			   uint16_t len, uint16_t offset, uint8_t flags)
{
	const uint8_t *b = buf;

	if (offset) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (len != 6) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}
	uint8_t buttons = b[0] & 0x07;
	int16_t dx = (int16_t)sys_get_le16(&b[1]);
	int16_t dy = (int16_t)sys_get_le16(&b[3]);
	int8_t wheel = (int8_t)b[5];
	claim(conn);
	mouse_enqueue(buttons, dx, dy, wheel);
	return len;
}

/*
 * Status: 7 bytes or more, read by the phone while its card is open. u8 version, u8 selected profile,
 * u8 output (0 USB, 1 Bluetooth, 0xFF none), u8 profiles connected (bit per profile),
 * u8 profiles paired (bit per profile), u8 profile count, u8 a computer is on USB. With dual
 * mode the 8th byte is 1 (runs without the dongle) or 2 (runs on the dongle), otherwise 0. The 9th
 * byte lists what this firmware can do, TR_CAN_* below, so the app never has to guess from the
 * version. Apps that read fewer bytes ignore the rest.
 * With two systems per profile (two_systems.c), 5 more: u8 profiles with system A paired, u8 with B paired,
 * u8 with B connected (bit per profile), u8 how pairing a system goes (TANDEM_PAIR_*, the profile in the
 * high half), u8 seconds left for it.
 */
#define TR_CAN_PHONE_SLOT BIT(0) /* the last profile is kept for the phone */
#define TR_CAN_UNPAIR BIT(1)     /* command 5 */
#define TR_CAN_MODE BIT(2)       /* command 4 */
#define TR_CAN_EDIT_KEYS BIT(3)  /* ZMK Studio over Bluetooth, not locked for the phone */
#define TR_CAN_EDIT_MORE BIT(4)  /* combos and the knob too, src/edit_more.c */
#define TR_CAN_EDIT_BESIDE BIT(5) /* command 6: editing leaves the typing where it is */
#define TR_CAN_TWO_SYSTEMS BIT(6) /* commands 7 and 8 */
#define TR_CAN                                                                                     \
	(TR_CAN_UNPAIR | (IS_ENABLED(CONFIG_TANDEM_TWO_SYSTEMS) ? TR_CAN_TWO_SYSTEMS : 0) |        \
	 (IS_ENABLED(CONFIG_TANDEM_STUDIO_GUEST) ? TR_CAN_EDIT_BESIDE : 0) |       \
	 (IS_ENABLED(CONFIG_TANDEM_PHONE_SLOT) ? TR_CAN_PHONE_SLOT : 0) |          \
	 (IS_ENABLED(CONFIG_ZMK_DUAL_MODE) ? TR_CAN_MODE : 0) |                                    \
	 (IS_ENABLED(CONFIG_ZMK_STUDIO_TRANSPORT_BLE) &&                                           \
			  (!IS_ENABLED(CONFIG_ZMK_STUDIO_LOCKING) || IS_ENABLED(CONFIG_TANDEM_STUDIO_GUEST)) \
		  ? TR_CAN_EDIT_KEYS |                                                             \
			    (IS_ENABLED(CONFIG_TANDEM_EDIT_MORE) ? TR_CAN_EDIT_MORE : 0)          \
		  : 0))

static ssize_t read_status(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
			   uint16_t len, uint16_t offset)
{
	enum zmk_transport selected = zmk_endpoint_get_selected().transport;
	uint8_t v[14] = {TR_VERSION,
			(uint8_t)zmk_ble_active_profile_index(),
			selected == ZMK_TRANSPORT_USB ? 0 : selected == ZMK_TRANSPORT_BLE ? 1 : 0xFF,
			0,
			0,
			ZMK_BLE_PROFILE_COUNT,
			0,
			0,
			TR_CAN};

	for (int i = 0; i < ZMK_BLE_PROFILE_COUNT && i < 8; i++) {
		if (zmk_ble_profile_is_connected(i)) {
			v[3] |= BIT(i);
		}
		if (!zmk_ble_profile_is_open(i)) {
			v[4] |= BIT(i);
		}
	}
#if IS_ENABLED(CONFIG_ZMK_USB)
	v[6] = zmk_usb_is_hid_ready() ? 1 : 0;
#endif
#if IS_ENABLED(CONFIG_ZMK_DUAL_MODE)
	v[7] = IS_ENABLED(CONFIG_ZMK_DUAL_MODE_STORE) ? 1 : 2;
#endif

#if IS_ENABLED(CONFIG_TANDEM_TWO_SYSTEMS)
	for (int i = 0; i < ZMK_BLE_PROFILE_COUNT && i < 8; i++) {
		v[9] |= tandem_two_bonded(i, false) ? BIT(i) : 0;
		v[10] |= tandem_two_bonded(i, true) ? BIT(i) : 0;
		v[11] |= tandem_two_connected(i, true) ? BIT(i) : 0;
	}
	tandem_two_state(&v[12], &v[13]);
#endif

	claim(conn);

	return bt_gatt_attr_read(conn, attr, buf, len, offset, v,
				 IS_ENABLED(CONFIG_TANDEM_TWO_SYSTEMS) ? sizeof(v) : 9);
}

/*
 * Command: 2 bytes. u8 what, u8 value. 1 selects Bluetooth profile [value], 2 flips the output
 * between USB and Bluetooth, 3 sets it ([value] 0 USB, 1 Bluetooth). Run from the work queue,
 * after letting go of anything the phone holds.
 */
#define TR_CMD_PROFILE 1
#define TR_CMD_OUTPUT 2
#define TR_CMD_SET_OUTPUT 3
#define TR_CMD_MODE 4 /* 0 switch, 1 run without the dongle, 2 run on the dongle */
#define TR_CMD_UNPAIR 5 /* forget the device in Bluetooth profile [value] */
#define TR_CMD_EDIT 6 /* 1 this phone edits, said again every minute; 0 it is done */
/* Two systems in one profile: [value] is the profile, 0x10 on top for system B. */
#define TR_CMD_PAIR_SYSTEM 7   /* let it pair, for two minutes */
#define TR_CMD_FORGET_SYSTEM 8 /* the other one stays */
#define TR_SECOND 0x10

#if IS_ENABLED(CONFIG_ZMK_DUAL_MODE)
/* Which one is running the keyboard right now. The answer is fixed per firmware image. */
#define TR_MODE_NOW (IS_ENABLED(CONFIG_ZMK_DUAL_MODE_STORE) ? 1 : 2)

/* A moment later, so the answer to the phone's write goes out before the half restarts. */
#define TR_MODE_DELAY_MS 300

static void mode_work_cb(struct k_work *work)
{
	struct zmk_behavior_binding binding = {.behavior_dev = "dualmode"};
	struct zmk_behavior_binding_event event = {.position = 0, .timestamp = k_uptime_get()};
	int err = zmk_behavior_invoke_binding(&binding, event, true);

	if (err < 0) {
		LOG_ERR("tandem remote: mode switch failed (%d)", err);
	}
}

static K_WORK_DELAYABLE_DEFINE(mode_work, mode_work_cb);

static void switch_mode(uint8_t want)
{
	if (want != TR_MODE_NOW) {
		k_work_reschedule(&mode_work, K_MSEC(TR_MODE_DELAY_MS));
	}
}
#endif

static uint8_t command[2];

#if IS_ENABLED(CONFIG_TANDEM_PHONE_SLOT)
void tandem_phone_slot_open(void);
int tandem_phone_slot_index(void);
#endif

/* ZMK only clears the selected profile, so go there and come back. */
static void unpair(uint8_t index)
{
	int now = zmk_ble_active_profile_index();

	zmk_ble_prof_select(index);
	zmk_ble_clear_bonds();
	zmk_ble_prof_select(now);
#if IS_ENABLED(CONFIG_TANDEM_PHONE_SLOT)
	if (index == tandem_phone_slot_index()) {
		tandem_phone_slot_open();
	}
#endif
}

static void command_work_cb(struct k_work *work)
{
	release_all();
	if (command[0] == TR_CMD_PROFILE) {
		zmk_ble_prof_select(command[1]);
	} else if (command[0] == TR_CMD_UNPAIR) {
		unpair(command[1]);
#if IS_ENABLED(CONFIG_TANDEM_TWO_SYSTEMS)
	} else if (command[0] == TR_CMD_PAIR_SYSTEM) {
		tandem_two_ask(command[1] & 0x0F, command[1] & TR_SECOND);
	} else if (command[0] == TR_CMD_FORGET_SYSTEM) {
		if (!tandem_two_forget(command[1] & 0x0F, command[1] & TR_SECOND)) {
			unpair(command[1] & 0x0F); /* the only one: the profile is empty then */
		}
#endif
#if IS_ENABLED(CONFIG_ZMK_DUAL_MODE)
	} else if (command[0] == TR_CMD_MODE) {
		switch_mode(command[1]);
#endif
	} else if (command[0] == TR_CMD_SET_OUTPUT) {
		zmk_endpoint_set_preferred_transport(command[1] == 0 ? ZMK_TRANSPORT_USB
								     : ZMK_TRANSPORT_BLE);
	} else {
		zmk_endpoint_toggle_preferred_transport();
	}
}

static K_WORK_DEFINE(command_work, command_work_cb);

static ssize_t write_command(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			     uint16_t len, uint16_t offset, uint8_t flags)
{
	const uint8_t *b = buf;

	if (offset) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (len != 2) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}
#if IS_ENABLED(CONFIG_TANDEM_STUDIO_GUEST)
	if (b[0] == TR_CMD_EDIT && b[1] <= 1) {
		tandem_studio_guest(conn, b[1]);
		return len;
	}
#endif
	bool system = b[0] == TR_CMD_PAIR_SYSTEM || b[0] == TR_CMD_FORGET_SYSTEM;

	if (system && (!IS_ENABLED(CONFIG_TANDEM_TWO_SYSTEMS) || (b[1] & ~TR_SECOND) >= ZMK_BLE_PROFILE_COUNT)) {
		return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
	}
	if ((!system && b[0] != TR_CMD_PROFILE && b[0] != TR_CMD_OUTPUT && b[0] != TR_CMD_SET_OUTPUT &&
	     b[0] != TR_CMD_UNPAIR &&
	     !(IS_ENABLED(CONFIG_ZMK_DUAL_MODE) && b[0] == TR_CMD_MODE)) ||
	    (b[0] == TR_CMD_MODE && b[1] > 2) ||
	    (b[0] == TR_CMD_SET_OUTPUT && b[1] > 1) ||
	    ((b[0] == TR_CMD_PROFILE || b[0] == TR_CMD_UNPAIR) && b[1] >= ZMK_BLE_PROFILE_COUNT)) {
		return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
	}
	command[0] = b[0];
	command[1] = b[1];
	k_work_submit(&command_work);
	return len;
}

#if IS_ENABLED(CONFIG_TANDEM_EDIT_MORE)
/*
 * Combos and the knob, read page by page: write u8 page, then read it. The layout is in edit_more.c. A
 * page fits one packet; a phone with smaller packets reads the rest with an offset.
 */
size_t tandem_edit_more_page(int page, uint8_t *out, size_t size);

static uint8_t more_page[240];
static size_t more_len;

static ssize_t write_more(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			  uint16_t len, uint16_t offset, uint8_t flags)
{
	if (offset) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (len != 1) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}
	more_len = tandem_edit_more_page(*(const uint8_t *)buf, more_page, sizeof(more_page));
	return len;
}

static ssize_t read_more(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
			 uint16_t len, uint16_t offset)
{
	return bt_gatt_attr_read(conn, attr, buf, len, offset, more_page, more_len);
}
#define TR_MORE                                                                                    \
	, BT_GATT_CHARACTERISTIC(&tr_more.uuid, BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,              \
			       BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT, read_more,  \
			       write_more, NULL)
#else
#define TR_MORE
#endif

/* True while a phone that is using Remote is connected. */
bool tandem_remote_connected(void)
{
	return remote_conn != NULL;
}

BT_GATT_SERVICE_DEFINE(tandem_remote_svc, BT_GATT_PRIMARY_SERVICE(&tr_svc),
	BT_GATT_CHARACTERISTIC(&tr_key.uuid, BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
			       BT_GATT_PERM_WRITE_ENCRYPT, NULL, write_key, NULL),
	BT_GATT_CHARACTERISTIC(&tr_mouse.uuid, BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
			       BT_GATT_PERM_WRITE_ENCRYPT, NULL, write_mouse, NULL),
	BT_GATT_CHARACTERISTIC(&tr_status.uuid, BT_GATT_CHRC_READ, BT_GATT_PERM_READ_ENCRYPT,
			       read_status, NULL, NULL),
	BT_GATT_CHARACTERISTIC(&tr_command.uuid, BT_GATT_CHRC_WRITE, BT_GATT_PERM_WRITE_ENCRYPT,
			       NULL, write_command, NULL) TR_MORE);

static void connected(struct bt_conn *conn, uint8_t err)
{
	LOG_INF("tandem remote: connection %s", err ? "failed" : "up");
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	k_spinlock_key_t key = k_spin_lock(&conn_lock);

	/* This runs for every connection: a half or a PC leaving is none of our business. */
	if (conn != remote_conn) {
		k_spin_unlock(&conn_lock, key);
		return;
	}
	remote_conn = NULL;
	k_spin_unlock(&conn_lock, key);
	LOG_INF("tandem remote: phone disconnected (0x%02x), releasing held keys", reason);
	release_all();
	bt_conn_unref(conn);
}

static void security_changed(struct bt_conn *conn, bt_security_t level, enum bt_security_err err)
{
	LOG_INF("tandem remote: security level %d, err %d", level, err);
}

BT_CONN_CB_DEFINE(tandem_remote_conn) = {
	.connected = connected,
	.disconnected = disconnected,
	.security_changed = security_changed,
};
