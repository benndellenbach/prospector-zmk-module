#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <zephyr/bluetooth/conn.h>
#include <zmk/endpoints.h>

/* The phone edits while the keyboard goes on typing elsewhere, see studio_guest.c. */
int tandem_studio_guest(struct bt_conn *conn, uint8_t what);

struct zmk_endpoint_instance tandem_studio_endpoint(void);
struct bt_conn *tandem_studio_conn(void);
void tandem_studio_rpc_refresh(void);
void tandem_studio_gatt_refresh(void);
void tandem_studio_gatt_send(void);
