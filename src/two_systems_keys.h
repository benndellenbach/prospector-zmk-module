/* Taken in front of Zephyr's keys.c: room for one more pairing, without ZMK making a profile of it. */
#include <zephyr/autoconf.h>
enum { TANDEM_KEYS = CONFIG_BT_MAX_PAIRED + 1 };
#undef CONFIG_BT_MAX_PAIRED
#define CONFIG_BT_MAX_PAIRED TANDEM_KEYS
