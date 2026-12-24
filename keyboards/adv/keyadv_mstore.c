/**
 * @Brief:  宏步骤独立数据区：定长 arena，记录按 4 字节对齐顺序存放，删除后压缩。
 * @Note:   宏参数池里只保存小的宏描述符（id/步数/flags），步骤数据放在本区，
 *          避免把最多 100 步（800 B）塞进统一槽位池导致每个槽位膨胀。
 */
#include "keyadv.h"
#include "db.h"
#include "flash_layout.h"

#define TAG "adv_mstore: "

#define KADV_MSTORE_MAGIC   (0x4B424D41U) /* 'KBMA' */
#define KADV_MSTORE_VER     (2U)
#define KADV_MSTORE_HDR_SIZ (32U)
#define KADV_MREC_NONE      (0xFFFFU)

/* arena 记录头：紧跟 len 字节的 kadv_step_t 数组。 */
typedef struct {
    uint16_t id;
    uint16_t len;
    uint16_t rsv[2];
} __attribute__((aligned(4))) kadv_mrec_t;

typedef struct {
    uint32_t magic;
    uint8_t  name[16];
    uint8_t  ver;
    uint8_t  rsv[3];
    uint32_t used;
    uint32_t rsv1;
    uint8_t  data[FLASH_OBMA_SIZ - KADV_MSTORE_HDR_SIZ];
} __attribute__((aligned(4))) kadv_mstore_t;

_Static_assert(sizeof(kadv_mrec_t) == 8U, "kadv_mrec_t must be 8 bytes");
_Static_assert(offsetof(kadv_mstore_t, data) == KADV_MSTORE_HDR_SIZ, "macro store header size changed");
_Static_assert(sizeof(kadv_mstore_t) == FLASH_OBMA_SIZ, "macro store must match flash area");

static kadv_mstore_t s_mstore;

static void _store_defaults(void)
{
    memset(&s_mstore, 0, sizeof(s_mstore));
    s_mstore.magic = KADV_MSTORE_MAGIC;
    s_mstore.ver = KADV_MSTORE_VER;
    s_mstore.used = 0U;
    (void)strncpy((char *)s_mstore.name, "MacroData", sizeof(s_mstore.name) - 1U);
}

static kadv_mrec_t *_find(uint16_t id)
{
    uint32_t off = 0U;

    if (id == KADV_MREC_NONE) {
        return NULL;
    }
    while (off < s_mstore.used) {
        kadv_mrec_t *p_rec = (kadv_mrec_t *)&s_mstore.data[off];

        if (p_rec->id == id) {
            return p_rec;
        }
        off += (uint32_t)sizeof(*p_rec) + p_rec->len;
    }
    return NULL;
}

static bool _id_seen(uint16_t id, uint32_t end)
{
    uint32_t off = 0U;

    while ((off + (uint32_t)sizeof(kadv_mrec_t)) <= end) {
        const kadv_mrec_t *p_rec = (const kadv_mrec_t *)&s_mstore.data[off];
        uint32_t rec_size = (uint32_t)sizeof(kadv_mrec_t) + p_rec->len;

        if (((rec_size & 3U) != 0U) || ((off + rec_size) > end)) {
            break;
        }
        if (p_rec->id == id) {
            return true;
        }
        off += rec_size;
    }
    return false;
}

static bool _store_valid(void)
{
    uint32_t used;
    uint32_t off = 0U;

    if ((s_mstore.magic != KADV_MSTORE_MAGIC) || (s_mstore.ver != KADV_MSTORE_VER) ||
        (memchr(s_mstore.name, 0, sizeof(s_mstore.name)) == NULL)) {
        return false;
    }
    used = s_mstore.used;
    if ((used > sizeof(s_mstore.data)) || ((used & 3U) != 0U)) {
        return false;
    }
    while (off < used) {
        const kadv_mrec_t *p_rec;
        uint32_t rec_size;
        uint16_t steps;

        if ((off + (uint32_t)sizeof(kadv_mrec_t)) > used) {
            return false;
        }
        p_rec = (const kadv_mrec_t *)&s_mstore.data[off];
        if (p_rec->id > (uint16_t)ADV_IDX_MAX) {
            return false;
        }
        if ((p_rec->len == 0U) || ((p_rec->len % sizeof(kadv_step_t)) != 0U)) {
            return false;
        }
        steps = (uint16_t)(p_rec->len / sizeof(kadv_step_t));
        if (steps > KBD_ADV_MACRO_STEP_MAX) {
            return false;
        }
        rec_size = (uint32_t)sizeof(kadv_mrec_t) + p_rec->len;
        if ((off + rec_size) > used) {
            return false;
        }
        if (_id_seen(p_rec->id, off)) {
            return false;
        }
        off += rec_size;
    }
    return (off == used);
}

/* 有效记录占用字节数（不含已删除空洞），用于写入前判断容量是否一定够。 */
static uint32_t _live_bytes(void)
{
    uint32_t off = 0U;
    uint32_t live = 0U;

    while (off < s_mstore.used) {
        kadv_mrec_t *p_rec = (kadv_mrec_t *)&s_mstore.data[off];

        if (p_rec->id != KADV_MREC_NONE) {
            live += (uint32_t)sizeof(*p_rec) + p_rec->len;
        }
        off += (uint32_t)sizeof(*p_rec) + p_rec->len;
    }
    return live;
}

/* 删除标记后压缩：把仍有效的记录前移并清零尾部空洞。 */
static void _compact(void)
{
    uint32_t used = s_mstore.used;
    uint32_t r = 0U;
    uint32_t w = 0U;

    while (r < used) {
        kadv_mrec_t *p_rec = (kadv_mrec_t *)&s_mstore.data[r];
        uint32_t rec_size = (uint32_t)sizeof(*p_rec) + p_rec->len;

        if (p_rec->id != KADV_MREC_NONE) {
            if (w != r) {
                memmove(&s_mstore.data[w], p_rec, rec_size);
            }
            w += rec_size;
        }
        r += rec_size;
    }
    if (w < used) {
        memset(&s_mstore.data[w], 0, used - w);
    }
    s_mstore.used = w;
}

static bool _record_set(uint16_t id, const kadv_step_t *steps, uint16_t cnt)
{
    uint16_t len;
    uint32_t need;
    kadv_mrec_t *p_old;
    kadv_mrec_t *p_rec;

    if ((id > (uint16_t)ADV_IDX_MAX) || (steps == NULL) ||
        (cnt == 0U) || (cnt > KBD_ADV_MACRO_STEP_MAX)) {
        return false;
    }
    len = (uint16_t)(cnt * sizeof(kadv_step_t));
    p_old = _find(id);
    if ((p_old != NULL) && (p_old->len == len)) {
        memcpy(p_old + 1, steps, len);
        p_old->rsv[0] = 0U;
        p_old->rsv[1] = 0U;
        return true;
    }

    need = (uint32_t)sizeof(kadv_mrec_t) + len;
    if (need > sizeof(s_mstore.data)) {
        return false;
    }
    {
        uint32_t old_size = (p_old != NULL) ? ((uint32_t)sizeof(kadv_mrec_t) + p_old->len) : 0U;

        if ((_live_bytes() - old_size + need) > sizeof(s_mstore.data)) {
            return false;
        }
    }
    if (p_old != NULL) {
        p_old->id = KADV_MREC_NONE;
    }
    if ((s_mstore.used + need) > sizeof(s_mstore.data)) {
        _compact();
    }
    if ((s_mstore.used + need) > sizeof(s_mstore.data)) {
        return false;
    }

    p_rec = (kadv_mrec_t *)&s_mstore.data[s_mstore.used];
    p_rec->id = id;
    p_rec->len = len;
    p_rec->rsv[0] = 0U;
    p_rec->rsv[1] = 0U;
    memcpy(p_rec + 1, steps, len);
    s_mstore.used += need;
    return true;
}

bool keyadv_macro_steps_read(uint16_t id, uint16_t start, kadv_step_t *out, uint16_t cnt)
{
    kadv_mrec_t *p_rec;
    uint16_t stored;
    const kadv_step_t *steps;

    if ((out == NULL) || (cnt == 0U) ||
        ((uint32_t)start + cnt > KBD_ADV_MACRO_STEP_MAX)) {
        return false;
    }
    memset(out, 0, (size_t)cnt * sizeof(*out));
    p_rec = _find(id);
    if (p_rec == NULL) {
        return false;
    }
    stored = (uint16_t)(p_rec->len / sizeof(kadv_step_t));
    steps = (const kadv_step_t *)(p_rec + 1);
    for (uint16_t i = 0U; i < cnt; i++) {
        uint32_t pos = (uint32_t)start + i;

        if (pos < stored) {
            out[i] = steps[pos];
        }
    }
    return true;
}

bool keyadv_macro_steps_patch(uint16_t id, uint16_t start, const kadv_step_t *steps, uint16_t cnt)
{
    kadv_step_t buf[KBD_ADV_MACRO_STEP_MAX];
    kadv_mrec_t *p_rec;
    uint16_t old_cnt = 0U;
    uint16_t new_cnt;

    if ((id > (uint16_t)ADV_IDX_MAX) || (steps == NULL) || (cnt == 0U) ||
        ((uint32_t)start + cnt > KBD_ADV_MACRO_STEP_MAX)) {
        return false;
    }
    memset(buf, 0, sizeof(buf));
    p_rec = _find(id);
    if (p_rec != NULL) {
        old_cnt = (uint16_t)(p_rec->len / sizeof(kadv_step_t));
        if (old_cnt > KBD_ADV_MACRO_STEP_MAX) {
            old_cnt = KBD_ADV_MACRO_STEP_MAX;
        }
        memcpy(buf, p_rec + 1, (size_t)old_cnt * sizeof(kadv_step_t));
    }
    new_cnt = (uint16_t)(start + cnt);
    if (new_cnt < old_cnt) {
        new_cnt = old_cnt;
    }
    memcpy(&buf[start], steps, (size_t)cnt * sizeof(kadv_step_t));
    return _record_set(id, buf, new_cnt);
}

bool keyadv_macro_store_remove(uint16_t id)
{
    kadv_mrec_t *p_rec = _find(id);

    if (p_rec == NULL) {
        return false;
    }
    p_rec->id = KADV_MREC_NONE;
    _compact();
    return true;
}

void keyadv_macro_store_reset(void)
{
    _store_defaults();
}

bool keyadv_macro_store_prune(void)
{
    uint32_t off = 0U;
    bool changed = false;

    while (off < s_mstore.used) {
        kadv_mrec_t *p_rec = (kadv_mrec_t *)&s_mstore.data[off];
        uint32_t rec_size = (uint32_t)sizeof(*p_rec) + p_rec->len;

        if ((p_rec->id != KADV_MREC_NONE) &&
            !keyadv_slot_used(ADV_MACRO, p_rec->id)) {
            p_rec->id = KADV_MREC_NONE;
            changed = true;
        }
        off += rec_size;
    }
    if (changed) {
        _compact();
    }
    return changed;
}

rotsta_t keyadv_macro_db_register(void)
{
    rotsta_t result = db_register(DB_ITEM_OBMA, &s_mstore, (uint32_t)sizeof(s_mstore));

    if (result != rotsta_success) {
        printf(TAG "obma register failed: 0x%08x\r\n", (unsigned)result);
        return result;
    }
    if (!_store_valid()) {
        printf(TAG "macro store invalid, write defaults\r\n");
        _store_defaults();
        result = db_update(DB_ITEM_OBMA, DB_SAVE_TY_NOW);
        if (result != rotsta_success) {
            printf(TAG "macro default save failed: 0x%08x\r\n", (unsigned)result);
        }
    }
    return result;
}
