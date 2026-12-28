/*
 * The phone in the test: pairs as the second device, then talks to ZMK Studio while the keyboard types
 * to the first one. run.sh reads what it prints and what the computer got.
 */
#include <stdio.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>

#define SAY(...) do { printf("PHONE %6lld " , k_uptime_get()); printf(__VA_ARGS__); printf("\n"); } while (0)

static const struct bt_uuid_128 rpc = BT_UUID_INIT_128(
	BT_UUID_128_ENCODE(0x00000001, 0x0196, 0x6107, 0xc967, 0xc5cfb1c2482a));
static const struct bt_uuid_128 cmd = BT_UUID_INIT_128(
	BT_UUID_128_ENCODE(0x7d1e0005, 0x7a11, 0x4e5b, 0x9c3d, 0x54616e64656d));
static const struct bt_uuid_128 status = BT_UUID_INIT_128(
	BT_UUID_128_ENCODE(0x7d1e0004, 0x7a11, 0x4e5b, 0x9c3d, 0x54616e64656d));

static struct bt_conn *conn;
static uint16_t rpc_h, cmd_h, status_h;
static K_SEM_DEFINE(secure, 0, 1);
static K_SEM_DEFINE(found, 0, 1);
static K_SEM_DEFINE(wrote, 0, 1);
static int got, frames, typed;

static bool ad(struct bt_data *d, void *addr)
{
	struct bt_conn *c;

	if (d->type != BT_DATA_UUID16_SOME && d->type != BT_DATA_UUID16_ALL) {
		return true;
	}
	bt_le_scan_stop();
	if (bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN, BT_LE_CONN_PARAM_DEFAULT, &c) == 0) {
		conn = c;
	}
	return false;
}
static void device(const bt_addr_le_t *addr, int8_t rssi, uint8_t type, struct net_buf_simple *b)
{
	if (type == BT_GAP_ADV_TYPE_ADV_IND && !conn) {
		bt_data_parse(b, ad, (void *)addr);
	}
}
static void scan(void) { bt_le_scan_start(BT_LE_SCAN_ACTIVE, device); }
static void on_conn(struct bt_conn *c, uint8_t err)
{
	SAY("connected %d", err);
	if (!err) {
		bt_conn_set_security(c, BT_SECURITY_L2);
	}
}
static void on_sec(struct bt_conn *c, bt_security_t l, enum bt_security_err e)
{
	SAY("secure %d err %d", l, e);
	k_sem_give(&secure);
}
static void off_conn(struct bt_conn *c, uint8_t r)
{
	SAY("left 0x%02x", r);
	bt_conn_unref(conn);
	conn = NULL;
}
BT_CONN_CB_DEFINE(cb) = {.connected = on_conn, .disconnected = off_conn, .security_changed = on_sec};

static uint8_t disc(struct bt_conn *c, const struct bt_gatt_attr *a, struct bt_gatt_discover_params *p)
{
	if (!a) {
		k_sem_give(&found);
		return BT_GATT_ITER_STOP;
	}
	const struct bt_gatt_chrc *ch = a->user_data;

	if (!bt_uuid_cmp(ch->uuid, &rpc.uuid)) {
		rpc_h = ch->value_handle;
	} else if (!bt_uuid_cmp(ch->uuid, &cmd.uuid)) {
		cmd_h = ch->value_handle;
	} else if (!bt_uuid_cmp(ch->uuid, &status.uuid)) {
		status_h = ch->value_handle;
	}
	return BT_GATT_ITER_CONTINUE;
}
static uint8_t on_rpc(struct bt_conn *c, struct bt_gatt_subscribe_params *p, const void *d, uint16_t n)
{
	for (int i = 0; d && i < n; i++) {
		got++;
		frames += ((const uint8_t *)d)[i] == 0xAD;
	}
	return BT_GATT_ITER_CONTINUE;
}
static void on_write(struct bt_conn *c, uint8_t err, struct bt_gatt_write_params *p) { k_sem_give(&wrote); }
static void put(uint16_t h, const void *d, size_t n)
{
	static struct bt_gatt_write_params w;

	w = (struct bt_gatt_write_params){.func = on_write, .handle = h, .data = d, .length = n};
	if (conn && bt_gatt_write(conn, &w) == 0) {
		k_sem_take(&wrote, K_SECONDS(3));
	}
}
static uint8_t can;
static uint8_t on_read(struct bt_conn *c, uint8_t err, struct bt_gatt_read_params *p, const void *d, uint16_t n)
{
	if (d && n >= 9) {
		can = ((const uint8_t *)d)[8];
		SAY("status: profile %d output %d can %d", ((const uint8_t *)d)[1], ((const uint8_t *)d)[2], can);
	}
	return BT_GATT_ITER_STOP;
}
static void look(void)
{
	static struct bt_gatt_read_params r;

	r = (struct bt_gatt_read_params){.func = on_read, .handle_count = 1, .single = {.handle = status_h}};
	bt_gatt_read(conn, &r);
	k_msleep(300);
}
static void edit(uint8_t on) { put(cmd_h, (uint8_t[]){6, on}, 2); k_msleep(150); }
static const uint8_t info[] = {0xAB, 0x08, 0x01, 0x1A, 0x02, 0x08, 0x01, 0xAD};
static const uint8_t keymap[] = {0xAB, 0x08, 0x02, 0x2A, 0x02, 0x08, 0x01, 0xAD};
static void ask(const char *what, const uint8_t *q)
{
	got = frames = 0;
	put(rpc_h, q, 8);
	k_msleep(1200);
	SAY("%s: %d answer, %d bytes", what, frames, got);
}
static void mtu(struct bt_conn *c, uint8_t err, struct bt_gatt_exchange_params *p) { k_sem_give(&found); }
static void join(void)
{
	static struct bt_gatt_exchange_params x = {.func = mtu};
	static struct bt_gatt_discover_params d;
	static struct bt_gatt_subscribe_params s;

	if (!conn) {
		scan();
	}
	k_sem_take(&secure, K_FOREVER);
	/* As every phone does; Studio needs it. */
	bt_gatt_exchange_mtu(conn, &x);
	k_sem_take(&found, K_FOREVER);
	d = (struct bt_gatt_discover_params){.func = disc, .start_handle = 1, .end_handle = 0xffff,
					     .type = BT_GATT_DISCOVER_CHARACTERISTIC};
	bt_gatt_discover(conn, &d);
	k_sem_take(&found, K_FOREVER);
	s = (struct bt_gatt_subscribe_params){.notify = on_rpc, .value = BT_GATT_CCC_INDICATE,
					      .value_handle = rpc_h, .ccc_handle = rpc_h + 1};
	SAY("found %d %d %d, subscribe %d", rpc_h, cmd_h, status_h, bt_gatt_subscribe(conn, &s));
}
/* Key Press is action 0xC4DD here as on the keyboard. Changes key 4 of the second layer, as the app does. */
static uint8_t next_id = 10;
static int change(uint8_t key)
{
	uint32_t zz = 0xC4DDu * 2, p1 = 0x70000u | key;
	uint8_t b[] = {0x08, (zz & 127) | 128, ((zz >> 7) & 127) | 128, zz >> 14, 0x10, (p1 & 127) | 128,
		       ((p1 >> 7) & 127) | 128, p1 >> 14, 0x18, 0};
	uint8_t q[40] = {0xAB, 0x08, next_id++, 0x2A, 0, 0x12, 0, 0x08, 1, 0x10, 3, 0x1A, sizeof(b)};
	int n = 13;

	for (int i = 0; i < sizeof(b); i++) {
		if (b[i] >= 0xAB && b[i] <= 0xAD) {
			q[n++] = 0xAC;
		}
		q[n++] = b[i];
	}
	q[4] = 13 - 5 + sizeof(b);
	q[6] = 13 - 7 + sizeof(b);
	q[n++] = 0xAD;
	got = frames = 0;
	put(rpc_h, q, n);
	for (int i = 0; i < 60 && !frames; i++) {
		k_msleep(50);
	}
	return frames;
}
static int say(uint8_t what, int ms) /* 1 keymap, 3 unsaved?, 4 save, 5 discard */
{
	uint8_t q[] = {0xAB, 0x08, next_id++, 0x2A, 0x02, what << 3, 0x01, 0xAD};

	got = frames = 0;
	put(rpc_h, q, 8);
	for (int i = 0; i < ms / 20 && !frames; i++) {
		k_msleep(20);
	}
	return frames;
}
int main(void)
{
	k_msleep(8000);
	bt_enable(NULL);
	join();
	ask("typed to, as before", keymap);
	k_msleep(21000 - (int)k_uptime_get());
	look();
	ask("not asked to edit", info);
	edit(1);
	look();
	ask("editing, device", info);
	ask("editing, keymap", keymap);
	for (int i = 0; i < 10; i++) {
		got = frames = 0;
		if (i % 4 == 0) {
			edit(1);
		}
		put(rpc_h, keymap, 8);
		k_msleep(500);
		if (!frames) {
			SAY("MISSED %d", i);
		}
	}
	SAY("ten more keymaps");
	edit(0);
	ask("done editing", info);
	edit(1);
	ask("again", keymap);
	k_msleep(6000);
	ask("silent for longer than allowed", info);
	/* Gone in the middle of an answer. */
	edit(1);
	put(rpc_h, keymap, 8);
	k_msleep(20);
	bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	k_msleep(1000);
	join();
	k_msleep(50000 - (int)k_uptime_get());
	look();
	ask("back, not asked", info);
	edit(1);
	ask("back, editing", keymap);
	edit(0);
	/* Editing again and again: every visit has to leave its place free for the next one. */
	for (int i = 1; i <= 10; i++) {
		if (conn) {
			bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		}
		k_msleep(500);
		k_sem_reset(&secure);
		scan();
		if (k_sem_take(&secure, K_SECONDS(8))) {
			SAY("visit %d: does not get in", i);
			bt_le_scan_stop();
			continue;
		}
		k_sem_give(&secure);
		join();
		edit(1);
		int a = say(1, 3000), c1 = change(4 + i), c2 = change(5 + i), u = say(3, 3000), sv = say(4, 5000);

		SAY("visit %d: keymap %d change %d %d unsaved %d save %d", i, a, c1, c2, u, sv);
		SAY("visit %d: %d answer", i, a && c1 && c2 && u && sv);
		edit(0);
	}
	/* The same, staying connected in between, as the app does for a while. */
	for (int i = 1; i <= 6; i++) {
		if (!conn) {
			break;
		}
		k_msleep(700);
		edit(1);
		int a = say(1, 3000), c = change(10 + i), sv = say(4, 5000);

		SAY("stay %d: keymap %d change %d save %d", i, a, c, sv);
		edit(0);
	}
	SAY("end");
	return 0;
}
