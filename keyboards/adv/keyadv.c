/**
 * @Author:
 * @Brief:  key advanced.
 * @Date:   2024/07/02
 */
#include "keyadv.h"
#include "keyadv_int.h"
#include "db.h"

#include "keyref.h"
#include "keyrpt.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "os_config.h"
#include "rotatomic.h"

#define TAG "adv: "

#define ADV_EVT_Q_LEN (512U)
#define ADV_ACT_Q_LEN (128U)
#define ADV_OUT_MAX   (64U)
#define ADV_OWNER_NONE (0xFFU)

typedef struct {
    uint32_t code;
    uint8_t  cnt;
    uint8_t  rsv;
} adv_out_t;


typedef struct {
    adv_evt_t evt_q[ADV_EVT_Q_LEN];
    volatile uint32_t evt_head;
    volatile uint32_t evt_tail;

    adv_act_t act_q[ADV_ACT_Q_LEN];
    volatile uint32_t act_head;
    volatile uint32_t act_tail;
    uint32_t act_seen;

    volatile uint8_t reset_req;
    volatile uint8_t fault;
    volatile uint8_t cfg_req;
    volatile uint8_t adv_alive;
    /* core-visible: the adv thread currently needs normal-key context. */
    volatile uint8_t ctx_need;

    uint8_t epoch;
    uint8_t owner[KBD_KEY_MAX];

    /* core-only output tracking */
    adv_out_t out[ADV_OUT_MAX];
    uint8_t out_cnt;
} adv_ctx_t;


volatile uint8_t g_adv_epoch;

static TaskHandle_t thread_handle_adv = NULL;
static adv_ctx_t adv_ctx;

static uint8_t _emit_basic(const rotkc_t *pkc, bool down)
{
    switch (pkc->ty) {
        case KCT_KBD: {
            uint8_t co = (uint8_t)pkc->kbd.co;

            if ((co == KC_NONE) || (co == KC_UNDEFINED)) {
                return 0U;
            }
            if (down) {
                if (keyref_inc(co)) {
                    keyrpt_kbd_add(co);
                    return ADV_DIRTY_KBD;
                }
            }
            else if (keyref_dec(co)) {
                keyrpt_kbd_del(co);
                return ADV_DIRTY_KBD;
            }
            return 0U;
        }

        case KCT_SYS: {
            uint8_t sc = (uint8_t)pkc->sys.co;

            if (!_SYS_VALID(sc)) {
                return 0U;
            }
            if (down) {
                keyrpt_sys_add(sc);
            }
            else {
                keyrpt_sys_del(sc);
            }
            return ADV_DIRTY_SYS;
        }

        case KCT_CSM: {
            uint16_t cc = pkc->csm.co;

            if (cc == 0U) {
                return 0U;
            }
            if (down) {
                keyrpt_csm_add(cc);
            }
            else {
                keyrpt_csm_del(cc);
            }
            return ADV_DIRTY_CSM;
        }

        default:
            return 0U;
    }
}

static adv_out_t *_out_find(uint32_t code)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    for (uint8_t i = 0U; i < p_ctx->out_cnt; i++) {
        if (p_ctx->out[i].code == code) {
            return &p_ctx->out[i];
        }
    }
    return NULL;
}

static bool _out_track_down(uint32_t code)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    adv_out_t *p_out = _out_find(code);

    if (p_out != NULL) {
        if (p_out->cnt < 0xFFU) {
            p_out->cnt++;
        }
        return true;
    }
    if (p_ctx->out_cnt >= ADV_OUT_MAX) {
        return false;
    }
    p_ctx->out[p_ctx->out_cnt].code = code;
    p_ctx->out[p_ctx->out_cnt].cnt = 1U;
    p_ctx->out_cnt++;
    return true;
}

static bool _out_track_up(uint32_t code, uint8_t *left)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    adv_out_t *p_out = _out_find(code);

    if ((p_out == NULL) || (p_out->cnt == 0U)) {
        return false;
    }

    p_out->cnt--;
    if (left != NULL) {
        *left = p_out->cnt;
    }
    if (p_out->cnt == 0U) {
        p_ctx->out_cnt--;
        *p_out = p_ctx->out[p_ctx->out_cnt];
        memset(&p_ctx->out[p_ctx->out_cnt], 0, sizeof(p_ctx->out[p_ctx->out_cnt]));
    }
    return true;
}

static uint8_t _apply_down(const rotkc_t *pkc)
{
    if (!_out_track_down(pkc->code)) {
        rotaomc_write(adv_ctx.fault, 1U);
        return 0U;
    }
    return _emit_basic(pkc, true);
}

static uint8_t _apply_up(const rotkc_t *pkc)
{
    uint8_t left = 0U;

    if (!_out_track_up(pkc->code, &left)) {
        return 0U;
    }

    /* KBD uses keyref: one up per adv source. SYS/CSM reports can only hold
     * one value, so only the last adv source clears it. */
    if ((pkc->ty == KCT_KBD) || (left == 0U)) {
        return _emit_basic(pkc, false);
    }
    return 0U;
}

static void _ctx_hint(const rotkc_t *pkc, uint8_t flags);

static void _notify_adv(void)
{
    if (thread_handle_adv != NULL) {
        (void)xTaskNotifyGive(thread_handle_adv);
    }
}

uint8_t keyadv_panic(void)
{
    uint8_t dirty = 0U;
    adv_ctx_t *p_ctx = &adv_ctx;

    for (uint8_t i = 0U; i < p_ctx->out_cnt; i++) {
        rotkc_t kc = { .code = p_ctx->out[i].code };

        if (kc.ty == KCT_KBD) {
            for (uint8_t n = 0U; n < p_ctx->out[i].cnt; n++) {
                dirty |= _emit_basic(&kc, false);
            }
        }
        else {
            dirty |= _emit_basic(&kc, false);
        }
    }
    p_ctx->out_cnt = 0U;

    rotaomc_write(g_adv_epoch, (uint8_t)(rotaomc_read(g_adv_epoch) + 1U));
    rotaomc_write(p_ctx->reset_req, 0U);
    rotaomc_write(p_ctx->fault, 0U);
    _notify_adv();
    return dirty;
}

bool keyadv_actions_pending(void)
{
    adv_ctx_t *p_ctx = &adv_ctx;

    if (rotaomc_read(p_ctx->adv_alive) == 0U) {
        return false;
    }
    if ((rotaomc_read(p_ctx->reset_req) != 0U) || (rotaomc_read(p_ctx->fault) != 0U)) {
        return true;
    }
    return rotaomc_read(p_ctx->act_head) != p_ctx->act_seen;
}

uint8_t keyadv_apply_actions(void)
{
    uint8_t dirty = 0U;
    uint32_t tail;
    adv_ctx_t *p_ctx = &adv_ctx;

    if ((rotaomc_read(p_ctx->reset_req) != 0U) || (rotaomc_read(p_ctx->fault) != 0U)) {
        dirty |= keyadv_panic();
    }

    tail = p_ctx->act_tail;
    while (tail != rotaomc_read(p_ctx->act_head)) {
        adv_act_t act = p_ctx->act_q[tail & (ADV_ACT_Q_LEN - 1U)];

        tail++;
        if (act.epoch != rotaomc_read(g_adv_epoch)) {
            continue;
        }

        rotkc_t kc = { .code = act.code };

        if (act.act == ADV_ACT_DOWN) {
            dirty |= _apply_down(&kc);
        }
        else {
            dirty |= _apply_up(&kc);
        }
    }
    rotaomc_write(p_ctx->act_tail, tail);
    p_ctx->act_seen = tail;

    return dirty;
}

bool keyadv_post_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags)
{
    adv_evt_t evt;
    uint32_t head;
    uint32_t tail;
    adv_ctx_t *p_ctx = &adv_ctx;

    if (rotaomc_read(p_ctx->adv_alive) == 0U) {
        /* Advanced-key thread is not running: ADV mappings degrade to no-op,
         * but core must not keep faulting on every press. */
        return true;
    }
    _ctx_hint(pkc, flags);
    if ((flags == 0U) &&
        (!keyadv_cfg_active() || !keyadv_need_ctx() || (rotaomc_read(p_ctx->ctx_need) == 0U))) {
        return true;
    }

    head = p_ctx->evt_head;
    tail = rotaomc_read(p_ctx->evt_tail);
    if ((pkc == NULL) || (ki >= KBD_KEY_MAX) || ((head - tail) >= ADV_EVT_Q_LEN)) {
        rotaomc_write(p_ctx->fault, 1U);
        return false;
    }

    evt.code = pkc->code;
    evt.ki = ki;
    evt.act = ADV_EVT_DOWN;
    evt.flags = flags;
    evt.epoch = rotaomc_read(g_adv_epoch);
    p_ctx->evt_q[head & (ADV_EVT_Q_LEN - 1U)] = evt;
    rotaomc_write(p_ctx->evt_head, head + 1U);
    _notify_adv();
    return true;
}

bool keyadv_post_release(uint8_t ki, const rotkc_t *pkc, uint8_t flags)
{
    adv_evt_t evt;
    uint32_t head;
    uint32_t tail;
    adv_ctx_t *p_ctx = &adv_ctx;

    if (rotaomc_read(p_ctx->adv_alive) == 0U) {
        return true;
    }
    if (flags == 0U) {
        /* Normal releases are irrelevant to COMBO/MT: combo fallback is
         * triggered by the next normal press, MT permissive hold by a normal
         * press. Skipping them keeps the adv thread asleep. */
        return true;
    }

    head = p_ctx->evt_head;
    tail = rotaomc_read(p_ctx->evt_tail);
    if ((pkc == NULL) || (ki >= KBD_KEY_MAX) || ((head - tail) >= ADV_EVT_Q_LEN)) {
        rotaomc_write(p_ctx->fault, 1U);
        return false;
    }

    evt.code = pkc->code;
    evt.ki = ki;
    evt.act = ADV_EVT_UP;
    evt.flags = flags;
    evt.epoch = rotaomc_read(g_adv_epoch);
    p_ctx->evt_q[head & (ADV_EVT_Q_LEN - 1U)] = evt;
    rotaomc_write(p_ctx->evt_head, head + 1U);
    _notify_adv();
    return true;
}

bool adv_act_down(const rotkc_t *pkc, uint16_t src)
{
    adv_act_t act;
    adv_ctx_t *p_ctx = &adv_ctx;
    uint32_t head = p_ctx->act_head;
    uint32_t tail = rotaomc_read(p_ctx->act_tail);

    if ((pkc == NULL) || ((head - tail) >= ADV_ACT_Q_LEN)) {
        rotaomc_write(p_ctx->fault, 1U);
        return false;
    }

    act.code = pkc->code;
    act.act = ADV_ACT_DOWN;
    act.epoch = p_ctx->epoch;
    act.src = src;
    p_ctx->act_q[head & (ADV_ACT_Q_LEN - 1U)] = act;
    rotaomc_write(p_ctx->act_head, head + 1U);
    return true;
}

bool adv_act_up(const rotkc_t *pkc, uint16_t src)
{
    adv_act_t act;
    adv_ctx_t *p_ctx = &adv_ctx;
    uint32_t head = p_ctx->act_head;
    uint32_t tail = rotaomc_read(p_ctx->act_tail);

    if ((pkc == NULL) || ((head - tail) >= ADV_ACT_Q_LEN)) {
        rotaomc_write(p_ctx->fault, 1U);
        return false;
    }

    act.code = pkc->code;
    act.act = ADV_ACT_UP;
    act.epoch = p_ctx->epoch;
    act.src = src;
    p_ctx->act_q[head & (ADV_ACT_Q_LEN - 1U)] = act;
    rotaomc_write(p_ctx->act_head, head + 1U);
    return true;
}

static void _ctx_hint(const rotkc_t *pkc, uint8_t flags)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    if ((flags & ADV_EVT_F_WITHHELD) != 0U) {
        /* Combo participant: a following normal key must flush it. */
        rotaomc_write(p_ctx->ctx_need, 1U);
        return;
    }
    if ((pkc != NULL) && (pkc->ty == KCT_ADV) &&
        ((pkc->adv.sy == ADV_COMBO) || (pkc->adv.sy == ADV_MT))) {
        /* Set immediately so a second key in the same scan is not skipped
         * before the adv thread gets a chance to run. */
        rotaomc_write(p_ctx->ctx_need, 1U);
    }
}

static void _ctx_refresh(void)
{
    bool need = false;

    if (keyadv_cfg_active()) {
        need = adv_combo_need_ctx() || adv_mt_need_ctx();
    }
    rotaomc_write(adv_ctx.ctx_need, need ? 1U : 0U);
}

static void _adv_reset_all(void)
{
    adv_combo_reset();
    adv_shortcut_reset();
    adv_replace_reset();
    adv_macro_reset();
    adv_mt_reset();
    adv_tgl_reset();
    memset(adv_ctx.owner, ADV_OWNER_NONE, sizeof(adv_ctx.owner));
    _ctx_refresh();
}

static bool _dispatch_down(const adv_evt_t *evt, uint32_t now)
{
    rotkc_t kc = { .code = evt->code };
    kadv_def_t def;
    adv_ctx_t *p_ctx = &adv_ctx;

    adv_mt_on_other_key(evt->ki, &kc, now);

    if ((evt->flags & ADV_EVT_F_ADV) != 0U) {
        if (!keyadv_def_get((uint8_t)kc.adv.co, (uint8_t)kc.adv.sy, &def)) {
            return false;
        }
        if (def.ty != ADV_COMBO) {
            adv_combo_flush(now);
        }
        switch (def.ty) {
            case ADV_COMBO:
                if (adv_combo_on_press(evt->ki, &kc, evt->flags, now)) {
                    p_ctx->owner[evt->ki] = ADV_COMBO;
                }
                break;
            case ADV_SHORTCUT:
                if (adv_shortcut_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_SHORTCUT;
                }
                break;
            case ADV_REPLACE:
                if (adv_replace_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_REPLACE;
                }
                break;
            case ADV_MACRO:
                if (adv_macro_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_MACRO;
                }
                break;
            case ADV_MT:
                if (adv_mt_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_MT;
                }
                break;
            case ADV_TGL:
                if (adv_tgl_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_TGL;
                }
                break;
            default:
                break;
        }
    }
    else if ((evt->flags & ADV_EVT_F_WITHHELD) != 0U) {
        if (adv_combo_on_press(evt->ki, &kc, evt->flags, now)) {
            p_ctx->owner[evt->ki] = ADV_COMBO;
        }
    }
    else {
        adv_combo_flush(now);
    }

    return true;
}

static void _dispatch_up(const adv_evt_t *evt, uint32_t now)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    uint8_t owner = p_ctx->owner[evt->ki];

    p_ctx->owner[evt->ki] = ADV_OWNER_NONE;
    switch (owner) {
        case ADV_COMBO:
            adv_combo_on_release(evt->ki, now);
            break;
        case ADV_SHORTCUT:
            adv_shortcut_on_release(evt->ki, now);
            break;
        case ADV_REPLACE:
            adv_replace_on_release(evt->ki, now);
            break;
        case ADV_MT:
            adv_mt_on_release(evt->ki, now);
            break;
        case ADV_TGL:
            adv_tgl_on_release(evt->ki, now);
            break;
        default:
            break;
    }

    adv_macro_on_release(evt->ki, now);
}

static void _drain_events(uint32_t now)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    uint32_t tail = p_ctx->evt_tail;
    uint32_t head = rotaomc_read(p_ctx->evt_head);

    while (tail != head) {
        adv_evt_t evt = p_ctx->evt_q[tail & (ADV_EVT_Q_LEN - 1U)];

        tail++;
        if (evt.epoch != p_ctx->epoch) {
            continue;
        }
        if (evt.act == ADV_EVT_DOWN) {
            (void)_dispatch_down(&evt, now);
        }
        else {
            _dispatch_up(&evt, now);
        }
    }
    rotaomc_write(p_ctx->evt_tail, tail);
}

static void _run_ticks(uint32_t now, uint32_t *next)
{
    (void)adv_combo_tick(now, next);
    (void)adv_macro_tick(now, next);
    (void)adv_mt_tick(now, next);
}

static bool _adv_busy(void)
{
    if (rotaomc_read(adv_ctx.cfg_req) != 0U) {
        return true;
    }
    return adv_combo_busy() || adv_mt_busy() || adv_macro_busy();
}

static void _thread_entry_adv(void *arg)
{
    (void)arg;
    adv_ctx_t *p_ctx = &adv_ctx;

    p_ctx->epoch = rotaomc_read(g_adv_epoch);
    keyadv_owns_build();
    _ctx_refresh();

    for (;;) {
        uint32_t now = (uint32_t)xTaskGetTickCount();
        uint32_t next = 0U;

        if (p_ctx->epoch != rotaomc_read(g_adv_epoch)) {
            p_ctx->epoch = rotaomc_read(g_adv_epoch);
            _adv_reset_all();
        }

        _drain_events(now);
        _run_ticks(now, &next);
        _ctx_refresh();

        if (rotaomc_read(p_ctx->cfg_req) != 0U) {
            uint32_t gen = rotaomc_read_seqcst(g_oba_cfg_gen);

            if ((gen & 1U) != 0U) {
                next = now + 1U;
            }
            else {
                rotaomc_write(p_ctx->cfg_req, 0U);
                keyadv_owns_build();
                _ctx_refresh();
            }
        }

        TickType_t wait;

        if (!_adv_busy()) {
            /* No pending timers and no configuration work: sleep until a key
             * event, a reload or a panic notification wakes us. */
            wait = portMAX_DELAY;
        }
        else {
            if (next == 0U) {
                next = now + 1U;
            }
            int32_t delta = (int32_t)(next - now);

            wait = (delta > 0) ? (TickType_t)delta : 0U;
        }
        (void)ulTaskNotifyTake(pdTRUE, wait);
    }
}

void keyadv_reload(void)
{
    rotaomc_write(adv_ctx.cfg_req, 1U);
    _notify_adv();
}

void keyadv_reset_request(void)
{
    rotaomc_write(adv_ctx.reset_req, 1U);
}

/**
 * @brief: Register g_oba with db and load/validate its content.
 */
rotsta_t oba_db_register(void)
{
    rotsta_t result = rotsta_success;

    result = db_register(DB_ITEM_OBA, &g_oba, (uint32_t)sizeof(g_oba));
    if (result != rotsta_success) {
        printf(TAG "oba register failed: 0x%08x\r\n", (unsigned)result);
        return result;
    }

    if (!keyadv_oba_valid()) {
        printf(TAG "oba invalid, write defaults\r\n");
        keyadv_oba_load_defaults();
        result = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
        if (result != rotsta_success) {
            printf(TAG "oba default save failed: 0x%08x\r\n", (unsigned)result);
        }
    }

    return result;
}

rotsta_t keyadv_init(void)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    memset(p_ctx->owner, ADV_OWNER_NONE, sizeof(p_ctx->owner));
    keyadv_owns_clear();

    p_ctx->evt_head = 0U;
    p_ctx->evt_tail = 0U;
    p_ctx->act_head = 0U;
    p_ctx->act_tail = 0U;
    p_ctx->act_seen = 0U;
    p_ctx->out_cnt = 0U;
    rotaomc_write(p_ctx->reset_req, 0U);
    rotaomc_write(p_ctx->fault, 0U);
    rotaomc_write(p_ctx->cfg_req, 0U);
    rotaomc_write(p_ctx->adv_alive, 0U);
    p_ctx->epoch = 0U;
    rotaomc_write(g_adv_epoch, 0U);
    memset(p_ctx->out, 0, sizeof(p_ctx->out));

    _adv_reset_all();
    keyadv_owns_build();
    _ctx_refresh();

    if (NULL == thread_handle_adv) {
        if (pdPASS != xTaskCreate(_thread_entry_adv, "thread_adv", THREAD_STACK_ADV, NULL,
                                  THREAD_PRIORITY_ADV, &thread_handle_adv)) {
            thread_handle_adv = NULL;
            keyadv_owns_clear();
            printf(TAG "thread create failed\r\n");
            return rotsta_fail;
        }
    }
    rotaomc_write(p_ctx->adv_alive, 1U);

    return rotsta_success;
}
