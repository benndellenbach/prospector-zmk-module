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
 * The second system is paired from a key: tandem_two_systems_pair(), &tandem_reset with action 2. For
 * TANDEM_TWO_SYSTEMS_WINDOW_S seconds the keyboard then shows up under its name with " 2" behind it. Only
 * the computer that is in the selected profile can pair there. Clearing the profile forgets both.
 *
 * Zephyr refuses two pairings with one device, because the controller's list for private addresses has one
 * entry per device. The second pairing stays out of that list (the wrappers at the end). A second system that
 * hides its address is recognised by the host part of Zephyr instead.
 *
 * One computer at a time can have a second system.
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
#define NAME CONFIG_ZMK_KEYBOARD_NAME " 2"

BUILD_ASSERT(CONFIG_BT_ID_MAX >= 2, "Two systems need CONFIG_BT_ID_MAX=2");

static struct bt_le_ext_adv *set;
static bool running;
static uint8_t latest = BT_ID_DEFAULT; /* the address that was connected to last */
static int64_t window_until;

static bool window_open(void) { return k_uptime_get() < window_until; }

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
	       (window_open() || bt_addr_le_is_bonded(SECOND, zmk_ble_active_profile_addr()));
}

static int start(void)
{
	size_t n = 0;
	int err;

	bt_id_get(NULL, &n);
	if (n <= SECOND) {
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
	if (running && window_open()) {
		/* Look again when the time to pair is over. */
		k_work_reschedule(&look, K_MSEC(window_until - k_uptime_get() + 10));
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

static void pair_cb(struct k_work *work)
{
	struct bt_conn *now;

	if (zmk_ble_active_profile_is_open()) {
		LOG_WRN("two systems: this profile is empty, pair the first system as usual");
		return;
	}
	now = bt_conn_lookup_addr_le(SECOND, zmk_ble_active_profile_addr());
	if (now) {
		LOG_WRN("two systems: the second system is connected already");
		bt_conn_unref(now);
		return;
	}
	bt_unpair(SECOND, NULL);
	window_until = k_uptime_get() + CONFIG_TANDEM_TWO_SYSTEMS_WINDOW_S * 1000LL;
	LOG_INF("two systems: pair " NAME " now");
	k_work_reschedule(&look, K_NO_WAIT);
}
static K_WORK_DEFINE(pair, pair_cb);

void tandem_two_systems_pair(void) { k_work_submit(&pair); }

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
	size_t n = 0;

	bt_id_get(NULL, &n);
	if (n > SECOND && (!peer || bt_addr_le_is_bonded(SECOND, peer))) {
		LOG_INF("two systems: the second pairing goes too");
		bt_unpair(SECOND, peer);
	}
	window_until = 0;
	return bt_unpair(id, peer);
}

static struct bt_conn_auth_cb auth;
static struct bt_conn_auth_info_cb auth_info;
static const struct bt_conn_auth_cb *zmk_auth;
static const struct bt_conn_auth_info_cb *zmk_auth_info;

static enum bt_security_err accept(struct bt_conn *conn, const struct bt_conn_pairing_feat *const feat)
{
	if (id_of(conn, NULL) != SECOND) {
		return zmk_auth->pairing_accept(conn, feat);
	}
	/* Whether it is the same computer shows at the end: it may hide its address until then. */
	if (window_open()) {
		return BT_SECURITY_ERR_SUCCESS;
	}
	LOG_WRN("two systems: pairing refused, not asked for");
	return BT_SECURITY_ERR_PAIR_NOT_ALLOWED;
}

static bt_addr_le_t stranger;
static void forget_cb(struct k_work *work) { bt_unpair(SECOND, &stranger); }
static K_WORK_DEFINE(forget, forget_cb);

static void complete(struct bt_conn *conn, bool bonded)
{
	if (id_of(conn, NULL) != SECOND) {
		zmk_auth_info->pairing_complete(conn, bonded);
		return;
	}
	if (!bt_addr_le_eq(bt_conn_get_dst(conn), zmk_ble_active_profile_addr())) {
		LOG_WRN("two systems: that is another computer, forgotten again");
		bt_addr_le_copy(&stranger, bt_conn_get_dst(conn));
		k_work_submit(&forget);
		return;
	}
	LOG_INF("two systems: second system paired");
	window_until = 0;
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
