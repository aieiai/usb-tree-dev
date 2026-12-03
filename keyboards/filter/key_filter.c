/*
 * 按键信号滤波模块: 3 点中值 + 残差自适应一阶低通（每键 8kHz 更新）
 *
 * 1. 3 点中值：抑制单次采样尖峰，滞后 1 个采样点（125us），可忽略；
 * 2. 自适应低通：y 向 x 靠拢的系数 alpha 由残差 |x - y| 决定：
 *      残差 <= N          -> alpha = 1/64   静态噪声 RMS 压制约 11 倍，读数稳定
 *      N ~ N + RAMP      -> alpha 从 1/64 线性升到 1
 *      残差 >= N + RAMP  -> alpha = 1      完全跟随，按键运动零滞后
 *    运动结束后 alpha 在 HOLD_CNT 个采样点内保持不低于 3/32，
 *    避免松手/到底后长时间缓慢爬行，随后回到 1/64 静态平滑。
 *
 * TH = N + RAMP 为完全跟随门限：
 *   key_test 的 mV 读数 x 26.2 即噪声峰峰值对应的 ADC LSB，TH 取其 0.6~0.8 倍。
 *   TH 调大：静态更稳，中速运动跟随略滞后；TH 调小：跟随更快，噪声泄漏更多。
 */

#include "key_filter.h"

#include <string.h>

#include "hpm_common.h"
#include "kbd_config.h"

#define KEY_FLT_STATIC_SHIFT   (6u)   /* 静态平滑系数 1/(1<<6) = 1/64 */
#define KEY_FLT_DYN_TH         (450u) /* 完全跟随门限（ADC LSB），N=250 */
#define KEY_FLT_RAMP           (200u) /* 自适应斜坡宽度（ADC LSB） */
#define KEY_FLT_HOLD_CNT       (24u)  /* 动态保持采样数（3ms @8kHz） */
#define KEY_FLT_ALPHA_MIN      (256u >> KEY_FLT_STATIC_SHIFT)
#define KEY_FLT_ALPHA_HOLD     (24u)  /* 保持期最低系数 3/32（Q8） */
#define KEY_FLT_NOISE_N        (KEY_FLT_DYN_TH - KEY_FLT_RAMP)

#if (KEY_FLT_DYN_TH <= KEY_FLT_RAMP)
#    error "KEY_FLT_DYN_TH must be greater than KEY_FLT_RAMP"
#endif

typedef struct {
    uint16_t h1;   /* x[n-1] */
    uint16_t h2;   /* x[n-2] */
    int32_t  y_q8; /* 滤波输出，Q8 定点，避免小残差被整型截断 */
    uint8_t  init;
    uint8_t  hold; /* 动态保持计数 */
} key_flt_t;

static key_flt_t m_key_flt[KBD_KEY_NUM];
static bool s_enabled = (KEY_FILTER_DEFAULT_ENABLE != 0);

ATTR_RAMFUNC
static inline uint16_t key_flt_update(uint8_t ki, uint16_t x)
{
    key_flt_t *p = &m_key_flt[ki];
    uint16_t lo, hi, med;
    int32_t  r;
    uint32_t e, z, aq;

    if (0u == p->init)
    {
        p->init = 1u;
        p->h1   = x;
        p->h2   = x;
        p->y_q8 = (int32_t)x << 8;
        return x;
    }

    /* 3 点中值滤波 */
    lo  = (p->h1 < x) ? p->h1 : x;
    hi  = (p->h1 > x) ? p->h1 : x;
    med = (p->h2 < lo) ? lo : ((p->h2 > hi) ? hi : p->h2);
    p->h2 = p->h1;
    p->h1 = x;

    /* 残差（整数 LSB）与自适应系数（Q8） */
    r = (int32_t)med - (p->y_q8 >> 8);
    e = (r < 0) ? (uint32_t)(-r) : (uint32_t)r;
    z = (e > KEY_FLT_NOISE_N) ? (e - KEY_FLT_NOISE_N) : 0u;
    if (z > KEY_FLT_RAMP)
    {
        z = KEY_FLT_RAMP;
    }
    aq = KEY_FLT_ALPHA_MIN + ((z * (256u - KEY_FLT_ALPHA_MIN)) >> 8);

    /* 运动后保持一段快速收敛，消除松手/到底后的缓慢爬行 */
    if (e > KEY_FLT_NOISE_N)
    {
        p->hold = KEY_FLT_HOLD_CNT;
    }
    else if (p->hold > 0u)
    {
        p->hold--;
    }
    if ((p->hold > 0u) && (aq < KEY_FLT_ALPHA_HOLD))
    {
        aq = KEY_FLT_ALPHA_HOLD;
    }

    p->y_q8 += r * (int32_t)aq;

    return (uint16_t)((p->y_q8 + 128) >> 8);
}

void key_filter_reset(void)
{
    memset(m_key_flt, 0, sizeof(m_key_flt));
}

void key_filter_set_enable(bool enable)
{
    if (enable && (!s_enabled))
    {
        key_filter_reset();   /* 重新开启时清掉旧状态，避免首帧跳变 */
    }
    s_enabled = enable;
}

bool key_filter_get_enable(void)
{
    return s_enabled;
}

uint16_t key_filter_process(uint8_t ki, uint16_t x)
{
    if ((!s_enabled) || (ki >= KBD_KEY_NUM))
    {
        return x;
    }
    return key_flt_update(ki, x);
}
