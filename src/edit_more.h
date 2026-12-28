/*
 * Put in front of ZMK's combo.c and keymap.c (compiler option -include, see CMakeLists.txt): the few
 * calls named here go to edit_more.c, the rest of both files is ZMK's own.
 */
#pragma once

#ifndef _ASMLANGUAGE
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/sensors.h>

int tandem_combo_invoke(const struct zmk_behavior_binding *stock,
			struct zmk_behavior_binding_event event, bool pressed);
const struct device *tandem_turn_device(const char *name);
int tandem_turn_accept(struct zmk_behavior_binding *stock, struct zmk_behavior_binding_event event,
		       const struct zmk_sensor_config *config, size_t size,
		       const struct zmk_sensor_channel_data *data);
int tandem_turn_process(struct zmk_behavior_binding *stock, struct zmk_behavior_binding_event event,
			enum behavior_sensor_binding_process_mode mode);

#if defined(TANDEM_IN_COMBO)
#define zmk_behavior_invoke_binding tandem_combo_invoke
#elif defined(TANDEM_IN_KEYMAP)
#define zmk_behavior_get_binding tandem_turn_device
#define behavior_sensor_keymap_binding_accept_data tandem_turn_accept
#define behavior_sensor_keymap_binding_process tandem_turn_process
#endif
#endif
