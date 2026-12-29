/* The simulated keyboard has no batteries. */
#include <zmk/events/battery_state_changed.h>
uint8_t zmk_battery_state_of_charge(void) { return 50; }
ZMK_EVENT_IMPL(zmk_peripheral_battery_state_changed);
