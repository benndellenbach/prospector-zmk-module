/*
 * One keyboard, one owner.
 *
 * The left half can run the keyboard by itself (zmk-dual-mode). A dongle that is still plugged in
 * would then catch the right half whenever it advertises: half the keyboard types through the
 * dongle, the other half through the left one.
 *
 * The dongle knows its left half by address. When that address advertises as a keyboard instead of
 * as a split half, the left half is running alone: the dongle drops any half it holds and leaves
 * them alone until the left half has been silent for a while or offers itself as a half again.
 */

#include <errno.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/logging/log.h>
#include <zmk/split/bluetooth/uuid.h>

/* From Zephyr's host/conn_internal.h. */
bool bt_addr_le_is_bonded(uint8_t id, const bt_addr_le_t *addr);

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define SOLO_QUIET_MS 15000

static atomic_t solo;      /* the left half was heard running alone */
static atomic_t heard_at;  /* k_uptime_get_32() of the last time */

static bt_addr_le_t left;

static bool yielding(void)
{
	return atomic_get(&solo) &&
	       k_uptime_get_32() - (uint32_t)atomic_get(&heard_at) < SOLO_QUIET_MS;
}

struct seen {
	bool split;
	bool keyboard;
};

static bool parse(struct bt_data *d, void *user_data)
{
	static const struct bt_uuid_128 split = BT_UUID_INIT_128(ZMK_SPLIT_BT_SERVICE_UUID);
	static const uint8_t status[] = {0xFF, 0xFF, 0xAB, 0xCD};
	struct seen *s = user_data;

	switch (d->type) {
	case BT_DATA_UUID128_SOME:
	case BT_DATA_UUID128_ALL:
		for (int i = 0; i + 16 <= d->data_len; i += 16) {
			if (!memcmp(&d->data[i], split.val, 16)) {
				s->split = true;
			}
		}
		break;
	case BT_DATA_UUID16_SOME:
	case BT_DATA_UUID16_ALL:
		for (int i = 0; i + 2 <= d->data_len; i += 2) {
			if ((d->data[i] | d->data[i + 1] << 8) == BT_UUID_HIDS_VAL) {
				s->keyboard = true;
			}
		}
		break;
	case BT_DATA_MANUFACTURER_DATA:
		if (d->data_len >= sizeof(status) && !memcmp(d->data, status, sizeof(status))) {
			s->keyboard = true;
		}
		break;
	}
	return true;
}

static void drop_half(struct bt_conn *conn, void *data)
{
	struct bt_conn_info info;

	if (!bt_conn_get_info(conn, &info) && info.role == BT_CONN_ROLE_CENTRAL) {
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
}

static void drop_work_cb(struct k_work *work)
{
	bt_conn_foreach(BT_CONN_TYPE_LE, drop_half, NULL);
}

static K_WORK_DEFINE(drop_work, drop_work_cb);

static void scan_recv(const struct bt_le_scan_recv_info *info, struct net_buf_simple *buf)
{
	struct seen s = {0};
	struct net_buf_simple_state state;

	net_buf_simple_save(buf, &state);
	bt_data_parse(buf, parse, &s);
	net_buf_simple_restore(buf, &state);

	/* Only our own half counts: the dongle is paired with it. */
	if (!(s.split || s.keyboard)) {
		return;
	}
	/* Only our own half counts: the dongle is paired with it. */
	if (!bt_addr_le_is_bonded(BT_ID_DEFAULT, info->addr)) {
		return;
	}
	if (s.split) {
		/* The left half is a half again: take both back at once. The right one proves nothing. */
		if (atomic_get(&solo) && bt_addr_le_eq(info->addr, &left)) {
			atomic_set(&solo, 0);
		}
		return;
	}
	bt_addr_le_copy(&left, info->addr);
	if (!yielding()) {
		LOG_WRN("solo yield: the left half runs alone, letting the halves go");
	}
	atomic_set(&heard_at, (atomic_val_t)k_uptime_get_32());
	atomic_set(&solo, 1);
	k_work_submit(&drop_work);
}

static struct bt_le_scan_cb scan_cb = {.recv = scan_recv};

/* ZMK connects to every half it hears; the linker sends that call here. */
int __real_bt_conn_le_create(const bt_addr_le_t *peer, const struct bt_conn_le_create_param *create,
			     const struct bt_le_conn_param *conn_param, struct bt_conn **conn);

int __wrap_bt_conn_le_create(const bt_addr_le_t *peer, const struct bt_conn_le_create_param *create,
			     const struct bt_le_conn_param *conn_param, struct bt_conn **conn)
{
	if (yielding()) {
		return -EAGAIN;
	}
	return __real_bt_conn_le_create(peer, create, conn_param, conn);
}

static int solo_yield_init(void)
{
	bt_le_scan_cb_register(&scan_cb);
	return 0;
}

SYS_INIT(solo_yield_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
