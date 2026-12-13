/**
 * @Brief:  RS（Rappy Snappy）：监测两个物理键，激活按下更深的那个。
 * @Note:   两键同时处于触发状态时按当前行程深度比较；深度相同时退化为
 *          md 指定的 SOCD 判定。比较只在两键都按下时进行，1 ms 轮询一次。
 */
#include "keyadv_int.h"
#include "keyevt.h"

#define RS_POOL_MAX  (8U)
#define RS_PAIR_NONE (0xFFU)
/* 深度比较回差（µm），避免两键深度接近时输出来回抖动。 */
#define RS_HYST_UM   (50.0f)

/* 一对物理键的 RS 运行状态；out 是当前真正输出的那一侧。 */
typedef struct {
    uint8_t  used;
    uint8_t  k1;
    uint8_t  k2;
    uint8_t  d1;    /* keys[0] 物理按下 */
    uint8_t  d2;    /* keys[1] 物理按下 */
    uint8_t  out;   /* 0：无输出；1：输出 c1；2：输出 c2 */
    uint8_t  last;  /* 最近按下的一侧：1/2 */
    uint8_t  md;    /* 深度相同时的判定模式 ADV_SOCD_MD_* */
    uint32_t c1;    /* keys[0] 按下时缓存的键码 */
    uint32_t c2;    /* keys[1] 按下时缓存的键码 */
} rs_pair_t;

static rs_pair_t rs_pool[RS_POOL_MAX];

/* 读取当前行程深度（µm）；无效/负值按 0 处理。 */
static float _depth_um(uint8_t ki)
{
    float dst = *(volatile float *)&g_keyevt[ki].dst;

    return (dst > 0.0f) ? dst : 0.0f;
}

/* 两键同按时比较深度；差值在回差内时用 md 判定。 */
static uint8_t _want(const rs_pair_t *p_pair)
{
    if ((p_pair->d1 != 0U) && (p_pair->d2 != 0U)) {
        float d1 = _depth_um(p_pair->k1);
        float d2 = _depth_um(p_pair->k2);

        if (d1 > (d2 + RS_HYST_UM)) {
            return 1U;
        }
        if (d2 > (d1 + RS_HYST_UM)) {
            return 2U;
        }
        switch (p_pair->md) {
            case ADV_SOCD_MD_K1:
                return 1U;
            case ADV_SOCD_MD_K2:
                return 2U;
            case ADV_SOCD_MD_NEUTRAL:
                return 0U;
            case ADV_SOCD_MD_LAST:
            default:
                return p_pair->last;
        }
    }
    return (p_pair->d1 != 0U) ? 1U : ((p_pair->d2 != 0U) ? 2U : 0U);
}

/* 输出状态变化：先抬起旧键，再按下新键。 */
static void _apply(rs_pair_t *p_pair, uint8_t idx)
{
    uint8_t want = _want(p_pair);
    uint16_t src = ADV_SRC(ADV_RS, idx);
    rotkc_t kc;

    if (want == p_pair->out) {
        return;
    }
    if (p_pair->out == 1U) {
        kc.code = p_pair->c1;
        (void)adv_act_up(&kc, src);
    }
    else if (p_pair->out == 2U) {
        kc.code = p_pair->c2;
        (void)adv_act_up(&kc, src);
    }
    p_pair->out = want;
    if (want == 1U) {
        kc.code = p_pair->c1;
        (void)adv_act_down(&kc, src);
    }
    else if (want == 2U) {
        kc.code = p_pair->c2;
        (void)adv_act_down(&kc, src);
    }
}

/* 查找同按键对的运行状态。 */
static rs_pair_t *_pair_find(uint8_t k1, uint8_t k2)
{
    for (uint8_t i = 0U; i < RS_POOL_MAX; i++) {
        rs_pair_t *p_pair = &rs_pool[i];

        if ((p_pair->used != 0U) && (p_pair->k1 == k1) && (p_pair->k2 == k2)) {
            return p_pair;
        }
    }
    return NULL;
}

/* 查找或分配按键对的运行状态；池满返回 NULL。 */
static rs_pair_t *_pair_alloc(uint8_t k1, uint8_t k2)
{
    rs_pair_t *p_pair = _pair_find(k1, k2);

    if (p_pair != NULL) {
        return p_pair;
    }
    for (uint8_t i = 0U; i < RS_POOL_MAX; i++) {
        p_pair = &rs_pool[i];
        if (p_pair->used == 0U) {
            memset(p_pair, 0, sizeof(*p_pair));
            p_pair->used = 1U;
            p_pair->k1 = k1;
            p_pair->k2 = k2;
            return p_pair;
        }
    }
    return NULL;
}

/* 规则失效（配置已删除/类型已改）时把该键当普通键透传。 */
static void _pass_down(adv_pair_key_t *p_key, const rotkc_t *pkc)
{
    p_key->active = 1U;
    p_key->pair = RS_PAIR_NONE;
    p_key->side = 0xFFU;
    p_key->code = pkc->code;
    (void)adv_act_down(pkc, ADV_SRC(ADV_RS, 0U));
}

/* 按下：找到包含该物理键的规则，更新两侧状态并立即比较一次深度。 */
bool adv_rs_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now)
{
    kadv_def_t def;
    adv_pair_key_t *p_key;
    rs_pair_t *p_pair;
    uint8_t idx = RS_PAIR_NONE;
    uint8_t side;
    uint8_t pair_idx;

    (void)now;
    if ((ki >= KBD_KEY_MAX) || (pkc == NULL) || (pkc->code == 0U)) {
        return false;
    }
    if (adv_key_prepare(ki, ADV_RS) == NULL) {
        return false;
    }
    p_key = &adv_keys[ki].rs;
    if (p_key->active != 0U) {
        /* 正常不会出现重复按下；保持原状态，避免重复输出。 */
        return true;
    }

    for (uint8_t i = 0U; i < g_oba.def_cnt; i++) {
        if (!keyadv_def_get(i, ADV_RS, &def) || (def.u.rs.n != 2U) ||
            (def.u.rs.keys[0] >= KBD_KEY_MAX) || (def.u.rs.keys[1] >= KBD_KEY_MAX) ||
            (def.u.rs.keys[0] == def.u.rs.keys[1])) {
            continue;
        }
        if ((def.u.rs.keys[0] == ki) || (def.u.rs.keys[1] == ki)) {
            idx = i;
            break;
        }
    }
    if (idx == RS_PAIR_NONE) {
        _pass_down(p_key, pkc);
        return true;
    }

    p_pair = _pair_alloc(def.u.rs.keys[0], def.u.rs.keys[1]);
    if (p_pair == NULL) {
        _pass_down(p_key, pkc);
        return true;
    }
    pair_idx = (uint8_t)(p_pair - rs_pool);
    side = (ki == p_pair->k1) ? 1U : 2U;
    if ((side == 1U) && (p_pair->d1 != 0U)) {
        return true; /* 同一侧重复按下 */
    }
    if ((side == 2U) && (p_pair->d2 != 0U)) {
        return true;
    }

    p_pair->md = def.u.rs.md;
    if (side == 1U) {
        p_pair->c1 = pkc->code;
        p_pair->d1 = 1U;
    }
    else {
        p_pair->c2 = pkc->code;
        p_pair->d2 = 1U;
    }
    p_pair->last = side;
    p_key->active = 1U;
    p_key->pair = pair_idx;
    p_key->side = (uint8_t)(side - 1U);
    _apply(p_pair, pair_idx);
    return true;
}

/* 抬起：清除该侧并重新计算输出；两侧都抬起后回收运行状态。 */
void adv_rs_on_release(uint8_t ki, uint32_t now)
{
    adv_pair_key_t *p_key;
    rs_pair_t *p_pair;

    (void)now;
    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_key = &adv_keys[ki].rs;
    if (p_key->active == 0U) {
        return;
    }

    if (p_key->pair == RS_PAIR_NONE) {
        rotkc_t kc = { .code = p_key->code };

        (void)adv_act_up(&kc, ADV_SRC(ADV_RS, 0U));
    }
    else if (p_key->pair < RS_POOL_MAX) {
        uint8_t side = p_key->side;

        p_pair = &rs_pool[p_key->pair];
        if ((p_pair->used != 0U) &&
            (((side == 0U) && (p_pair->k1 == ki)) ||
             ((side == 1U) && (p_pair->k2 == ki)))) {
            if (side == 0U) {
                p_pair->d1 = 0U;
            }
            else {
                p_pair->d2 = 0U;
            }
            _apply(p_pair, p_key->pair);
            if ((p_pair->d1 == 0U) && (p_pair->d2 == 0U)) {
                memset(p_pair, 0, sizeof(*p_pair));
            }
        }
    }

    memset(p_key, 0, sizeof(*p_key));
}

/* 两键都在按下的规则需要 1 ms 比较一次深度。 */
bool adv_rs_tick(uint32_t now, uint32_t *next)
{
    bool busy = false;

    for (uint8_t i = 0U; i < RS_POOL_MAX; i++) {
        rs_pair_t *p_pair = &rs_pool[i];

        if ((p_pair->used == 0U) || (p_pair->d1 == 0U) || (p_pair->d2 == 0U)) {
            continue;
        }
        _apply(p_pair, i);
        if ((*next == 0U) || ((int32_t)((now + 1U) - *next) < 0)) {
            *next = now + 1U;
        }
        busy = true;
    }
    return busy;
}

/* 是否仍有需要深度比较的双键规则。 */
bool adv_rs_busy(void)
{
    for (uint8_t i = 0U; i < RS_POOL_MAX; i++) {
        if ((rs_pool[i].used != 0U) && (rs_pool[i].d1 != 0U) && (rs_pool[i].d2 != 0U)) {
            return true;
        }
    }
    return false;
}

/* union 槽位被其他 feature 复用前，先按抬起路径释放本键输出。 */
void adv_rs_cancel_key(uint8_t ki)
{
    adv_rs_on_release(ki, 0U);
}

/* 复位只清运行状态；已输出键由 core 的 panic 账本统一释放。 */
void adv_rs_reset(void)
{
    memset(rs_pool, 0, sizeof(rs_pool));
}
