/* ZMK's own Studio over Bluetooth, asking studio_guest.c whom to answer. */
#include <zephyr/bluetooth/conn.h>
#include <zephyr/kernel.h>
#include <zmk/ble.h>
#include "studio_guest.h"
#define zmk_ble_active_profile_conn tandem_studio_conn
/*
 * ZMK's sender takes hold of the connection, and leaves without letting go of it when an earlier part is
 * still on its way. A connection held like that is never free again: after a few times the keyboard has
 * no room for the phone until it restarts. "conn" is the sender's own.
 */
static int sem_or_let_go(struct k_sem *sem, k_timeout_t t, struct bt_conn *conn)
{
	int ret = k_sem_take(sem, t);

	if (ret < 0) {
		bt_conn_unref(conn);
	}
	return ret;
}
#define k_sem_take(sem, t) sem_or_let_go(sem, t, conn)
#include "studio/gatt_rpc_transport.c"
#undef k_sem_take

void tandem_studio_gatt_refresh(void) { refresh_notify_size(); }

/* The answer may be going out on USB instead: then this is not the one to send it. */
void tandem_studio_gatt_send(void)
{
	if (handling_rx) {
		k_work_submit(&notify_tx_work);
	}
}
