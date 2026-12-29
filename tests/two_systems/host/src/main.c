/*
 * The other side in this test. Device 1 and 2 are the two systems of one computer: the same Bluetooth address,
 * each with its own pairing, never on at the same time. Device 3 is the phone, on for the whole test.
 * check.py reads what they print. With DUO set there is a second such computer, devices 6 and 7, and a stranger,
 * device 8; the phone then asks for the pairings as Tandem does. check_duo.py reads that.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
unsigned int bsim_args_get_global_device_nbr(void);

#define SAY(...) do { printf("HOST %d %7lld ", me, k_uptime_get()); printf(__VA_ARGS__); printf("\n"); } while (0)
#define TURN 9000

static int me;
static struct bt_conn *conn;
static bool on, busy, paired;
static bt_addr_le_t keyboard;
static const char *look_for;
static K_SEM_DEFINE(secure, 0, 1);
static K_SEM_DEFINE(found, 0, 1);
static uint16_t report;

static bool name_is(struct bt_data *d, void *hit)
{
	if (d->type == BT_DATA_NAME_COMPLETE && d->data_len == strlen(look_for) &&
	    !memcmp(d->data, look_for, d->data_len)) {
		*(bool *)hit = true;
	}
	return true;
}
static void go(const bt_addr_le_t *addr)
{
	bt_le_scan_stop();
	busy = true;
	if (bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN, BT_LE_CONN_PARAM_DEFAULT, &conn)) {
		busy = false;
	}
}
static void device(const bt_addr_le_t *addr, int8_t rssi, uint8_t type, struct net_buf_simple *b)
{
	bool hit = false;

	if (!on || busy || conn) {
		return;
	}
	if (paired) {
		/* As a computer does: only the address it knows. */
		if (type == BT_GAP_ADV_TYPE_ADV_IND && bt_addr_le_eq(addr, &keyboard)) {
			go(addr);
		}
		return;
	}
	bt_data_parse(b, name_is, &hit);
	if (hit) {
		bt_addr_le_copy(&keyboard, addr);
		go(addr);
	}
}
static void scan(void) { bt_le_scan_start(BT_LE_SCAN_ACTIVE, device); }
static void on_conn(struct bt_conn *c, uint8_t err)
{
	busy = false;
	if (err) {
		SAY("connect failed 0x%02x", err);
		bt_conn_unref(conn);
		conn = NULL;
		return;
	}
	bt_conn_set_security(c, BT_SECURITY_L2);
}
static void on_sec(struct bt_conn *c, bt_security_t l, enum bt_security_err e)
{
	if (e) {
		SAY("SECURITY FAILED %d", e);
	} else {
		k_sem_give(&secure);
	}
}
static void off_conn(struct bt_conn *c, uint8_t r)
{
	SAY("left 0x%02x", r);
	bt_conn_unref(conn);
	conn = NULL;
	if (on) {
		SAY("DROPPED");
		scan();
	}
}
BT_CONN_CB_DEFINE(cb) = {.connected = on_conn, .disconnected = off_conn, .security_changed = on_sec};

static void done_pairing(struct bt_conn *c, bool bonded) { SAY("paired, kept %d", bonded); paired = true; }
static struct bt_conn_auth_info_cb info = {.pairing_complete = done_pairing};

static uint8_t disc(struct bt_conn *c, const struct bt_gatt_attr *a, struct bt_gatt_discover_params *p)
{
	if (a && !report) {
		report = ((const struct bt_gatt_chrc *)a->user_data)->value_handle;
	}
	k_sem_give(&found);
	return BT_GATT_ITER_STOP;
}
static uint8_t on_key(struct bt_conn *c, struct bt_gatt_subscribe_params *p, const void *d, uint16_t n)
{
	static uint8_t was[8];
	const uint8_t *k = d;

	for (int i = 2; k && i < n && i < 8; i++) {
		if (k[i] && !memchr(was + 2, k[i], 6)) {
			SAY("key %c", 'A' + k[i] - 4);
		}
	}
	if (k) {
		memcpy(was, k, MIN(n, 8));
	}
	return BT_GATT_ITER_CONTINUE;
}
static bool join(int ms)
{
	static struct bt_gatt_subscribe_params s;
	static struct bt_gatt_discover_params d;
	static const struct bt_uuid_16 u = BT_UUID_INIT_16(BT_UUID_HIDS_REPORT_VAL);

	on = true;
	k_sem_reset(&secure);
	scan();
	int64_t t = k_uptime_get();

	while (k_sem_take(&secure, K_MSEC(200))) {
		if (k_uptime_get() - t > ms) {
			SAY("NOT CONNECTED");
			return false;
		}
		if (!busy && !conn) {
			bt_le_scan_stop();
			scan();
		}
	}
	SAY("connected after %lld", k_uptime_get() - t);
	if (!report) {
		d = (struct bt_gatt_discover_params){.uuid = &u.uuid, .func = disc, .start_handle = 1,
						     .end_handle = 0xffff, .type = BT_GATT_DISCOVER_CHARACTERISTIC};
		k_sem_reset(&found);
		bt_gatt_discover(conn, &d);
		k_sem_take(&found, K_SECONDS(5));
	}
	if (s.value_handle) {
		bt_gatt_unsubscribe(conn, &s);
		k_msleep(100);
	}
	s = (struct bt_gatt_subscribe_params){.notify = on_key, .value = BT_GATT_CCC_NOTIFY,
					      .value_handle = report, .ccc_handle = report + 1};
	SAY("listening %d", bt_gatt_subscribe(conn, &s));
	return true;
}
static void off(void)
{
	on = false;
	bt_le_scan_stop();
	SAY("off");
	if (conn) {
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_POWER_OFF);
	}
}
static void until(int64_t t) { k_msleep(MAX(0, t - k_uptime_get())); }
static void keep(const struct bt_bond_info *b, void *p) { bt_addr_le_copy(&keyboard, &b->addr); paired = true; }

/* ---- two such computers ---- */

static uint16_t command, status;
static K_SEM_DEFINE(answered, 0, 1);
static uint8_t disc_tandem(struct bt_conn *c, const struct bt_gatt_attr *a, struct bt_gatt_discover_params *p)
{
	static const struct bt_uuid_128 u[] = {
		BT_UUID_INIT_128(BT_UUID_128_ENCODE(0x7d1e0004, 0x7a11, 0x4e5b, 0x9c3d, 0x54616e64656d)),
		BT_UUID_INIT_128(BT_UUID_128_ENCODE(0x7d1e0005, 0x7a11, 0x4e5b, 0x9c3d, 0x54616e64656d))};

	if (!a) {
		k_sem_give(&answered);
		return BT_GATT_ITER_STOP;
	}
	const struct bt_gatt_chrc *ch = a->user_data;

	if (!bt_uuid_cmp(ch->uuid, &u[0].uuid)) {
		status = ch->value_handle;
	} else if (!bt_uuid_cmp(ch->uuid, &u[1].uuid)) {
		command = ch->value_handle;
	}
	return BT_GATT_ITER_CONTINUE;
}
static void wrote(struct bt_conn *c, uint8_t err, struct bt_gatt_write_params *p)
{
	if (err) {
		SAY("REFUSED 0x%02x", err);
	}
	k_sem_give(&answered);
}
static void tell(uint8_t what, uint8_t value)
{
	static struct bt_gatt_write_params w;
	static uint8_t b[2];

	b[0] = what;
	b[1] = value;
	w = (struct bt_gatt_write_params){.func = wrote, .handle = command, .data = b, .length = 2};
	SAY("tell %d 0x%02x", what, value);
	k_sem_reset(&answered);
	bt_gatt_write(conn, &w);
	k_sem_take(&answered, K_SECONDS(3));
}
static uint8_t got(struct bt_conn *c, uint8_t err, struct bt_gatt_read_params *p, const void *d, uint16_t n)
{
	const uint8_t *v = d;

	if (v && n >= 14) {
		SAY("status A %02x B %02x now %02x pairing %02x left %d", v[9], v[10], v[11], v[12], v[13]);
	} else if (v || err) {
		SAY("STATUS SHORT %d %d", n, err);
	}
	k_sem_give(&answered);
	return BT_GATT_ITER_STOP;
}
static void ask(void)
{
	static struct bt_gatt_read_params r;

	r = (struct bt_gatt_read_params){.func = got, .handle_count = 1, .single.handle = status};
	k_sem_reset(&answered);
	bt_gatt_read(conn, &r);
	k_sem_take(&answered, K_SECONDS(3));
}
static void forget(void)
{
	bt_unpair(BT_ID_DEFAULT, &keyboard);
	paired = false;
	SAY("forgot the keyboard");
}
#define DUO_TURN 8000
#define DUO_TURNS 16
/* Whose turn it is: the systems of both computers, one after the other. */
static const uint8_t order[4] = {1, 6, 2, 7};

static void phone(bool again)
{
	static struct bt_gatt_discover_params d;
	int64_t from = 50000;

	until(again ? 300 : 11000);
	join(20000);
	d = (struct bt_gatt_discover_params){.func = disc_tandem, .start_handle = 1, .end_handle = 0xffff,
					     .type = BT_GATT_DISCOVER_CHARACTERISTIC};
	k_sem_reset(&answered);
	bt_gatt_discover(conn, &d);
	k_sem_take(&answered, K_SECONDS(10));
	SAY("command %d status %d", command != 0, status != 0);
	if (again) {
		from = 3000;
	} else {
		until(26000);
		tell(7, 0x12);
		k_msleep(300);
		ask();
		until(35500);
		ask();
		tell(7, 0x10);
		until(46000);
		ask();
	}
	for (int i = 0; i < DUO_TURNS; i++) {
		until(from + i * DUO_TURN);
		tell(1, order[i % 4] == 1 || order[i % 4] == 2 ? 0 : 2);
		until(from + i * DUO_TURN + 7000);
		ask();
	}
	if (again) {
		return;
	}
	/* 178 s. Only B of the first computer is forgotten: A comes back, B does not, then B is paired again. */
	from += DUO_TURNS * DUO_TURN;
	until(from);
	tell(1, 0);
	k_msleep(300);
	tell(8, 0x10);
	k_msleep(500);
	ask();
	until(from + 16000);
	tell(7, 0x10);
	until(from + 25000);
	ask();
	/* The same for A. */
	tell(8, 0x00);
	k_msleep(500);
	ask();
	until(from + 32000);
	tell(7, 0x00);
	until(from + 41000);
	ask();
	/* A stranger, then nobody at all. */
	tell(7, 0x10);
	until(from + 50000);
	ask();
	tell(7, 0x10);
	until(from + 73000);
	ask();
	/* The phone itself, an empty profile, a profile there is none of. */
	tell(7, 0x13);
	k_msleep(500);
	ask();
	tell(7, 0x14);
	/* Asking takes the old pairing away, so pair it again for the next run. */
	until(from + 75000);
	tell(7, 0x10);
	until(from + 84000);
	ask();
	SAY("end");
}
static void duo(bool again)
{
	int64_t from = again ? 3000 : 50000;
	int slot = 0;

	if (me == 3) {
		phone(again);
		return;
	}
	if (me == 8) {
		if (!again) {
			until(50000 + DUO_TURNS * DUO_TURN + 42000);
			join(6000);
			k_msleep(2000);
			off();
		}
		until(1000000);
		return;
	}
	if (!again) {
		if (me == 1) {
			until(2000);
			join(8000);
			until(20000);
		} else if (me == 6) {
			until(16500);
			join(7000);
			until(25500);
		} else if (me == 7) {
			until(27000);
			join(8000);
			until(48000);
		} else {
			until(37000);
			join(8000);
			until(48000);
		}
		off();
	}
	while (order[slot] != me) {
		slot++;
	}
	/* A turn is a start of 1 s, then the system runs until its computer restarts into the other one. */
	for (int i = slot; i < DUO_TURNS; i += 4) {
		until(from + i * DUO_TURN + 1000);
		SAY("turn %d", i);
		join(DUO_TURN - 2000);
		until(from + MIN(i + 2, DUO_TURNS) * DUO_TURN);
		off();
	}
	if (again || me > 2) {
		return;
	}
	from += DUO_TURNS * DUO_TURN;
	if (me == 1) {
		until(from + 1500);
		SAY("A alone");
		join(4000);
		until(from + 8000);
		off();
		until(from + 26500);
		SAY("A is forgotten");
		join(3000);
		off();
		forget();
		until(from + 32500);
		join(6000);
		until(from + 40000);
		off();
	} else {
		until(from + 9000);
		SAY("B is forgotten");
		join(3000);
		off();
		forget();
		until(from + 17000);
		join(6000);
		until(from + 24500);
		off();
		until(from + 27000 + 3000);
		SAY("B alone");
		join(1800);
		off();
		until(from + 74000);
		forget();
		until(from + 76000);
		join(6000);
		until(from + 85000);
		off();
	}
}

int main(void)
{
	me = bsim_args_get_global_device_nbr();
	/* Devices 1 and 2 share it on purpose. */
	bt_addr_le_t mine = {.type = BT_ADDR_LE_RANDOM, .a = {{me == 2 ? 1 : me == 7 ? 6 : me, 2, 3, 4, 5, 0xC6}}};
	uint8_t secret[16] = {me, 7, 7, 7};
	size_t n = 1;

	int e = bt_id_create(&mine, IS_ENABLED(CONFIG_BT_PRIVACY) ? secret : NULL);

	e |= bt_enable(NULL);
	settings_load();
	bt_conn_auth_info_cb_register(&info);
	bt_id_get(&mine, &n);
	bt_foreach_bond(BT_ID_DEFAULT, keep, NULL);
	SAY("start %d, my address ends in %02x, %s", e, mine.a.val[0], paired ? "already paired" : "new");
	bool again = paired;

	look_for = me == 2 || me >= 7 ? "Test Dongle B" : "Test Dongle";
	if (getenv("DUO")) {
		duo(again);
		return 0;
	}
	if (me == 3) {
		until(again ? 500 : 11000);
		join(20000);
		until(1000000);
	}
	int64_t from = 0;

	if (!again) {
		if (me == 1) {
			until(2000);
			join(8000);
			until(20000);
			off();
		} else {
			/* Not asked yet: must not get in. */
			until(20500);
			on = true;
			scan();
			k_msleep(1200);
			SAY("%s", conn || busy ? "GOT IN TOO EARLY" : "nothing to pair with yet");
			on = false;
			bt_le_scan_stop();
			until(22500);
			join(9000);
			until(32000);
			off();
		}
		from = 32000;
	}
	if (getenv("CUT")) {
		/* The power goes without a goodbye: first under the second system, then under the first. */
		until(me == 2 ? 1000 : 10000);
		SAY("turn");
		join(9000);
		until(me == 2 ? 9000 : 22000);
		SAY("power cut");
		irq_lock(); /* its radio answers nothing any more */
		k_busy_wait(60000000);
	}
	/* Restarting into the other system, over and over. Each turn is a start of 1 s, then it runs. */
	for (int i = 0; i < 20; i++) {
		if (i % 2 != me - 1) {
			continue;
		}
		until(from + i * TURN + 1000);
		SAY("turn %d", i);
		join(TURN - 2000);
		until(from + (i + 1) * TURN);
		off();
	}
	SAY("end");
	return 0;
}
