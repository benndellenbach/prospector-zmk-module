/*
 * A Bluetooth slot kept for the phone that runs Tandem: the last profile.
 *
 * Tandem pairs from inside the app. An unpaired phone cannot use the remote service (it needs an
 * encrypted link), so there is one small open characteristic here. A write of 1 asks for the slot.
 * It is only given when the slot is empty and the keyboard was switched on or plugged in less than
 * TP_WINDOW_MS ago, so somebody has to be at the keyboard. While the phone pairs, the slot is the
 * selected profile, because ZMK puts a new pairing in the selected profile. After that the
 * profile that was selected before comes back.
 *
 * A write of 2 empties a taken slot first (2.5.0): for a new phone, or one that was reset. The same
 * window counts, so it takes somebody who unplugs the dongle or switches the keyboard off and on.
 * A paired phone that gives its slot up from Tandem opens the window too, so pairing again needs no
 * restart.
 *
 * An empty phone slot is skipped by the profile keys, so a computer cannot land in it by accident.
 * Without Tandem: select the slot and clear it with the usual clear key.
 *
 * Read, 2 bytes: TP_* below, then what this firmware can do (bit 0: the write of 2,
 * bit 1: the window is open now).
 */
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/ble.h>
#include <zmk/event_manager.h>
#include <zmk/events/ble_active_profile_changed.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define TP_SLOT (ZMK_BLE_PROFILE_COUNT - 1)
#define TP_WINDOW_MS (CONFIG_TANDEM_PHONE_SLOT_WINDOW_S * 1000)
#define TP_PAIR_MS 40000

#define TP_CLOSED 0 /* empty, but the keyboard has been on for too long: restart it */
#define TP_FREE 1   /* empty, ask now */
#define TP_TAKEN 2  /* a phone is paired already */
#define TP_READY 3  /* pair now */

#define TP_CAN_CLEAR BIT(0)
#define TP_WINDOW BIT(1)

BUILD_ASSERT(ZMK_BLE_PROFILE_COUNT >= 2, "The phone slot needs a profile of its own");

#define TP_UUID(n) BT_UUID_128_ENCODE(0x7d1e0000 + (n), 0x7a11, 0x4e5b, 0x9c3d, 0x54616e64656d)

static const struct bt_uuid_128 tp_svc = BT_UUID_INIT_128(TP_UUID(0x11));
static const struct bt_uuid_128 tp_pair = BT_UUID_INIT_128(TP_UUID(0x12));

static atomic_t pairing;
static uint8_t before;
static bt_addr_le_t asker;

static bool clear_first;
static int64_t window_until = TP_WINDOW_MS;

static bool window_open(void) { return k_uptime_get() < window_until; }

/* The paired phone has just given up its slot (tandem_remote.c). */
void tandem_phone_slot_open(void) { window_until = k_uptime_get() + TP_WINDOW_MS; }
int tandem_phone_slot_index(void) { return TP_SLOT; }

static void finish_work_cb(struct k_work *work)
{
	if (atomic_cas(&pairing, 1, 0) && zmk_ble_active_profile_index() == TP_SLOT) {
		zmk_ble_prof_select(before);
	}
}

static K_WORK_DELAYABLE_DEFINE(finish_work, finish_work_cb);

static void begin_work_cb(struct k_work *work)
{
	int old = zmk_ble_profile_index(&asker);
	bool taken = !zmk_ble_profile_is_open(TP_SLOT) && old != TP_SLOT;

	if ((taken && !clear_first) || !window_open() || atomic_get(&pairing)) {
		return;
	}
	before = zmk_ble_active_profile_index();
	if (before == TP_SLOT) {
		before = 0;
	}
	atomic_set(&pairing, 1);
	if (taken) {
		LOG_WRN("phone slot: emptied for another phone");
		zmk_ble_prof_select(TP_SLOT);
		zmk_ble_clear_bonds();
	}
	/*
	 * The phone may still have an old pairing in a computer slot (made in Android's settings and
	 * forgotten there). The Bluetooth stack refuses a second pairing with a known device, so the
	 * old one goes first. This drops the link; Tandem connects again and finds the slot ready.
	 * A phone whose pairing still works has an encrypted link and never gets here (write_pair).
	 */
	if (old >= 0) {
		LOG_WRN("phone slot: old pairing of this phone in profile %d removed", old);
		zmk_ble_prof_select(old);
		zmk_ble_clear_bonds();
		if (before == old) {
			/* Go back to a computer afterwards, not to the slot that was just emptied. */
			for (int i = 0; i < TP_SLOT; i++) {
				if (!zmk_ble_profile_is_open(i)) {
					before = i;
					break;
				}
			}
		}
	}
	zmk_ble_prof_select(TP_SLOT);
	k_work_reschedule(&finish_work, K_MSEC(TP_PAIR_MS));
}

static K_WORK_DEFINE(begin_work, begin_work_cb);

/* The empty slot was reached with the profile keys: go on to the first profile. */
static void skip_work_cb(struct k_work *work)
{
	if (!atomic_get(&pairing) && zmk_ble_active_profile_index() == TP_SLOT &&
	    zmk_ble_profile_is_open(TP_SLOT)) {
		zmk_ble_prof_select(0);
	}
}

static K_WORK_DEFINE(skip_work, skip_work_cb);

static int phone_slot_listener(const zmk_event_t *eh)
{
	if (atomic_get(&pairing)) {
		if (!zmk_ble_profile_is_open(TP_SLOT)) {
			/* Paired. A moment later, so ZMK is done with its own part first. */
			k_work_reschedule(&finish_work, K_MSEC(500));
		}
	} else {
		k_work_submit(&skip_work);
	}
	return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(tandem_phone_slot, phone_slot_listener);
ZMK_SUBSCRIPTION(tandem_phone_slot, zmk_ble_active_profile_changed);

static ssize_t read_pair(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
			 uint16_t len, uint16_t offset)
{
	/* Taken by this very phone, which has forgotten the keyboard: it may have its slot back. */
	bool own = bt_conn_get_security(conn) < BT_SECURITY_L2 &&
		   zmk_ble_profile_index(bt_conn_get_dst(conn)) == TP_SLOT;
	uint8_t v[2] = {!zmk_ble_profile_is_open(TP_SLOT) && !own
				? TP_TAKEN
			: atomic_get(&pairing) ? TP_READY
			: window_open()        ? TP_FREE
					       : TP_CLOSED,
			TP_CAN_CLEAR | (window_open() ? TP_WINDOW : 0)};

	return bt_gatt_attr_read(conn, attr, buf, len, offset, v, sizeof(v));
}

static ssize_t write_pair(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			  uint16_t len, uint16_t offset, uint8_t flags)
{
	if (offset) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (len != 1) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}
	uint8_t what = ((const uint8_t *)buf)[0];

	if (what != 1 && what != 2) {
		return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
	}
	if (bt_conn_get_security(conn) >= BT_SECURITY_L2) {
		return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED); /* paired and working already */
	}
	bt_addr_le_copy(&asker, bt_conn_get_dst(conn));
	clear_first = what == 2;
	k_work_submit(&begin_work);
	return len;
}

BT_GATT_SERVICE_DEFINE(tandem_phone_slot_svc, BT_GATT_PRIMARY_SERVICE(&tp_svc),
	BT_GATT_CHARACTERISTIC(&tp_pair.uuid, BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,
			       BT_GATT_PERM_READ | BT_GATT_PERM_WRITE, read_pair, write_pair, NULL));
