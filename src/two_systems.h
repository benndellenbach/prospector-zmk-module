/*
 * Taken in front of ZMK's own ble.c by CMakeLists.txt when CONFIG_TANDEM_TWO_SYSTEMS is set: a few questions
 * ZMK asks about the first Bluetooth address are answered for both. See two_systems.c.
 */
#pragma once
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>

struct bt_conn *tandem_two_lookup(uint8_t id, const bt_addr_le_t *peer);
int tandem_two_unpair(uint8_t id, const bt_addr_le_t *peer);
/* For Tandem: how pairing a system goes, in the status of tandem_remote.c. */
#define TANDEM_PAIR_IDLE 0
#define TANDEM_PAIR_OPEN 1  /* pair now */
#define TANDEM_PAIR_DONE 2
#define TANDEM_PAIR_LATE 3  /* nobody came in time */
#define TANDEM_PAIR_OTHER 4 /* that was another computer, forgotten again */
#define TANDEM_PAIR_EMPTY 5 /* no computer in this profile yet, or it is the phone's */
#define TANDEM_PAIR_THERE 6 /* that system is connected now */

void tandem_two_ask(uint8_t profile, bool second);
bool tandem_two_forget(uint8_t profile, bool second);
bool tandem_two_bonded(uint8_t profile, bool second);
bool tandem_two_connected(uint8_t profile, bool second);
void tandem_two_state(uint8_t *how, uint8_t *left);

int tandem_two_auth(const struct bt_conn_auth_cb *cb);
int tandem_two_auth_info(struct bt_conn_auth_info_cb *cb);

#ifndef TANDEM_TWO_SYSTEMS_SELF
#define bt_conn_lookup_addr_le tandem_two_lookup
#define bt_unpair tandem_two_unpair
#define bt_conn_auth_cb_register tandem_two_auth
#define bt_conn_auth_info_cb_register tandem_two_auth_info
#endif
