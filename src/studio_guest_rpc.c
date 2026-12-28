/*
 * ZMK's own Studio code, asking studio_guest.c which output to answer on. And where it goes round and
 * round while an answer waits to be sent, it now sleeps a little and has what is there sent first.
 */
#include <zephyr/kernel.h>
#include <zephyr/sys/ring_buffer.h>
#include "studio_guest.h"

static uint32_t claim_or_wait(struct ring_buf *buf, uint8_t **data, uint32_t size)
{
	uint32_t got = ring_buf_put_claim(buf, data, size);

	if (!got && size) {
		tandem_studio_gatt_send();
		k_msleep(1);
	}
	return got;
}
#define ring_buf_put_claim claim_or_wait
#define zmk_endpoint_get_selected tandem_studio_endpoint
#include "studio/rpc.c"

void tandem_studio_rpc_refresh(void) { refresh_selected_transport(); }
