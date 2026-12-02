/**
 * @Author: wj
 * @Brief:  key advanced.
 * @Date:   2024/07/02
 */
#include "keyadv.h"
#include "keyadv_int.h"
#include "kbd_config.h"
#include "keyref.h"
#include "keyrpt.h"
#include "db.h"

#include "tx_api.h"
#include "tx_config.h"

#include <string.h>

#define TAG "adv: "
#define KADV_SLOT_NONE 0xFFU

/* core 与高级键线程之间的事件/动作队列深度 */
#define KADV_EVT_Q_LEN (128U)
#define KADV_ACT_Q_LEN (128U)

/* 同时存在的高级键输出条目上限：MT KBD_KEY_MAX + TGL KADV_SLOT_MAX + SOCD KADV_SOCD_MAX */
#define KADV_OUT_MAX   (128U)

enum {
    KADV_EVT_SOCD = 0,  /* 普通键盘键经 SOCD 规则处理 */
    KADV_EVT_ADV,       /* 键位映射为高级键 */
};

enum {
    KADV_ACT_UP = 0,
    KADV_ACT_DOWN,
};

typedef struct {
    uint32_t code;      /* 按下时为完整键码，抬起时无意义 */
    uint8_t  ty;        /* KADV_EVT_* */
    uint8_t  act;       /* KADV_ACT_* */
    uint8_t  ki;        /* 物理键序号 */
    uint8_t  gen;       /* 代数，用于丢弃复位前的在途事件 */
} kadv_evt_t;

typedef struct {
    uint32_t code;      /* 完整键码 */
    uint8_t  act;       /* KADV_ACT_* */
    uint8_t  gen;       /* 代数，用于丢弃复位前的在途动作 */
    uint16_t rsv;
} kadv_act_t;

/* 已应用的高级键输出，用于复位时整体释放 */
typedef struct {
    uint32_t code;
    uint16_t cnt;
    uint16_t rsv;
} kadv_out_t;

oba_t g_oba;

/* 每个物理键当前正在执行的高级键类型，仅高级键线程访问 */
static uint8_t s_slot_ty[KBD_KEY_MAX];

static TX_QUEUE s_evt_queue;
static TX_QUEUE s_act_queue;
static ULONG s_evt_buf[KADV_EVT_Q_LEN * 2U];
static ULONG s_act_buf[KADV_ACT_Q_LEN * 2U];

static TX_THREAD s_adv_thread;
static uint8_t s_adv_stack[ADV_THREAD_STACK] __attribute__((aligned(8U)));

/* s_gen 由 core 线程递增，高级键线程同步后使用；s_resync/s_fault 为跨线程标志 */
static volatile uint8_t s_gen;
static volatile uint8_t s_resync;
static volatile uint8_t s_fault;
static uint8_t s_worker_gen;

/* 有动作待 core 应用时才轮询动作队列，避免每帧进入内核队列 */
static volatile uint8_t s_act_pending;

/* 以下输出跟踪与动作应用都只在 core 线程执行 */
static kadv_out_t s_out[KADV_OUT_MAX];
static uint8_t s_out_cnt;

_Static_assert((sizeof(oba_t) & 3U) == 0U, "oba_t size must be 4-byte aligned");
_Static_assert(sizeof(kadv_evt_t) == (2U * sizeof(ULONG)), "kadv_evt_t must be two ULONGs");
_Static_assert(sizeof(kadv_act_t) == (2U * sizeof(ULONG)), "kadv_act_t must be two ULONGs");

static bool _oba_valid(void)
{
    if ((g_oba.magic != MAGIC_OBA) || (g_oba.version != OBA_VER) ||
        (memchr(g_oba.name, 0, sizeof(g_oba.name)) == NULL) ||
        (g_oba.cnt > KADV_SLOT_MAX)) {
        return false;
    }

    for (uint8_t slot = 0U; slot < g_oba.cnt; slot++) {
        const kadv_def_t *p_def = &g_oba.def[slot];

        switch (p_def->ty) {
            case ADV_MT:
            case ADV_TGL:
                break;

            case ADV_SOCD:
                if ((p_def->md >= KADV_SOCD_MD_MAX) ||
                    (p_def->p1 >= KBD_KEY_MAX) || (p_def->p2 >= KBD_KEY_MAX) ||
                    (p_def->p1 == p_def->p2)) {
                    return false;
                }
                break;

            default:
                return false;
        }
    }

    return true;
}

static void _oba_load_defaults(void)
{
    memset(&g_oba, 0, sizeof(g_oba));
    g_oba.magic = MAGIC_OBA;
    g_oba.version = OBA_VER;
    g_oba.cnt = 0U;
    (void)strncpy((char *)g_oba.name, "Advanced", sizeof(g_oba.name) - 1U);
}

/**
 * @brief:
 * @param:  None
 * @return: None
 */
rotsta_t oba_db_register(void)
{
    rotsta_t result = rotsta_success;
    result = db_register(DB_ITEM_OBA, &g_oba, (uint32_t)sizeof(g_oba));
    if (result != rotsta_success) {
        printf(TAG "oba register failed: 0x%08x\r\n", (unsigned)result);
        return result;
    }

    if (!_oba_valid()) {
        printf(TAG "oba invalid (magic=0x%08x ver=%u), write defaults\r\n", (unsigned)g_oba.magic, (unsigned)g_oba.version);
        _oba_load_defaults();
        result = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
        if (result != rotsta_success) {
            printf(TAG "oba default save failed: 0x%08x\r\n", (unsigned)result);
        }
    }

    return result;
}

const kadv_def_t *keyadv_def_get(uint8_t slot)
{
    const kadv_def_t *p_def = NULL;

    if (slot >= g_oba.cnt) {
        return NULL;
    }

    p_def = &g_oba.def[slot];
    switch (p_def->ty) {
        case ADV_MT:
        case ADV_TGL:
        case ADV_SOCD:
            return p_def;
        default:
            return NULL;
    }
}

/** ---------------- 动作应用（core 线程） ---------------- */

static uint8_t _emit_kbd(bool down, uint8_t co)
{
    if ((co == (uint8_t)KC_NONE) || (co == (uint8_t)KC_UNDEFINED)) {
        return 0U;
    }

    if (down) {
        if (keyref_inc(co)) {
            keyrpt_kbd_add(co);
            return KADV_DIRTY_KBD;
        }
    }
    else if (keyref_dec(co)) {
        keyrpt_kbd_del(co);
        return KADV_DIRTY_KBD;
    }

    return 0U;
}

static uint8_t _emit_sys(bool down, uint8_t sc)
{
    if (!_SYS_VALID(sc)) {
        return 0U;
    }

    if (down) {
        keyrpt_sys_add(sc);
    }
    else {
        keyrpt_sys_del(sc);
    }
    return KADV_DIRTY_SYS;
}

static uint8_t _emit_csm(bool down, uint16_t cc)
{
    if (cc == 0U) {
        return 0U;
    }

    if (down) {
        keyrpt_csm_add(cc);
    }
    else {
        keyrpt_csm_del(cc);
    }
    return KADV_DIRTY_CSM;
}

static uint8_t keyadv_emit_down(const rotkc_t *pkc)
{
    switch (pkc->ty) {
        case KCT_KBD:
            return _emit_kbd(true, (uint8_t)pkc->kbd.co);
        case KCT_SYS:
            return _emit_sys(true, (uint8_t)pkc->sys.co);
        case KCT_CSM:
            return _emit_csm(true, pkc->csm.co);
        default:
            /* 高级键内部只输出键盘/系统/消费者键，避免递归与鼠标状态耦合 */
            return 0U;
    }
}

static uint8_t keyadv_emit_up(const rotkc_t *pkc)
{
    switch (pkc->ty) {
        case KCT_KBD:
            return _emit_kbd(false, (uint8_t)pkc->kbd.co);
        case KCT_SYS:
            return _emit_sys(false, (uint8_t)pkc->sys.co);
        case KCT_CSM:
            return _emit_csm(false, pkc->csm.co);
        default:
            return 0U;
    }
}

static void _out_track_down(uint32_t code)
{
    for (uint8_t i = 0U; i < s_out_cnt; i++) {
        if (s_out[i].code == code) {
            s_out[i].cnt++;
            return;
        }
    }

    if (s_out_cnt < KADV_OUT_MAX) {
        s_out[s_out_cnt].code = code;
        s_out[s_out_cnt].cnt = 1U;
        s_out_cnt++;
    }
}

static void _out_track_up(uint32_t code)
{
    for (uint8_t i = 0U; i < s_out_cnt; i++) {
        if (s_out[i].code != code) {
            continue;
        }

        if (s_out[i].cnt > 1U) {
            s_out[i].cnt--;
        }
        else {
            s_out_cnt--;
            s_out[i] = s_out[s_out_cnt];
        }
        return;
    }
}

uint8_t keyadv_apply_actions(void)
{
    kadv_act_t act;
    uint8_t dirty = 0U;

    /* 动作队列异常：整体复位，避免输出状态与状态机不一致 */
    if (s_fault != 0U) {
        s_fault = 0U;
        dirty |= keyadv_reset();
    }

    if (s_act_pending == 0U) {
        return dirty;
    }
    s_act_pending = 0U;

    while (tx_queue_receive(&s_act_queue, &act, TX_NO_WAIT) == TX_SUCCESS) {
        rotkc_t kc = { .code = act.code };

        if (act.gen != s_gen) {
            continue;
        }

        if (act.act == KADV_ACT_DOWN) {
            dirty |= keyadv_emit_down(&kc);
            _out_track_down(act.code);
        }
        else {
            dirty |= keyadv_emit_up(&kc);
            _out_track_up(act.code);
        }
    }

    return dirty;
}

uint8_t keyadv_reset(void)
{
    uint8_t dirty = 0U;

    /* 使在途事件和动作整体失效，并通知高级键线程清空状态机 */
    s_gen++;
    s_resync = 1U;

    for (uint8_t i = 0U; i < s_out_cnt; i++) {
        rotkc_t kc = { .code = s_out[i].code };

        for (uint16_t n = 0U; n < s_out[i].cnt; n++) {
            dirty |= keyadv_emit_up(&kc);
        }
    }
    s_out_cnt = 0U;

    return dirty;
}

/** ---------------- 事件投递（core 线程） ---------------- */

static uint8_t _evt_post(uint8_t ty, uint8_t act, uint8_t ki, const rotkc_t *pkc)
{
    kadv_evt_t evt;

    evt.code = (pkc != NULL) ? pkc->code : 0U;
    evt.ty = ty;
    evt.act = act;
    evt.ki = ki;
    evt.gen = s_gen;

    if (tx_queue_send(&s_evt_queue, &evt, TX_NO_WAIT) != TX_SUCCESS) {
        /* 队列异常：整体复位，丢弃本次事件 */
        return keyadv_reset();
    }

    return 0U;
}

uint8_t keyadv_post_socd_press(uint8_t ki, const rotkc_t *pkc)
{
    return _evt_post(KADV_EVT_SOCD, KADV_ACT_DOWN, ki, pkc);
}

uint8_t keyadv_post_socd_release(uint8_t ki)
{
    return _evt_post(KADV_EVT_SOCD, KADV_ACT_UP, ki, NULL);
}

uint8_t keyadv_post_slot_press(uint8_t ki, const rotkc_t *pkc)
{
    return _evt_post(KADV_EVT_ADV, KADV_ACT_DOWN, ki, pkc);
}

uint8_t keyadv_post_slot_release(uint8_t ki)
{
    return _evt_post(KADV_EVT_ADV, KADV_ACT_UP, ki, NULL);
}

/** ---------------- 高级键线程 ---------------- */

void keyadv_action_down(const rotkc_t *pkc)
{
    kadv_act_t act = { .code = pkc->code, .act = KADV_ACT_DOWN, .gen = s_worker_gen };

    if (tx_queue_send(&s_act_queue, &act, TX_NO_WAIT) != TX_SUCCESS) {
        s_fault = 1U;
    }
    else {
        s_act_pending = 1U;
    }
}

void keyadv_action_up(const rotkc_t *pkc)
{
    kadv_act_t act = { .code = pkc->code, .act = KADV_ACT_UP, .gen = s_worker_gen };

    if (tx_queue_send(&s_act_queue, &act, TX_NO_WAIT) != TX_SUCCESS) {
        s_fault = 1U;
    }
    else {
        s_act_pending = 1U;
    }
}

static void _worker_sync(void)
{
    if (s_resync == 0U) {
        return;
    }

    s_resync = 0U;
    s_worker_gen = s_gen;
    memset(s_slot_ty, KADV_SLOT_NONE, sizeof(s_slot_ty));
    keyadv_mt_clear();
    keyadv_tgl_clear();
    keyadv_socd_clear();
}

static void _worker_evt(const kadv_evt_t *evt, uint32_t now)
{
    rotkc_t kc;
    const kadv_def_t *p_def = NULL;
    uint8_t slot;

    if (evt->gen != s_worker_gen) {
        /* 代数变化说明 core 侧已复位：先同步并清状态 */
        _worker_sync();
        if (evt->gen != s_worker_gen) {
            return;
        }
    }

    if (evt->ty == KADV_EVT_SOCD) {
        if (evt->act == KADV_ACT_DOWN) {
            kc.code = evt->code;
            (void)keyadv_socd_handle_press(evt->ki, &kc);
        }
        else {
            (void)keyadv_socd_handle_release(evt->ki);
        }
        return;
    }

    if (evt->act == KADV_ACT_DOWN) {
        if ((evt->ki >= KBD_KEY_MAX) || (s_slot_ty[evt->ki] != KADV_SLOT_NONE)) {
            return;
        }

        kc.code = evt->code;
        slot = (uint8_t)kc.adv.co;
        p_def = keyadv_def_get(slot);
        if (p_def == NULL) {
            return;
        }

        switch (p_def->ty) {
            case ADV_MT:
                keyadv_mt_press(evt->ki, p_def, now);
                s_slot_ty[evt->ki] = ADV_MT;
                break;

            case ADV_TGL:
                keyadv_tgl_press(evt->ki, slot, p_def, now);
                s_slot_ty[evt->ki] = ADV_TGL;
                break;

            default:
                /* SOCD 是全局规则，不绑定物理键 */
                break;
        }
    }
    else {
        uint8_t ty = (evt->ki < KBD_KEY_MAX) ? s_slot_ty[evt->ki] : KADV_SLOT_NONE;

        if (ty == KADV_SLOT_NONE) {
            return;
        }
        s_slot_ty[evt->ki] = KADV_SLOT_NONE;

        if (ty == ADV_MT) {
            keyadv_mt_release(evt->ki, now);
        }
        else if (ty == ADV_TGL) {
            keyadv_tgl_release(evt->ki, now);
        }
    }
}

void keyadv_worker_step(uint32_t wait_ticks)
{
    kadv_evt_t evt;
    uint32_t now;
    UINT status;

    /* 等待按键事件；超时用于推进 MT 的按住/单击定时 */
    status = tx_queue_receive(&s_evt_queue, &evt, wait_ticks);
    now = (uint32_t)tx_time_get();

    _worker_sync();
    if (status == TX_SUCCESS) {
        _worker_evt(&evt, now);
    }

    while (tx_queue_receive(&s_evt_queue, &evt, TX_NO_WAIT) == TX_SUCCESS) {
        _worker_sync();
        _worker_evt(&evt, now);
    }

    keyadv_mt_process(now);
}

static void _adv_thread_entry(ULONG id)
{
    (void)id;

    for (;;) {
        keyadv_worker_step(1U);
    }
}

rotsta_t keyadv_init(void)
{
    memset(s_slot_ty, KADV_SLOT_NONE, sizeof(s_slot_ty));
    memset(s_out, 0, sizeof(s_out));
    s_out_cnt = 0U;
    s_gen = 0U;
    s_resync = 0U;
    s_fault = 0U;
    s_worker_gen = 0U;
    s_act_pending = 0U;

    keyadv_mt_clear();
    keyadv_tgl_clear();
    keyadv_socd_clear();
    keyadv_socd_reload();

    if (tx_queue_create(&s_evt_queue, "adv_evt", 2U, s_evt_buf, sizeof(s_evt_buf)) != TX_SUCCESS) {
        return rotsta_fail;
    }
    if (tx_queue_create(&s_act_queue, "adv_act", 2U, s_act_buf, sizeof(s_act_buf)) != TX_SUCCESS) {
        return rotsta_fail;
    }
    if (tx_thread_create(&s_adv_thread, "adv_thread", _adv_thread_entry, 0U,
                         s_adv_stack, sizeof(s_adv_stack),
                         ADV_THREAD_PRIORITY, ADV_THREAD_PRIORITY,
                         TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS) {
        return rotsta_fail;
    }

    return rotsta_success;
}
