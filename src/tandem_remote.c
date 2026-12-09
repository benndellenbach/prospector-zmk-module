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

#include <zmk/endpoints.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/hid.h>

LOG_MODULE_REGISTER(tandem_remote, CONFIG_ZMK_LOG_LEVEL);

#define TR_UUID(n) BT_UUID_128_ENCODE(0x7d1e0000 + (n), 0x7a11, 0x4e5b, 0x9c3d, 0x54616e64656d)

static const struct bt_uuid_128 tr_svc = BT_UUID_INIT_128(TR_UUID(1));
static const struct bt_uuid_128 tr_key = BT_UUID_INIT_128(TR_UUID(2));
static const struct bt_uuid_128 tr_mouse = BT_UUID_INIT_128(TR_UUID(3));
static const struct bt_uuid_128 tr_status = BT_UUID_INIT_128(TR_UUID(4));

#define TR_MAX_HELD 6
#define TR_VERSION 1

static uint32_t held[TR_MAX_HELD];
static uint8_t mouse_buttons_sent;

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
	if (mouse_buttons_sent) {
		zmk_hid_mouse_buttons_release(mouse_buttons_sent);
		zmk_endpoint_send_mouse_report();
		mouse_buttons_sent = 0;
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
	uint8_t changed = buttons ^ mouse_buttons_sent;

	if (changed & buttons) {
		zmk_hid_mouse_buttons_press(changed & buttons);
	}
	if (changed & mouse_buttons_sent) {
		zmk_hid_mouse_buttons_release(changed & mouse_buttons_sent);
	}
	mouse_buttons_sent = buttons;
	zmk_hid_mouse_movement_set(dx, dy);
	zmk_hid_mouse_scroll_set(0, wheel);
	zmk_endpoint_send_mouse_report();
	zmk_hid_mouse_movement_set(0, 0);
	zmk_hid_mouse_scroll_set(0, 0);
	return len;
}

/* Status: 2 bytes. u8 version, u8 active profile. Read after connecting to confirm the service is there. */
static ssize_t read_status(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
			   uint16_t len, uint16_t offset)
{
	uint8_t v[2] = {TR_VERSION, 0};

	return bt_gatt_attr_read(conn, attr, buf, len, offset, v, sizeof(v));
}

BT_GATT_SERVICE_DEFINE(tandem_remote_svc, BT_GATT_PRIMARY_SERVICE(&tr_svc),
	BT_GATT_CHARACTERISTIC(&tr_key.uuid, BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
			       BT_GATT_PERM_WRITE_ENCRYPT, NULL, write_key, NULL),
	BT_GATT_CHARACTERISTIC(&tr_mouse.uuid, BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
			       BT_GATT_PERM_WRITE_ENCRYPT, NULL, write_mouse, NULL),
	BT_GATT_CHARACTERISTIC(&tr_status.uuid, BT_GATT_CHRC_READ, BT_GATT_PERM_READ_ENCRYPT,
			       read_status, NULL, NULL));

static void connected(struct bt_conn *conn, uint8_t err)
{
	LOG_INF("tandem remote: connection %s", err ? "failed" : "up");
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	LOG_INF("tandem remote: disconnected (0x%02x), releasing held keys", reason);
	release_all();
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
