/*
 * SPDX-License-Identifier: MIT
 *
 * Edge scrolling for round trackpads. The driver reports where the finger is (ABS X, Y, Z); this turns
 * it into pointer movement. A finger that starts on the rim scrolls instead, until it is lifted: down
 * along the left or right side scrolls down, along the top or bottom it scrolls sideways, and going
 * on round the rim goes on scrolling. A short touch is a click, which the pad cannot do itself in
 * this mode. Runs on the half with the pad, so only finished steps go over the air.
 */
#define DT_DRV_COMPAT tandem_input_processor_edge_scroll

#include <stdlib.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <drivers/input_processor.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

enum touch { TOUCH_NONE, TOUCH_MOVE, TOUCH_SCROLL, TOUCH_SCROLL_SIDE };

struct es_config {
    int16_t cx, cy, rx, ry;
    uint8_t rim;
    int16_t step;
    bool invert, no_side;
    uint8_t speed;
    uint16_t tap_ms, tap_travel;
};

struct es_data {
    enum touch touch;
    int32_t x, y;           /* this packet */
    int32_t last_x, last_y; /* the one before */
    int32_t rem_x, rem_y, rem_scroll;
    int32_t travel;
    int8_t way; /* +1 when going round clockwise is "down" (or "right") */
    int64_t since;
};

/* Whole steps out of [value]/[div], the rest kept for the next time. */
static int32_t take(int32_t *rem, int32_t value, int32_t div) {
    int32_t sum = *rem + value;
    int32_t steps = sum / div;

    *rem = sum - steps * div;
    return steps;
}

/* Position from the middle, on a circle of 1000. */
static void place(const struct es_config *cfg, int32_t x, int32_t y, int32_t *px, int32_t *py) {
    *px = (x - cfg->cx) * 1000 / cfg->rx;
    *py = (y - cfg->cy) * 1000 / cfg->ry;
}

static void begin(const struct es_config *cfg, struct es_data *d) {
    int32_t px, py;
    int32_t inner = 1000 - cfg->rim * 10;

    place(cfg, d->x, d->y, &px, &py);
    d->last_x = d->x;
    d->last_y = d->y;
    d->rem_x = d->rem_y = d->rem_scroll = d->travel = 0;
    d->since = k_uptime_get();
    if (cfg->rim == 0 || px * px + py * py < inner * inner) {
        d->touch = TOUCH_MOVE;
    } else if (abs(px) >= abs(py) || cfg->no_side) {
        /* y grows downwards, so on the right clockwise is down; on the left it is up. */
        d->touch = TOUCH_SCROLL;
        d->way = px >= 0 ? 1 : -1;
    } else {
        /* Along the top clockwise is to the right, along the bottom to the left. */
        d->touch = TOUCH_SCROLL_SIDE;
        d->way = py < 0 ? 1 : -1;
    }
}

/* How far the finger went round the pad, clockwise, in the pad's units. */
static int32_t round_by(const struct es_config *cfg, const struct es_data *d) {
    int32_t ax, ay, bx, by;

    place(cfg, d->last_x, d->last_y, &ax, &ay);
    place(cfg, d->x, d->y, &bx, &by);

    int32_t far = MAX(MAX(abs(bx), abs(by)), 300);

    return (ax * (by - ay) - ay * (bx - ax)) / far * cfg->ry / 1000;
}

static void as_rel(struct input_event *event, uint16_t code, int32_t value) {
    event->type = INPUT_EV_REL;
    event->code = code;
    event->value = value;
}

static int es_handle_event(const struct device *dev, struct input_event *event, uint32_t param1,
                           uint32_t param2, struct zmk_input_processor_state *state) {
    const struct es_config *cfg = dev->config;
    struct es_data *d = dev->data;

    if (event->type != INPUT_EV_ABS) {
        return ZMK_INPUT_PROC_CONTINUE;
    }

    /* X and Y come first and Z ends the packet, so nothing is sent before the packet is whole. */
    if (event->code == INPUT_ABS_X) {
        d->x = event->value;
        return ZMK_INPUT_PROC_STOP;
    }
    if (event->code == INPUT_ABS_Y) {
        d->y = event->value;
        return ZMK_INPUT_PROC_STOP;
    }
    if (event->code != INPUT_ABS_Z) {
        return ZMK_INPUT_PROC_STOP;
    }

    if (event->value == 0) {
        bool tap = d->touch != TOUCH_NONE && cfg->tap_ms > 0 &&
                   k_uptime_get() - d->since < cfg->tap_ms && d->travel < cfg->tap_travel;

        d->touch = TOUCH_NONE;
        if (tap) {
            input_report_key(event->dev, INPUT_BTN_0, 1, true, K_NO_WAIT);
            input_report_key(event->dev, INPUT_BTN_0, 0, true, K_NO_WAIT);
        }
        return ZMK_INPUT_PROC_STOP;
    }

    if (d->touch == TOUCH_NONE) {
        begin(cfg, d);
        return ZMK_INPUT_PROC_STOP;
    }

    int32_t dx = d->x - d->last_x, dy = d->y - d->last_y;
    int32_t move_x = 0, move_y = 0, steps = 0;

    d->travel += abs(dx) + abs(dy);
    if (d->touch == TOUCH_MOVE) {
        move_x = take(&d->rem_x, dx * cfg->speed, 100);
        move_y = take(&d->rem_y, dy * cfg->speed, 100);
    } else {
        steps = take(&d->rem_scroll, round_by(cfg, d) * d->way, cfg->step);
    }
    d->last_x = d->x;
    d->last_y = d->y;

    if (d->touch == TOUCH_MOVE) {
        if (move_x == 0 && move_y == 0) {
            return ZMK_INPUT_PROC_STOP;
        }
        /* Two values out of one event: X goes ahead by itself, Y ends the report. */
        if (move_x != 0) {
            if (move_y == 0) {
                as_rel(event, INPUT_REL_X, move_x);
                return ZMK_INPUT_PROC_CONTINUE;
            }
            input_report_rel(event->dev, INPUT_REL_X, move_x, false, K_NO_WAIT);
            input_report_rel(event->dev, INPUT_REL_Y, move_y, true, K_NO_WAIT);
            return ZMK_INPUT_PROC_STOP;
        }
        as_rel(event, INPUT_REL_Y, move_y);
        return ZMK_INPUT_PROC_CONTINUE;
    }

    if (steps == 0) {
        return ZMK_INPUT_PROC_STOP;
    }
    /* A wheel counts up as positive, sideways counts right as positive. */
    if (d->touch == TOUCH_SCROLL) {
        as_rel(event, INPUT_REL_WHEEL, cfg->invert ? steps : -steps);
    } else {
        as_rel(event, INPUT_REL_HWHEEL, cfg->invert ? -steps : steps);
    }
    return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api es_api = {.handle_event = es_handle_event};

#define ES_INST(n)                                                                                 \
    static struct es_data es_data_##n;                                                             \
    static const struct es_config es_config_##n = {                                                \
        .cx = DT_INST_PROP(n, center_x),                                                           \
        .cy = DT_INST_PROP(n, center_y),                                                           \
        .rx = DT_INST_PROP(n, radius_x),                                                           \
        .ry = DT_INST_PROP(n, radius_y),                                                           \
        .rim = DT_INST_PROP(n, rim_percent),                                                       \
        .step = DT_INST_PROP(n, scroll_step),                                                      \
        .invert = DT_INST_PROP(n, invert_scroll),                                                  \
        .no_side = DT_INST_PROP(n, no_horizontal),                                                 \
        .speed = DT_INST_PROP(n, speed_percent),                                                   \
        .tap_ms = DT_INST_PROP(n, tap_ms),                                                         \
        .tap_travel = DT_INST_PROP(n, tap_travel),                                                 \
    };                                                                                             \
    BUILD_ASSERT(DT_INST_PROP(n, scroll_step) > 0 && DT_INST_PROP(n, radius_x) > 0 &&              \
                     DT_INST_PROP(n, radius_y) > 0 && DT_INST_PROP(n, rim_percent) < 100,          \
                 "edge scroll: steps and radius above 0, rim below 100");                          \
    DEVICE_DT_INST_DEFINE(n, NULL, NULL, &es_data_##n, &es_config_##n, POST_KERNEL,                \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &es_api);

DT_INST_FOREACH_STATUS_OKAY(ES_INST)
