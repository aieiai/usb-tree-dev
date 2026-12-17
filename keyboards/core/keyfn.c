#include "keyfn.h"

#include "kbd_config.h"
#include "keymap.h"
#include "rgb_effect.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "os_config.h"

#define TAG "fn: "
#define FN_QUEUE_LEN 32
#define FN_LAYER_NONE 0xFFU
#define FN_LIGHT_BRI_STEP (16U)
#define FN_LIGHT_SPEED_STEP (16U)

typedef struct {
    uint32_t code;
    uint8_t ki;
    uint8_t rsv[3];
} __attribute__((aligned(4))) fn_evt_t;

static TaskHandle_t thread_handle_fn = NULL;
static QueueHandle_t queue_fn = NULL;

/* Fn 层栈：每个物理 Fn 键按下时压入目标层，抬起时移除对应层。 */
static uint8_t s_hold_layer[KBD_KEY_MAX];
static uint8_t s_layer_stack[KBD_KEY_MAX];
static uint8_t s_layer_depth = 0U;

/* 灯光开关关闭前的亮度，用于再次开启时恢复。 */
static uint8_t s_saved_brightness = 0U;

static uint8_t _fn_layer_norm(uint16_t co)
{
    uint8_t layer;

    if (co > 0xFFU) {
        return FN_LAYER_NONE;
    }
    if ((co >= (uint16_t)KC_FN0) && (co <= (uint16_t)KC_FN7)) {
        layer = (uint8_t)(co - (uint16_t)KC_FN0);
    } else {
        layer = (uint8_t)co;
    }
    return (layer < KBD_MAP_MAX) ? layer : FN_LAYER_NONE;
}

static void _fn_layer_apply(void)
{
    uint8_t layer = (s_layer_depth != 0U) ? s_layer_stack[s_layer_depth - 1U] : KEYMAP_LAYER_NONE;

    keymap_set_layer_override(layer);
}

static void _fn_layer_enter(uint8_t ki, uint8_t layer)
{
    if ((ki >= KBD_KEY_MAX) || (layer == FN_LAYER_NONE)) {
        return;
    }
    if (s_hold_layer[ki] != FN_LAYER_NONE) {
        return;
    }
    if (s_layer_depth >= KBD_KEY_MAX) {
        return;
    }

    s_hold_layer[ki] = layer;
    s_layer_stack[s_layer_depth] = layer;
    s_layer_depth++;
    _fn_layer_apply();
    printf(TAG "enter: ki=%u layer=%u depth=%u\r\n", (unsigned)ki, (unsigned)layer, (unsigned)s_layer_depth);
}

static void _fn_layer_exit(uint8_t ki)
{
    uint8_t layer;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    layer = s_hold_layer[ki];
    if (layer == FN_LAYER_NONE) {
        return;
    }

    s_hold_layer[ki] = FN_LAYER_NONE;
    for (uint8_t i = s_layer_depth; i > 0U; i--) {
        if (s_layer_stack[i - 1U] == layer) {
            for (uint8_t j = (uint8_t)(i - 1U); (j + 1U) < s_layer_depth; j++) {
                s_layer_stack[j] = s_layer_stack[j + 1U];
            }
            s_layer_depth--;
            break;
        }
    }
    _fn_layer_apply();
    printf(TAG "exit: ki=%u layer=%u depth=%u\r\n", (unsigned)ki, (unsigned)layer, (unsigned)s_layer_depth);
}

static uint8_t _fn_light_step(uint8_t cur, uint16_t co, uint8_t def_step, bool up)
{
    uint16_t step = (co == 0U) ? (uint16_t)def_step : co;
    uint32_t value;

    if (up) {
        value = (uint32_t)cur + (uint32_t)step;
    } else {
        value = ((uint32_t)cur > (uint32_t)step) ? ((uint32_t)cur - (uint32_t)step) : 0U;
    }
    return (value > 255U) ? 255U : (uint8_t)value;
}

static uint8_t _fn_light_clamp(uint16_t co)
{
    return (co > 255U) ? 255U : (uint8_t)co;
}

static void _fn_light_exec(uint8_t act, uint16_t co)
{
    switch (act) {
        case FNL_MODE_NEXT:
            rgb_effect_step_mode(1);
            break;

        case FNL_MODE_PREV:
            rgb_effect_step_mode(-1);
            break;

        case FNL_MODE_SET:
            if (co < (uint16_t)RGB_EFFECT_COUNT) {
                rgb_effect_set_mode((rgb_effect_id_t)co);
            }
            break;

        case FNL_BRI_UP:
            rgb_effect_set_brightness(_fn_light_step(rgb_effect_get_brightness(), co, FN_LIGHT_BRI_STEP, true));
            break;

        case FNL_BRI_DOWN:
            rgb_effect_set_brightness(_fn_light_step(rgb_effect_get_brightness(), co, FN_LIGHT_BRI_STEP, false));
            break;

        case FNL_BRI_SET:
            rgb_effect_set_brightness(_fn_light_clamp(co));
            break;

        case FNL_SPEED_UP:
            rgb_effect_set_speed(_fn_light_step(rgb_effect_get_speed(), co, FN_LIGHT_SPEED_STEP, true));
            break;

        case FNL_SPEED_DOWN:
            rgb_effect_set_speed(_fn_light_step(rgb_effect_get_speed(), co, FN_LIGHT_SPEED_STEP, false));
            break;

        case FNL_SPEED_SET:
            rgb_effect_set_speed(_fn_light_clamp(co));
            break;

        case FNL_POWER_TOGGLE: {
            uint8_t cur = rgb_effect_get_brightness();

            if (cur != 0U) {
                s_saved_brightness = cur;
                rgb_effect_set_brightness(0U);
            } else {
                uint8_t restore = (s_saved_brightness != 0U) ? s_saved_brightness : (uint8_t)RGB_EFFECT_DEFAULT_BRIGHTNESS;
                rgb_effect_set_brightness(restore);
            }
            break;
        }

        default:
            break;
    }
}

static void _fn_process(const fn_evt_t *evt)
{
    rotkc_t kc = { .code = evt->code };

    if (kc.ty != KCT_FN) {
        return;
    }

    switch (kc.fn.sy) {
        case FN_LIGHT:
            _fn_light_exec((uint8_t)kc.fn.fy, kc.fn.co);
            break;

        case FN_BT:
        case FN_RADIO:
        case FN_DISP:
        case FN_SHCT:
        default:
            /* 无线/显示/快捷键依赖对应子系统，接入后在此分发。 */
            break;
    }
}

static void _fn_enqueue(uint8_t ki, const rotkc_t *pkc)
{
    fn_evt_t evt;

    if (queue_fn == NULL) {
        return;
    }

    evt.code = pkc->code;
    evt.ki = ki;
    evt.rsv[0] = 0U;
    evt.rsv[1] = 0U;
    evt.rsv[2] = 0U;

    if (xPortIsInsideInterrupt() != pdFALSE) {
        BaseType_t higherPriorityTaskWoken = pdFALSE;

        (void)xQueueSendFromISR(queue_fn, &evt, &higherPriorityTaskWoken);
        if (thread_handle_fn != NULL) {
            vTaskNotifyGiveFromISR(thread_handle_fn, &higherPriorityTaskWoken);
        }
        portYIELD_FROM_ISR(higherPriorityTaskWoken);
    } else {
        (void)xQueueSend(queue_fn, &evt, 0);
        if (thread_handle_fn != NULL) {
            (void)xTaskNotifyGive(thread_handle_fn);
        }
    }
}

static void _thread_entry_fn(void *arg)
{
    (void)arg;
    fn_evt_t evt;

    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        while (pdPASS == xQueueReceive(queue_fn, &evt, 0)) {
            _fn_process(&evt);
        }
    }
}

void keyfn_on_press(uint8_t ki, const rotkc_t *pkc)
{
    if ((pkc == NULL) || (ki >= KBD_KEY_MAX) || (pkc->ty != KCT_FN)) {
        return;
    }

    if (pkc->fn.sy == FN_KEY) {
        _fn_layer_enter(ki, _fn_layer_norm(pkc->fn.co));
        return;
    }

    _fn_enqueue(ki, pkc);
}

void keyfn_on_release(uint8_t ki, const rotkc_t *pkc)
{
    if ((pkc == NULL) || (pkc->ty != KCT_FN)) {
        return;
    }

    if (pkc->fn.sy == FN_KEY) {
        _fn_layer_exit(ki);
    }
}

rotsta_t keyfn_init(void)
{
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        s_hold_layer[ki] = FN_LAYER_NONE;
    }
    s_layer_depth = 0U;
    s_saved_brightness = 0U;
    keymap_set_layer_override(KEYMAP_LAYER_NONE);

    if (queue_fn == NULL) {
        queue_fn = xQueueCreate(FN_QUEUE_LEN, sizeof(fn_evt_t));
        if (queue_fn == NULL) {
            printf(TAG "queue create failed\r\n");
            return rotsta_fail;
        }
    }

    if (NULL == thread_handle_fn) {
        if (pdPASS != xTaskCreate(_thread_entry_fn, "thread_fn", THREAD_STACK_FN, NULL, THREAD_PRIORITY_FN, &thread_handle_fn)) {
            thread_handle_fn = NULL;
            return rotsta_fail;
        }
    }

    return rotsta_success;
}
