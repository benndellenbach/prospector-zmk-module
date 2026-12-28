/* ZMK's own Studio over Bluetooth, asking studio_guest.c whom to answer. */
#include <zmk/ble.h>
#include "studio_guest.h"
#define zmk_ble_active_profile_conn tandem_studio_conn
#include "studio/gatt_rpc_transport.c"

void tandem_studio_gatt_refresh(void) { refresh_notify_size(); }

/* The answer may be going out on USB instead: then this is not the one to send it. */
void tandem_studio_gatt_send(void)
{
	if (handling_rx) {
		k_work_submit(&notify_tx_work);
	}
}
