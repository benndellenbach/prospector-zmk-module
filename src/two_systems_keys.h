/* Taken in front of Zephyr's keys.c: room for a second pairing per computer, without ZMK making profiles of them. */
#include <zephyr/autoconf.h>
#ifdef CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS
#define TANDEM_HALVES CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS
#else
#define TANDEM_HALVES 0
#endif
#ifdef CONFIG_TANDEM_PHONE_SLOT
#define TANDEM_PHONES 1
#else
#define TANDEM_PHONES 0
#endif
enum { TANDEM_KEYS = CONFIG_BT_MAX_PAIRED * 2 - TANDEM_HALVES - TANDEM_PHONES };
#undef CONFIG_BT_MAX_PAIRED
#define CONFIG_BT_MAX_PAIRED TANDEM_KEYS
