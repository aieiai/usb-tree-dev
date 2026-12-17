#include "keycore.h"
#include "keyrt.h"
#include "keymap.h"
#include "keycode.h"
#include "keyfn.h"
#include "keyevt.h"
#include "keyadv.h"
#include "keyprop.h"
#include "keyaxis.h"
#include "keycalib.h"
#include "keymagnet.h"
#include "keymonitor.h"
#include "keyflt.h"
#include "keyref.h"
#include "keysnap.h"
#include "keyrpt.h"
#include "keymouse.h"
#include "keyhid.h"
#include "keygamepad.h"
#include "keyosd.h"
#include "rgb_effect.h"


#include "FreeRTOS.h"
#include "task.h"
#include "os_config.h"

#include "rotatomic.h"

#include "drv_hall.h"
#include "usb/keyboard/hal_kbd.h"


#if defined(__GNUC__) && !defined(__OPTIMIZE__)
#pragma GCC optimize("O2")
#endif

#define TAG "core: "
#define KI_EN 0
#define KS_EN 0
#define KEYHID_EN 01


#define KEYCORE_FRAME_CATCHUP_MAX 4U


#if KI_EN || KS_EN
static uint8_t cnt = 0;
static uint8_t done[SENSOR_TOTAL_SIZE] = {0};
static uint8_t view[SENSOR_TOTAL_SIZE] = {0};
static uint16_t sersor_buf[SENSOR_TOTAL_SIZE];
#endif

uint32_t core_freq_mhz = 0;

static TaskHandle_t thread_handle_core = NULL;

typedef struct {
    uint64_t ntf_tick;
    uint32_t ntf_time;
    uint32_t ntf_time_max;

    uint64_t run_time;
    uint32_t usb_gen;
    volatile uint32_t frame_ntf_cnt;
    uint32_t *frame;
    uint16_t buf[2][KBD_KEY_MAX];
    uint8_t  buf_idx : 1;
    uint8_t  dirty_kbd :1;
    uint8_t  dirty_csm :1;
    uint8_t  dirty_sys :1;
    uint8_t  is_mon :1;
    uint8_t  is_flt :1;
    uint8_t  cal_susp :1;
} __attribute__((aligned(4))) keycore_t;

static keycore_t g_keycore = {0};

/* Press-time snapshot of keys suppressed by the advanced-key engine. */
static uint8_t adv_held[KBD_KEY_MAX];

static inline void _core_adv_dirty(uint8_t mask)
{
    keycore_t *p_core = &g_keycore;

    if ((mask & ADV_DIRTY_KBD) != 0U) {
        p_core->dirty_kbd = true;
    }
    if ((mask & ADV_DIRTY_CSM) != 0U) {
        p_core->dirty_csm = true;
    }
    if ((mask & ADV_DIRTY_SYS) != 0U) {
        p_core->dirty_sys = true;
    }
}


static inline void keycore_find_ki(uint8_t si, uint16_t data)
{
#if KI_EN
    sersor_buf[si] = data;
    if (cnt == 0) {
        memset(view, 0xff, sizeof(view));
    }
    if ((sersor_buf[si] < 12000) && (!done[si])) {
        done[si]++;
        view[si] = cnt++;
    }
#else
    (void)si;
    (void)data;
#endif
}


static inline void keycore_find_ks(uint8_t ki, uint8_t si, uint16_t data)
{
#if KS_EN
    if (cnt == 0) {
        memset(view, 0xff, sizeof(view));
    }
    if ((!done[ki]) && g_keyevt[ki].trg == KEVT_TRG_U2D) {
        done[ki]++;
        view[ki] = si;
    }
#else
    (void)ki;
    (void)si;
    (void)data;
#endif
}

/** ---------------- 按键事件与报告（暂时全部放在 core 内，减少调用层级） ---------------- */

static inline void _core_report_enqueue_id(uint8_t id)
{
    const uint8_t *buf = NULL;
    uint16_t len = keyrpt_get_raw(id, &buf);

    if ((buf != NULL) && (len != 0U)) {
        (void)keyhid_send(buf, len);
    }
}

static inline void _core_ms_report_enqueue(void)
{
    const uint8_t *buf = NULL;
    uint16_t len = keyrpt_get_raw(KRPT_ID_MS, &buf);

    if ((buf == NULL) || (len == 0U)) {
        return;
    }
    keymouse_tx_result(keyhid_send(buf, len) ? 0 : -1);
}

static inline void _core_press(uint8_t ki, const rotkc_t *pkc)
{
    keycore_t *p_core = &g_keycore;

    rgb_effect_key_event(ki, true);
    keysnap_give(ki, 0U);

    switch (pkc->ty) {
        case KCT_KBD: {
            uint8_t co = (uint8_t)pkc->kbd.co;
            if ((co == KC_NONE) || (co == KC_UNDEFINED)) {
                break;
            }
            keysnap_give(ki, pkc->code);

            /* combo participants are held back until adv decides. */
            if (keyadv_key_owns(ki)) {
                if (keyadv_post_press(ki, pkc, ADV_EVT_F_WITHHELD)) {
                    adv_held[ki] = 1U;
                    break;
                }
                /* Event queue full: release adv outputs, then degrade to a
                 * normal key so this press is not lost. */
                _core_adv_dirty(keyadv_panic());
            }

            if (keyref_inc(co)) {
                keyrpt_kbd_add(co);
                p_core->dirty_kbd = true;
            }
            (void)keyadv_post_press(ki, pkc, 0U);
            break;
        }

        case KCT_SYS:
            keysnap_give(ki, pkc->code);
            keyrpt_sys_add((uint8_t)pkc->sys.co);
            p_core->dirty_sys = true;
            (void)keyadv_post_press(ki, pkc, 0U);
            break;

        case KCT_CSM:
            keysnap_give(ki, pkc->code);
            keyrpt_csm_add(pkc->csm.co);
            p_core->dirty_csm = true;
            (void)keyadv_post_press(ki, pkc, 0U);
            break;

        case KCT_MS:
            keysnap_give(ki, pkc->code);
            keymouse_press(ki, pkc);
            (void)keyadv_post_press(ki, pkc, 0U);
            break;

        case KCT_ADV:
            keysnap_give(ki, pkc->code);
            if (!keyadv_post_press(ki, pkc, ADV_EVT_F_ADV)) {
                _core_adv_dirty(keyadv_panic());
            }
            break;

        case KCT_GP:
            keysnap_give(ki, pkc->code);
            keygamepad_press(ki, pkc);
            (void)keyadv_post_press(ki, pkc, 0U);
            break;

        case KCT_FN:   /* FN_KEY 同步切层，其余 FN 功能交给独立线程 */
            keysnap_give(ki, pkc->code);
            keyfn_on_press(ki, pkc);
            (void)keyadv_post_press(ki, pkc, 0U);
            break;

        default:
            break;
    }
}

/* 抬起：用按下时记录的键码判断类型，避免中途切层释放到错误的通道。 */
static inline void _core_release(uint8_t ki)
{
    keycore_t *p_core = &g_keycore;
    rotkc_t *pkc = &(rotkc_t){ .code = keysnap_take(ki) };

    rgb_effect_key_event(ki, false);
    if (pkc->code == 0U) {
        return;
    }

    if (pkc->ty == KCT_ADV) {
        (void)keyadv_post_release(ki, pkc, ADV_EVT_F_ADV);
        return;
    }
    if (adv_held[ki] != 0U) {
        adv_held[ki] = 0U;
        (void)keyadv_post_release(ki, pkc, ADV_EVT_F_WITHHELD);
        return;
    }

    switch (pkc->ty) {
        case KCT_KBD: {
            uint8_t co = (uint8_t)pkc->kbd.co;
            if (keyref_dec(co)) {
                keyrpt_kbd_del(co);
                p_core->dirty_kbd = true;
            }
            break;
        }

        case KCT_SYS:
            keyrpt_sys_del((uint8_t)pkc->sys.co);
            p_core->dirty_sys = true;
            break;

        case KCT_CSM:
            keyrpt_csm_del(pkc->csm.co);
            p_core->dirty_csm = true;
            break;

        case KCT_MS:
            keymouse_release(ki, pkc);
            break;

        case KCT_GP:
            keygamepad_release(ki, pkc);
            break;

        case KCT_FN:
            keyfn_on_release(ki, pkc);
            break;

        default:
            break;
    }

    (void)keyadv_post_release(ki, pkc, 0U);
}

/* USB 断开/复位/重配置后清空鼠标状态，避免抬起沿对已清零计数递减。 */
static inline void _core_ms_state_clear(void)
{
    keysnap_clear_ms();
    keymouse_reset();
    keyrpt_ms_clr();
}

static void core_process(uint32_t frames)
{
    obm_t *p_obm = &g_obm;

    /* HID 发送关闭时该参数仅用于鼠标补帧 */
    (void)frames;

    /* 先应用 adv 动作，再处理本帧物理按键沿，保证因果顺序。 */
    if (keyadv_actions_pending()) {
        _core_adv_dirty(keyadv_apply_actions());
    }

    uint8_t cur_layer = keymap_get_effective_layer();
    for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
        keyevt_t *p_evt = &g_keyevt[ki];

        if (EVT_IS_FU(p_evt->trg)) {
            p_evt->phc = 0;
            _core_release(ki);
            printf(TAG "FU:%d\r\n", ki);
        }
        else if (EVT_IS_FD(p_evt->trg)) {
            _core_press(ki, (const rotkc_t *)&_keymap_get_lkc(p_obm, cur_layer, ki));
            printf(TAG "FD:%d\r\n", ki);
        }
        else if (EVT_IS_HD(p_evt->trg)) {
            p_evt->phc++;
        }
    }

#if KEYHID_EN
    keycore_t *p_core = &g_keycore;
    /* 键盘报告先行，保证打字延迟不受鼠标周期上报影响。 */
    if (p_core->dirty_kbd) {
        p_core->dirty_kbd = false;
        _core_report_enqueue_id(keyprop_is_6kro() ? KRPT_ID_6KRO : KRPT_ID_NKRO);
    }

    if (p_core->dirty_csm) {
        p_core->dirty_csm = false;
        _core_report_enqueue_id(KRPT_ID_CSM);
    }

    if (p_core->dirty_sys) {
        p_core->dirty_sys = false;
        _core_report_enqueue_id(KRPT_ID_SYS);
    }

    /* core 偶发漏帧时按实际经过的帧数补发鼠标报告，保证一帧一包。 */
    if (frames == 0U) {
        frames = 1U;
    }
    for (uint32_t i = 0U; i < frames; i++) {
        if (keymouse_process()) {
            _core_ms_report_enqueue();
        }
    }
#endif
}

/* 校准等禁止打字的场景：释放所有键并清空鼠标状态。 */
static void core_report_clr(void)
{
    keycore_t *p_core = &g_keycore;
    bool active = keymouse_active();

    /* 先释放 adv 已输出的所有键，避免校准期间残留。 */
    _core_adv_dirty(keyadv_panic());

    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        _core_release(ki);
    }

    keymouse_reset();
    keyrpt_ms_clr();

    if (p_core->dirty_kbd) {
        p_core->dirty_kbd = false;
        _core_report_enqueue_id(keyprop_is_6kro() ? KRPT_ID_6KRO : KRPT_ID_NKRO);
    }

    if (p_core->dirty_csm) {
        p_core->dirty_csm = false;
        _core_report_enqueue_id(KRPT_ID_CSM);
    }

    if (p_core->dirty_sys) {
        p_core->dirty_sys = false;
        _core_report_enqueue_id(KRPT_ID_SYS);
    }

    /* 校准挂起期间本函数每帧被调用，仅首次（存在鼠标状态时）补发全零报告。 */
    if (active) {
        _core_report_enqueue_id(KRPT_ID_MS);
    }
}

uint8_t read_os = 0;
static void _thread_entry_core(void *arg)
{
    (void)arg;
    keymap_t *p_map   = &g_keymap;
    keycore_t *p_core = &g_keycore;
    keyevt_t  *p_evt = NULL;
    keymag_t  *p_mag = NULL;
    keyattr_t *p_attr = NULL;
    const keyaxis_para_t *p_axis = NULL;
    uint64_t t_now = 0, t_end = 0;
    uint16_t cur_v = 0, frames = 0, *p_buf = NULL;

    for (;;) {
        p_core->frame = (uint32_t *)(uintptr_t)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        t_now = hpm_csr_get_core_mcycle();

        // 帧间隔远小于 2^32 cycle，用 32 位除法，避免软件实现的 __udivdi3
        p_core->ntf_time = (uint32_t)(t_now - p_core->ntf_tick) / core_freq_mhz;
        if (p_core->ntf_time > p_core->ntf_time_max) {
            p_core->ntf_time_max =  p_core->ntf_time;
        }

        if (read_os) {
            read_os = 0;
            detected_host_os();
        }
        /* 与 ISR 竞争，取出上一次处理之后累积的帧数。
         * 单写者（ISR）+ 单读者（本线程），原子交换即可，不用关中断。 */
        frames = (uint16_t)rotaomc_swap(p_core->frame_ntf_cnt, 0U);
        if (frames == 0U) {
            frames = 1U;
        }
        else if (frames > KEYCORE_FRAME_CATCHUP_MAX) {
            frames = KEYCORE_FRAME_CATCHUP_MAX;
        }

        p_buf = p_core->buf[p_core->buf_idx];
        p_core->buf_idx = !p_core->buf_idx;
        
        for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
            p_evt  = &g_keyevt[ki];
            p_mag  = &g_keymag[ki];
            p_attr = &g_obkp.attr[ki];
            p_axis = p_evt->axis_para;

            p_evt->raw   = cur_v = GET_ADC_VALUE(p_core->frame, p_map->ks_table[ki]);
            p_evt->valp  = p_evt->val;
            p_evt->valdp = p_evt->vald;
            p_evt->val   = p_core->is_flt ? keyflt_update(ki, cur_v) : cur_v;
            p_evt->vald  = p_evt->val - p_evt->valp;
            p_buf[ki]    = p_evt->val;

            #if KI_EN
                keycore_find_ki(i, p_buf[ki]);
            #elif KS_EN
                keycore_find_ks(ki, i, p_buf[ki]);
            #endif

            if (p_core->is_mon) {
                keymonitor_lmt(ki, p_evt->val, p_evt->valp);
            }

            _keymag_pt2du_lmt(p_evt, p_mag, p_axis);
            _keyevt_md_detect(p_evt);
            _keyevt_pos_detect(p_evt, p_axis);
            
            _keyevt_trg_detect(p_evt);
            //if (keyrt_is_en(ki)) {
            //    keyrt_process(ki);
            //}
            _keyevt_act_detect(p_evt, p_attr);
            
        }

        if (__builtin_expect(_keycal_busy(), 0)) {
            keycal_fetch_notify(p_buf);
            if (_keycal_active()) {
                // 校准期间不可以处理发送键码
                if (!p_core->cal_susp) {
                    p_core->cal_susp = 1;
                    core_report_clr();
                }
                continue;
            }
        }

        p_core->cal_susp = 0;

        /* USB 故障事件变化：清残留鼠标状态和待发报告 */
        uint32_t usb_gen = hal_kbd_usb_generation();
        if (usb_gen != p_core->usb_gen) {
            p_core->usb_gen = usb_gen;
            _core_adv_dirty(keyadv_panic());
            _core_ms_state_clear();
            keyhid_queue_clear();
            _core_report_enqueue_id(KRPT_ID_MS);
        }

        core_process(frames);

        t_end = hpm_csr_get_core_mcycle();

        p_core->run_time = (uint32_t)(t_end - t_now) / core_freq_mhz;
    }
}

static void keycore_recv_cb(uint32_t *p_buf)
{
    if (NULL == thread_handle_core) {
        return;
    }

    BaseType_t result;
    uint32_t ulValue = (uint32_t)(uintptr_t)p_buf;
    rotaomc_inc(g_keycore.frame_ntf_cnt);
    g_keycore.ntf_tick = hpm_csr_get_core_mcycle();

    if (xPortIsInsideInterrupt() != pdFALSE) {
        BaseType_t higherPriorityTaskWoken = pdFALSE;
        result = xTaskNotifyFromISR(thread_handle_core, ulValue, eSetValueWithOverwrite, &higherPriorityTaskWoken);
        portYIELD_FROM_ISR(higherPriorityTaskWoken);
    }
    else {
        result = xTaskNotify(thread_handle_core, ulValue, eSetValueWithOverwrite);
    }
    
    if (pdPASS != result) {
        // TODO: error frame count
        // printf("failed to notify core task in thread\r\n");
    }
}

rotsta_t keycore_init(void)
{
    rotsta_t result = rotsta_success;
    keycore_t *p_core = &g_keycore;
    
    core_freq_mhz = hpm_core_clock / 1000000;
    
    memset(p_core, 0, sizeof(keycore_t));
    memset(adv_held, 0, sizeof(adv_held));

    result = keymap_init();
    if (rotsta_success != result) {
        printf(TAG "keymap init failed: 0x%08x, using defaults\r\n", (unsigned)result);
    }

    result = keyadv_init();
    if (rotsta_success != result) {
        printf(TAG "keyadv init failed: 0x%08x\r\n", (unsigned)result);
    }
    
    keyevt_init();
    keyref_init();
    keysnap_init();
    keyrpt_kbd_mode_set(keyprop_is_6kro() == false);

    keymouse_init();
    p_core->is_flt  = 1;
    p_core->usb_gen = hal_kbd_usb_generation();

    keyhid_init();

    sensor_matrix_init();
    sensor_matrix_recv_cb(keycore_recv_cb);


    if (NULL == thread_handle_core) {
        if (pdPASS != xTaskCreate(_thread_entry_core, "thread_core", THREAD_STACK_CORE, NULL, THREAD_PRIORITY_CORE, &thread_handle_core)) {
            thread_handle_core = NULL;
            return rotsta_fail;
        }
    }

    return rotsta_success;
}
