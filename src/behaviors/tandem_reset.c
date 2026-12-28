/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

/*
 * Tandem patch 5: &tandem_reset, keys that act on the central (the dongle on a dongle
 * setup), wherever the key was pressed.
 *   action = <0>: restart the status broadcast from scratch (nothing else is touched).
 *   action = <1>: reset the central (the dongle). The halves and PCs reconnect by themselves.
 *   action = <2>: pair the second system of the computer in the selected profile (two_systems.c).
 * ZMK's own &sys_reset runs on the side the key came from, so on a dongle setup it resets
 * the half you pressed it on and can never reach the dongle. This one runs on the central.
 */

#define DT_DRV_COMPAT zmk_behavior_tandem_reset

#include <zephyr/device.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/logging/log.h>

#include <drivers/behavior.h>

#include <zmk/behavior.h>

#if IS_ENABLED(CONFIG_ZMK_STATUS_ADVERTISEMENT)
#include <zmk/status_advertisement.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define TANDEM_RESET_BROADCAST 0
#define TANDEM_RESET_CENTRAL 1
#define TANDEM_PAIR_SECOND 2

void tandem_two_systems_pair(void);

struct behavior_tandem_reset_config {
    int action;
};

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct behavior_tandem_reset_config *cfg = dev->config;

    if (cfg->action == TANDEM_RESET_CENTRAL) {
        LOG_INF("Tandem: resetting the central by key");
        sys_reboot(SYS_REBOOT_WARM);
        return ZMK_BEHAVIOR_OPAQUE;
    }

    if (cfg->action == TANDEM_PAIR_SECOND) {
#if IS_ENABLED(CONFIG_TANDEM_TWO_SYSTEMS)
        tandem_two_systems_pair();
#endif
        return ZMK_BEHAVIOR_OPAQUE;
    }

#if IS_ENABLED(CONFIG_ZMK_STATUS_ADVERTISEMENT)
    zmk_status_advertisement_restart();
#else
    LOG_INF("Tandem: status broadcast is off in this build, nothing to restart");
#endif
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_keymap_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_tandem_reset_driver_api = {
    .binding_pressed = on_keymap_binding_pressed,
    .binding_released = on_keymap_binding_released,
    .locality = BEHAVIOR_LOCALITY_CENTRAL,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .get_parameter_metadata = zmk_behavior_get_empty_param_metadata,
#endif
};

#define TANDEM_RST_INST(n)                                                                         \
    static const struct behavior_tandem_reset_config behavior_tandem_reset_config_##n = {          \
        .action = DT_INST_PROP(n, action)};                                                        \
    BEHAVIOR_DT_INST_DEFINE(n, NULL, NULL, NULL, &behavior_tandem_reset_config_##n, POST_KERNEL,   \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_tandem_reset_driver_api);

DT_INST_FOREACH_STATUS_OKAY(TANDEM_RST_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
