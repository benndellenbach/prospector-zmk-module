/*
 * Split link self repair.
 *
 * When one side of a split link has lost its pairing (settings reset, new board, first install),
 * the central still starts encryption with its old key. The half answers that it has no key, the
 * link stays up unencrypted, and only the battery service works: no key press ever arrives.
 *
 * Here the central (the dongle, or the left half without a dongle) forgets its old key for that
 * half and drops the link. The next connection, a moment later, pairs from scratch. Only links
 * where we are the central are touched, so computers and phones are never unpaired.
 *
 * The opposite case (the half still has a key, the central lost its own) is covered on the halves
 * by CONFIG_BT_SMP_ALLOW_UNAUTH_OVERWRITE.
 */

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/logging/log.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

static ATOMIC_DEFINE(stale, CONFIG_BT_MAX_CONN);

static void repair_conn(struct bt_conn *conn, void *data)
{
	if (!atomic_test_and_clear_bit(stale, bt_conn_index(conn))) {
		return;
	}

	bt_addr_le_t peer = *bt_conn_get_dst(conn);

	LOG_WRN("split repair: old pairing with a half, pairing again");
	/* Removes the saved key and disconnects. */
	if (bt_unpair(BT_ID_DEFAULT, &peer)) {
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
}

static void repair_work_cb(struct k_work *work)
{
	bt_conn_foreach(BT_CONN_TYPE_LE, repair_conn, NULL);
}

static K_WORK_DEFINE(repair_work, repair_work_cb);

static void repair_security_changed(struct bt_conn *conn, bt_security_t level,
				    enum bt_security_err err)
{
	struct bt_conn_info info;

	if (err != BT_SECURITY_ERR_PIN_OR_KEY_MISSING) {
		return;
	}
	if (bt_conn_get_info(conn, &info) || info.role != BT_CONN_ROLE_CENTRAL) {
		return;
	}

	atomic_set_bit(stale, bt_conn_index(conn));
	k_work_submit(&repair_work);
}

static void repair_disconnected(struct bt_conn *conn, uint8_t reason)
{
	atomic_clear_bit(stale, bt_conn_index(conn));
}

BT_CONN_CB_DEFINE(tandem_split_repair) = {
	.disconnected = repair_disconnected,
	.security_changed = repair_security_changed,
};
