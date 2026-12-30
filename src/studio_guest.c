/*
 * ZMK Studio only answers on the output in use, so editing from the phone used to take the typing to the
 * phone. Here the phone can ask to be answered in any case (command 6 of the Tandem remote service).
 * Which output types is not touched: Studio is told a different one, nobody else is.
 *
 * It ends when the phone says so, when it leaves, or when it has not asked again for a while: an app
 * that was closed must not keep Studio on USB away.
 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zmk/ble.h>
#include <zmk/studio/core.h>
#include <zmk/workqueue.h>

#include "studio_guest.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define SG_LAPSE K_SECONDS(CONFIG_TANDEM_STUDIO_GUEST_LAPSE_S)

static struct bt_conn *guest;
/* Between the end and Studio having noticed: what it still sends is for nobody. */
static bool ending;
static struct k_spinlock lock;

static void refresh_cb(struct k_work *work)
{
	tandem_studio_rpc_refresh();
	tandem_studio_gatt_refresh();

	k_spinlock_key_t key = k_spin_lock(&lock);

	if (!guest) {
		ending = false;
	}
	k_spin_unlock(&lock, key);
}
static K_WORK_DEFINE(refresh_work, refresh_cb);

#if IS_ENABLED(CONFIG_ZMK_STUDIO_LOCKING)
/*
 * Studio's lock is for computers and pages that are not asked for. A phone that is paired with the keyboard
 * and asks to edit has shown enough: it opens for as long as the phone edits. One that was open before stays so.
 */
static bool opened;
static void lock_cb(struct k_work *work)
{
	bool locked = zmk_studio_core_get_lock_state() == ZMK_STUDIO_CORE_LOCK_STATE_LOCKED;

	if (guest && locked) {
		opened = true;
		zmk_studio_core_unlock();
	} else if (!guest && opened) {
		opened = false;
		if (!locked) {
			zmk_studio_core_lock();
		}
	}
}
static K_WORK_DEFINE(lock_work, lock_cb);
#endif

static void look_at_lock(void)
{
#if IS_ENABLED(CONFIG_ZMK_STUDIO_LOCKING)
	k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &lock_work);
#endif
}

/* Not on the system queue: Studio may be sending just now, and that queue is what sends. */
static void refresh(void)
{
	k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &refresh_work);
}

static void take(struct bt_conn *conn)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	struct bt_conn *old = guest;

	guest = conn ? bt_conn_ref(conn) : NULL;
	ending = !conn && (old || ending);
	k_spin_unlock(&lock, key);
	if (old) {
		bt_conn_unref(old);
	}
	if (old != conn) {
		refresh();
	}
	look_at_lock();
}

static void lapse_cb(struct k_work *work)
{
	LOG_INF("tandem: the phone stopped editing");
	take(NULL);
}
static K_WORK_DELAYABLE_DEFINE(lapse_work, lapse_cb);

int tandem_studio_guest(struct bt_conn *conn, uint8_t what)
{
	if (what) {
		k_work_reschedule(&lapse_work, SG_LAPSE);
		take(conn);
	} else if (conn == guest) {
		k_work_cancel_delayable(&lapse_work);
		take(NULL);
	}
	return 0;
}

struct zmk_endpoint_instance tandem_studio_endpoint(void)
{
	struct zmk_endpoint_instance e = zmk_endpoint_get_selected();

	if (guest) {
		e.transport = ZMK_TRANSPORT_BLE;
	}
	return e;
}

struct bt_conn *tandem_studio_conn(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	struct bt_conn *conn = guest ? bt_conn_ref(guest) : NULL;
	bool nobody = ending;

	k_spin_unlock(&lock, key);
	return conn || nobody ? conn : zmk_ble_active_profile_conn();
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	if (conn == guest) {
		k_work_cancel_delayable(&lapse_work);
		take(NULL);
	}
}
BT_CONN_CB_DEFINE(tandem_studio_guest_cb) = {.disconnected = disconnected};
