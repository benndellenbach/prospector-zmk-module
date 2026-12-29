/*
 * One Bluetooth profile for a computer with two systems (dual boot).
 *
 * Both systems use the same Bluetooth chip, so to a keyboard they are one device with one address, and
 * pairing the second system makes the first one's keys useless. Here the keyboard has a second address of
 * its own (a Zephyr "identity", number 1). The first system is paired with the usual address, the second
 * with this one. Both pairings belong to the same ZMK profile, because the other side's address is the
 * same. While that profile is selected and not connected, both addresses advertise, and the system that is
 * running answers to the one it knows. Nothing has to be pressed after a restart.
 *
 * The second system is paired from Tandem (tandem_two_ask(), a command in tandem_remote.c) or from a key
 * (tandem_two_systems_pair(), &tandem_reset with action 2). For TANDEM_TWO_SYSTEMS_WINDOW_S seconds the
 * keyboard then shows up under its name with " B" behind it. Only the computer that is in the selected
 * profile can pair there. Clearing the profile forgets both; Tandem can forget one of them, and let that one
 * pair again. A is the system with the usual address, B the one with the second.
 *
 * Zephyr refuses two pairings with one device, because the controller's list for private addresses has one
 * entry per device. The second pairing stays out of that list (the wrappers at the end). A second system that
 * hides its address is recognised by the host part of Zephyr instead.
 *
 * Every profile can have a second system, except the one kept for the phone. two_systems_keys.h makes the room.
 */
#define TANDEM_TWO_SYSTEMS_SELF
#include "two_systems.h"

#include <string.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/ble.h>
#include <zmk/event_manager.h>
#include <zmk/events/ble_active_profile_changed.h>
#if IS_ENABLED(CONFIG_ZMK_STATUS_ADVERTISEMENT)
#include <zmk/status_advertisement.h>
#endif

#include "host/keys.h"

/* From Zephyr's host/conn_internal.h. */
bool bt_addr_le_is_bonded(uint8_t id, const bt_addr_le_t *addr);

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define SECOND 1 /* the second address */
#define NAME CONFIG_ZMK_KEYBOARD_NAME " B"

BUILD_ASSERT(CONFIG_BT_ID_MAX >= 2, "Two systems need CONFIG_BT_ID_MAX=2");

static struct bt_le_ext_adv *set;
static bool running;
static uint8_t latest = BT_ID_DEFAULT; /* the address that was connected to last */

/* One system is asked for at a time: until when, which address and which profile. */
static int64_t window_until;
static uint8_t window_id = SECOND;
static uint8_t window_profile;
/* How the last one went, for Tandem: TANDEM_PAIR_*. */
static uint8_t outcome;

static bool window_open(uint8_t id)
{
	return k_uptime_get() < window_until && id == window_id &&
	       window_profile == zmk_ble_active_profile_index();
}

static void window_close(uint8_t how)
{
	window_until = 0;
	outcome = how;
}

static bool has_second(void)
{
	size_t n = 0;

	bt_id_get(NULL, &n);
	return n > SECOND;
}

static uint8_t id_of(struct bt_conn *conn, uint8_t *role)
{
	struct bt_conn_info info = {0};

	bt_conn_get_info(conn, &info);
	if (role) {
		*role = info.role;
	}
	return info.id;
}

/* ---- the second address, next to ZMK's own advertising ---- */

static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_GAP_APPEARANCE, BT_BYTES_LIST_LE16(CONFIG_BT_DEVICE_APPEARANCE)),
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA_BYTES(BT_DATA_UUID16_SOME, BT_UUID_16_ENCODE(BT_UUID_HIDS_VAL),
		      BT_UUID_16_ENCODE(BT_UUID_BAS_VAL)),
};
static const struct bt_data sd[] = {BT_DATA(BT_DATA_NAME_COMPLETE, NAME, sizeof(NAME) - 1)};

static bool wanted(void)
{
	return !zmk_ble_active_profile_is_open() && !zmk_ble_active_profile_is_connected() &&
	       (window_open(SECOND) || bt_addr_le_is_bonded(SECOND, zmk_ble_active_profile_addr()));
}

static int start(void)
{
	int err;

	if (!has_second()) {
		/* Once in the keyboard's life: Zephyr keeps the address with the pairings. */
		err = bt_id_create(NULL, NULL);
		if (err < 0) {
			return err;
		}
		LOG_INF("two systems: second address made");
	}
	if (!set) {
		const struct bt_le_adv_param p = {
			.id = SECOND,
			.options = BT_LE_ADV_OPT_CONN | BT_LE_ADV_OPT_SCANNABLE,
			.interval_min = BT_GAP_ADV_FAST_INT_MIN_2,
			.interval_max = BT_GAP_ADV_FAST_INT_MAX_2,
		};

		err = bt_le_ext_adv_create(&p, NULL, &set);
		if (err) {
			set = NULL;
			return err;
		}
		err = bt_le_ext_adv_set_data(set, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
		if (err) {
			return err;
		}
	}
	err = bt_le_ext_adv_start(set, BT_LE_EXT_ADV_START_DEFAULT);
	return err == -EALREADY ? 0 : err;
}

static void look_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(look, look_cb);

static void look_cb(struct k_work *work)
{
	bool want = wanted();

	if (want && !running) {
		int err = start();

		if (err) {
			LOG_WRN("two systems: advertising not started (%d)", err);
			k_work_reschedule(&look, K_SECONDS(1));
			return;
		}
		running = true;
		LOG_INF("two systems: both addresses advertise");
	} else if (!want && running) {
		bt_le_ext_adv_stop(set);
		running = false;
	}
	if (outcome == TANDEM_PAIR_OPEN) {
		int64_t left = window_until - k_uptime_get();

		if (left > 0) {
			/* Look again when the time to pair is over. */
			k_work_reschedule(&look, K_MSEC(left + 10));
		} else {
			window_close(TANDEM_PAIR_LATE);
		}
	}
}

/*
 * ZMK takes a connection for the end of its own advertising. One at the second address is not: stop it, and
 * let the status broadcast work out again whether the phone needs a way in.
 */
static void tidy_cb(struct k_work *work)
{
#if IS_ENABLED(CONFIG_ZMK_STATUS_ADVERTISEMENT)
	zmk_status_advertisement_restart();
#endif
	bt_le_adv_stop();
	/* One that hid its address was a stranger to ZMK when it connected: choose the output again. */
	raise_zmk_ble_active_profile_changed((struct zmk_ble_active_profile_changed){
		.index = zmk_ble_active_profile_index(), .profile = NULL});
}
static K_WORK_DEFINE(tidy, tidy_cb);

static void connected(struct bt_conn *conn, uint8_t err)
{
	uint8_t role, id = id_of(conn, &role);
	struct bt_conn *old;

	if (role != BT_CONN_ROLE_PERIPHERAL) {
		return;
	}
	if (id == SECOND) {
		running = false; /* it ends with the connection */
	}
	if (!err) {
		latest = id;
		if (id == SECOND) {
			LOG_INF("two systems: the second system");
			k_work_submit(&tidy);
		}
		/* The other system cannot be running any more. */
		old = bt_conn_lookup_addr_le(id == SECOND ? BT_ID_DEFAULT : SECOND, bt_conn_get_dst(conn));
		if (old) {
			bt_conn_disconnect(old, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
			bt_conn_unref(old);
		}
	}
	k_work_reschedule(&look, K_MSEC(50));
}

/* After ZMK has seen it too. */
static void disconnected(struct bt_conn *conn, uint8_t reason) { k_work_reschedule(&look, K_MSEC(250)); }

BT_CONN_CB_DEFINE(tandem_two_systems_conn) = {.connected = connected, .disconnected = disconnected};

static int profile_listener(const zmk_event_t *eh)
{
	k_work_reschedule(&look, K_MSEC(50));
	return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(tandem_two_systems, profile_listener);
ZMK_SUBSCRIPTION(tandem_two_systems, zmk_ble_active_profile_changed);

static bool bonded(uint8_t id, uint8_t profile)
{
	bt_addr_le_t *a = zmk_ble_profile_address(profile);

	return a && !zmk_ble_profile_is_open(profile) && (id == BT_ID_DEFAULT || has_second()) &&
	       bt_addr_le_is_bonded(id, a);
}

static void ask_cb(struct k_work *work)
{
	struct bt_conn *now;

	outcome = TANDEM_PAIR_IDLE;
	window_until = 0;
	if (window_profile != zmk_ble_active_profile_index()) {
		zmk_ble_prof_select(window_profile);
	}
	if (zmk_ble_active_profile_is_open()) {
		LOG_WRN("two systems: this profile is empty, pair the first system as usual");
		outcome = TANDEM_PAIR_EMPTY;
		return;
	}
	if (IS_ENABLED(CONFIG_TANDEM_PHONE_SLOT) && window_profile == ZMK_BLE_PROFILE_COUNT - 1) {
		LOG_WRN("two systems: not for the phone");
		outcome = TANDEM_PAIR_EMPTY;
		return;
	}
	now = bt_conn_lookup_addr_le(window_id, zmk_ble_active_profile_addr());
	if (now) {
		LOG_WRN("two systems: that system is connected already");
		bt_conn_unref(now);
		outcome = TANDEM_PAIR_THERE;
		return;
	}
	if (bonded(window_id, window_profile)) {
		bt_unpair(window_id, zmk_ble_active_profile_addr());
	}
	window_until = k_uptime_get() + CONFIG_TANDEM_TWO_SYSTEMS_WINDOW_S * 1000LL;
	outcome = TANDEM_PAIR_OPEN;
	LOG_INF("two systems: pair %s now", window_id == SECOND ? NAME : CONFIG_ZMK_KEYBOARD_NAME);
	k_work_reschedule(&look, K_NO_WAIT);
}
static K_WORK_DEFINE(ask, ask_cb);

void tandem_two_ask(uint8_t profile, bool second)
{
	window_profile = profile;
	window_id = second ? SECOND : BT_ID_DEFAULT;
	k_work_submit(&ask);
}

void tandem_two_systems_pair(void) { tandem_two_ask(zmk_ble_active_profile_index(), true); }

bool tandem_two_bonded(uint8_t profile, bool second)
{
	return bonded(second ? SECOND : BT_ID_DEFAULT, profile);
}

bool tandem_two_connected(uint8_t profile, bool second)
{
	bt_addr_le_t *a = zmk_ble_profile_address(profile);
	struct bt_conn *c = a && !zmk_ble_profile_is_open(profile)
				    ? bt_conn_lookup_addr_le(second ? SECOND : BT_ID_DEFAULT, a)
				    : NULL;

	if (c) {
		bt_conn_unref(c);
	}
	return c != NULL;
}

void tandem_two_state(uint8_t *how, uint8_t *left)
{
	int64_t ms = window_until - k_uptime_get();

	*how = outcome | (window_profile << 4);
	*left = outcome == TANDEM_PAIR_OPEN && ms > 0 ? MIN(255, (ms + 999) / 1000) : 0;
}

/* Forgets one system. The other keeps working. Returns false when it is the only one. */
bool tandem_two_forget(uint8_t profile, bool second)
{
	if (!bonded(second ? BT_ID_DEFAULT : SECOND, profile)) {
		return false;
	}
	window_close(TANDEM_PAIR_IDLE);
	bt_unpair(second ? SECOND : BT_ID_DEFAULT, zmk_ble_profile_address(profile));
	LOG_INF("two systems: system %s of profile %d forgotten", second ? "B" : "A", profile);
	k_work_reschedule(&look, K_MSEC(50));
	return true;
}

/* ---- what ZMK's ble.c asks ---- */

struct bt_conn *tandem_two_lookup(uint8_t id, const bt_addr_le_t *peer)
{
	struct bt_conn *c = bt_conn_lookup_addr_le(id == BT_ID_DEFAULT ? latest : id, peer);

	if (!c && id == BT_ID_DEFAULT) {
		c = bt_conn_lookup_addr_le(latest == SECOND ? BT_ID_DEFAULT : SECOND, peer);
	}
	return c;
}

int tandem_two_unpair(uint8_t id, const bt_addr_le_t *peer)
{
	if (has_second() && (!peer || bt_addr_le_is_bonded(SECOND, peer))) {
		LOG_INF("two systems: the second pairing goes too");
		bt_unpair(SECOND, peer);
	}
	if (outcome == TANDEM_PAIR_OPEN) {
		window_close(TANDEM_PAIR_IDLE);
	}
	return bt_unpair(id, peer);
}

static struct bt_conn_auth_cb auth;
static struct bt_conn_auth_info_cb auth_info;
static const struct bt_conn_auth_cb *zmk_auth;
static const struct bt_conn_auth_info_cb *zmk_auth_info;

/* Does this connection at the second address, or at the usual one while it is asked for again, belong here? */
static bool ours(struct bt_conn *conn, uint8_t *id)
{
	*id = id_of(conn, NULL);
	return *id == SECOND || (window_open(*id) && !zmk_ble_active_profile_is_open());
}

static enum bt_security_err accept(struct bt_conn *conn, const struct bt_conn_pairing_feat *const feat)
{
	uint8_t id, role;
	const bt_addr_le_t *who = bt_conn_get_dst(conn);

	id_of(conn, &role);
	if (role != BT_CONN_ROLE_PERIPHERAL || !ours(conn, &id)) {
		return zmk_auth->pairing_accept(conn, feat);
	}
	/* A computer of another profile keeps the pairing it has. */
	if (!window_open(id) || (!bt_addr_le_eq(who, zmk_ble_active_profile_addr()) && bt_addr_le_is_bonded(id, who))) {
		LOG_WRN("two systems: pairing refused, not asked for");
		return BT_SECURITY_ERR_PAIR_NOT_ALLOWED;
	}
	/* Whether it is the same computer shows at the end: it may hide its address until then. */
	return BT_SECURITY_ERR_SUCCESS;
}

static bt_addr_le_t stranger;
static uint8_t stranger_id;
static void forget_cb(struct k_work *work) { bt_unpair(stranger_id, &stranger); }
static K_WORK_DEFINE(forget, forget_cb);

static void complete(struct bt_conn *conn, bool bonded)
{
	uint8_t id, role;

	id_of(conn, &role);
	if (role != BT_CONN_ROLE_PERIPHERAL || !ours(conn, &id)) {
		zmk_auth_info->pairing_complete(conn, bonded);
		return;
	}
	if (!bt_addr_le_eq(bt_conn_get_dst(conn), zmk_ble_active_profile_addr())) {
		LOG_WRN("two systems: that is another computer, forgotten again");
		bt_addr_le_copy(&stranger, bt_conn_get_dst(conn));
		stranger_id = id;
		window_close(TANDEM_PAIR_OTHER);
		k_work_submit(&forget);
		k_work_reschedule(&look, K_MSEC(50));
		return;
	}
	LOG_INF("two systems: system %s paired", id == SECOND ? "B" : "A");
	window_close(TANDEM_PAIR_DONE);
	k_work_submit(&tidy);
}

int tandem_two_auth(const struct bt_conn_auth_cb *cb)
{
	zmk_auth = cb;
	auth = *cb;
	auth.pairing_accept = accept;
	return bt_conn_auth_cb_register(&auth);
}

int tandem_two_auth_info(struct bt_conn_auth_info_cb *cb)
{
	zmk_auth_info = cb;
	auth_info = *cb;
	auth_info.pairing_complete = complete;
	return bt_conn_auth_info_cb_register(&auth_info);
}

/* ---- the second pairing stays out of the controller's list ---- */

struct bt_keys *__real_bt_id_find_conflict(struct bt_keys *candidate);
struct bt_keys *__wrap_bt_id_find_conflict(struct bt_keys *candidate)
{
	return candidate->id == SECOND ? NULL : __real_bt_id_find_conflict(candidate);
}

void __real_bt_id_add(struct bt_keys *keys);
void __wrap_bt_id_add(struct bt_keys *keys)
{
	if (keys->id != SECOND) {
		__real_bt_id_add(keys);
	}
}
