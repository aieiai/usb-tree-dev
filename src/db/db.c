#include "db.h"
#include "flash_layout.h"
#include "hal_flash.h"
#include "rotver.h"
#include "rotutil.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "os_config.h"

#define TAG "db: "

#ifndef DB_SNAPSHOT_SIZE
#define DB_SNAPSHOT_SIZE       (FLASH_SECTOR_SIZ)
#endif

#ifndef DB_SNAPSHOT_ENABLE
#define DB_SNAPSHOT_ENABLE     (0)
#endif
#define DB_SAVE_DELAY_MS       (5000U)
#define DB_SAVE_DELAY_TICKS    pdMS_TO_TICKS(DB_SAVE_DELAY_MS)
#define DB_SAVE_RETRY_MAX      (3U)
#define DB_ITEM_BIT(item_ty)   (1UL << (uint32_t)(item_ty))

_Static_assert(DB_ITEM_MAX <= 32U, "DB dirty mask supports at most 32 types");

typedef struct {
    uint32_t cap;
    uint32_t offset;
    const char *name;
} msg_t;

typedef struct {
    void *buf;
    uint32_t buf_size;
    uint32_t generation;
    uint8_t retry;
    bool registered;
    const msg_t msg;
} item_t;

typedef struct {
    uint32_t now_mask;
    uint32_t dirty_mask;
#if DB_SNAPSHOT_ENABLE
    uint8_t snapshot[DB_SNAPSHOT_SIZE] __attribute__((aligned(4)));
#endif
    item_t item[DB_ITEM_MAX];
} db_t;

static volatile db_t db = {
    .now_mask = 0,
    .dirty_mask = 0,
    .item[DB_ITEM_OBFAC] = { .msg = { .offset = FLASH_OBF_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBF_SIZ,   .name = "db_obf   - factory"  } },
    .item[DB_ITEM_OBMAG] = { .msg = { .offset = FLASH_OBMAG_ADDR - FLASH_BASE_ADDR, .cap = FLASH_OBMAG_SIZ, .name = "db_obmag - magnet"   } },
    .item[DB_ITEM_OBCOM] = { .msg = { .offset = FLASH_OBCOM_ADDR - FLASH_BASE_ADDR, .cap = FLASH_OBCOM_SIZ, .name = "db_obcom - common"   } },
    .item[DB_ITEM_OBI]   = { .msg = { .offset = FLASH_OBI_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBI_SIZ,   .name = "db_obi   - info"     } },
    .item[DB_ITEM_OBM]   = { .msg = { .offset = FLASH_OBM_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBM_SIZ,   .name = "db_obm   - mapping"  } },
    .item[DB_ITEM_OBA]   = { .msg = { .offset = FLASH_OBA_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBA_SIZ,   .name = "db_oba   - advanced" } },
    .item[DB_ITEM_OBR]   = { .msg = { .offset = FLASH_OBR_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBR_SIZ,   .name = "db_obr   - rgb"      } },
    .item[DB_ITEM_OBKP]  = { .msg = { .offset = FLASH_OBKP_ADDR  - FLASH_BASE_ADDR, .cap = FLASH_OBKP_SIZ,  .name = "db_obkp  - property" } },
};

static TaskHandle_t task_handle_db;
static QueueHandle_t db_req_q;

/* db_update 请求：所有运行期的脏标记/保存都由 db 线程串行处理 */
typedef struct {
    uint8_t type;
    uint8_t save_type;
    uint8_t sync;       /* 1: 保存完成后向 db_done_q 回报结果 */
} db_req_t;

#define DB_REQ_Q_LEN    (16U)

/* 同步保存的完成通知与结果，仅支持一个等待任务 */
static QueueHandle_t db_done_q;
static volatile rotsta_t db_sync_result;
static volatile bool db_sync_busy;

static bool _type_valid(db_item_ty type) 
{
    return (uint32_t)type < (uint32_t)DB_ITEM_MAX;
}

static rotsta_t _snapshot_type(db_item_ty type, db_save_ty save_type)
{
    uint32_t type_bit = DB_ITEM_BIT(type);

    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }
    if (!db.item[type].registered) {
        return rotsta_db_not_registered;
    }
    db.item[type].generation++;
    db.dirty_mask |= type_bit;
    if (save_type == DB_SAVE_TY_NOW) {
        db.now_mask |= type_bit;
    }

    return rotsta_success;
}

static rotsta_t _item_read(db_item_ty type)
{
    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }

    rotsta_t result;
    const volatile item_t *item = &db.item[type];

    memset(item->buf, 0, item->buf_size);
    result = hal_flash_read(item->msg.offset, item->buf, item->buf_size);
    if (result != rotsta_success) {
        printf(TAG "read %s failed: 0x%08x\r\n", item->msg.name, (unsigned)result);
        return result;
    }

    printf(TAG "%s loaded %u byte\r\n", item->msg.name, (unsigned)item->buf_size);
    return rotsta_success;
}

static rotsta_t _item_write(db_item_ty type, uint32_t offset, const void *data, uint32_t size)
{
    const volatile item_t *item;
    rotsta_t result;
    bool equal = false;

    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }
    item = &db.item[type];
    if ((!item->registered) || (data == NULL) || (size == 0U) ||
        ((offset & (FLASH_SECTOR_SIZ - 1U)) != 0U) || ((size & 3U) != 0U) ||
        (offset > item->buf_size) || (size > (item->buf_size - offset)) ||
        ((offset + size) > item->msg.cap)) {
        return rotsta_invalid_argument;
    }

    uint32_t flash_offset = item->msg.offset + offset;
    uint32_t erase_size = ROT_ALIGN_UP(size, FLASH_SECTOR_SIZ);
    result = hal_flash_compare(flash_offset, data, size, &equal);
    if (result != rotsta_success) {
        printf(TAG "%s compare failed: 0x%08x\r\n", item->msg.name, (unsigned)result);
        return result;
    }
    if (equal) {
        printf(TAG "%s not changed\r\n", item->msg.name);
        return rotsta_success;
    }

    result = hal_flash_erase(flash_offset, erase_size);
    if (result != rotsta_success) {
        printf(TAG "%s erase failed: 0x%08x\r\n", item->msg.name, (unsigned)result);
        return result;
    }

    result = hal_flash_write(flash_offset, data, size);
    if (result != rotsta_success) {
        printf(TAG "%s write failed: 0x%08x\r\n", item->msg.name, (unsigned)result);
        return result;
    }
    printf(TAG "%s written %u byte @%u\r\n\r\n", item->msg.name, (unsigned)size, (unsigned)offset);
    return result;
}

static rotsta_t _save_type(db_item_ty type)
{
    volatile item_t *item = &db.item[type];
    uint32_t type_bit = DB_ITEM_BIT(type);
    uint32_t generation;
    uint32_t size;
    uint32_t offset;
    const uint8_t *buf;
    rotsta_t result = rotsta_success;
#if DB_SNAPSHOT_ENABLE
    bool buffer_changed = false;
#endif
    bool dropped = false;

    generation = item->generation;
    size = item->buf_size;
    buf = (const uint8_t *)item->buf;

    if ((buf == NULL) || (size == 0U)) {
        return rotsta_db_save_fail;
    }

    for (offset = 0U; offset < size; offset += DB_SNAPSHOT_SIZE) {
        uint32_t chunk = size - offset;
        const uint8_t *data;

        if (chunk > DB_SNAPSHOT_SIZE) {
            chunk = DB_SNAPSHOT_SIZE;
        }

        data = buf + offset;

#if DB_SNAPSHOT_ENABLE
        /* Snapshot this chunk so flash always gets a coherent copy. */
        memcpy((void *)db.snapshot, data, chunk);
        data = (const uint8_t *)db.snapshot;
#endif

        result = _item_write(type, offset, data, chunk);
        if (result != rotsta_success) {
            break;
        }

#if DB_SNAPSHOT_ENABLE
        /* Keep the item dirty if the application changed this chunk while it was
         * being written, even if db_update() has not been called yet. */
        if (memcmp(buf + offset, (const void *)db.snapshot, chunk) != 0) {
            buffer_changed = true;
        }
#endif
    }

    if (result == rotsta_success) {
        item->retry = 0U;
        /* Only clear the pending flags when nothing changed during the write. */
#if DB_SNAPSHOT_ENABLE
        if ((!buffer_changed) && (item->generation == generation)) {
#else
        if (item->generation == generation) {
#endif
            db.dirty_mask &= ~type_bit;
            db.now_mask &= ~type_bit;
        }
    }
    else if (item->generation != generation) {
        /* A newer update arrived during the failed write: give it fresh retries. */
        item->retry = 0U;
    }
    else if (item->retry < DB_SAVE_RETRY_MAX) {
        item->retry++;
    }
    else {
        /* Give up so a permanently failing item is not erased/written forever. */
        db.dirty_mask &= ~type_bit;
        db.now_mask &= ~type_bit;
        item->retry = 0U;
        dropped = true;
    }

    if (result != rotsta_success) {
        if (dropped) {
            printf(TAG "save %s failed: 0x%08x, dropped\r\n", item->msg.name, (unsigned)result);
        }
        else {
            printf(TAG "save %s failed: 0x%08x, retry %u/%u\r\n", item->msg.name, (unsigned)result, (unsigned)item->retry, (unsigned)DB_SAVE_RETRY_MAX);
        }
    }
    return result;
}

static void _flush_dirty(void)
{
    uint32_t dirty;

    /* A NOW request is satisfied once this batch is attempted; failed items keep
     * their dirty bit and are retried after the normal delay, up to DB_SAVE_RETRY_MAX. */
    dirty = db.dirty_mask;
    db.now_mask = 0U;

    for (uint32_t i = 0U; i < (uint32_t)DB_ITEM_MAX; i++) {
        if ((dirty & DB_ITEM_BIT(i)) != 0U) {
            (void)_save_type((db_item_ty)i);
        }
    }
}

/* 通知 db_update_sync 的调用方：本次保存已尝试完成 */
static void _sync_done(db_item_ty type)
{
    uint8_t done = 1U;

    if (db_done_q == NULL) {
        return;
    }
    db_sync_result = ((db.dirty_mask & DB_ITEM_BIT(type)) == 0U) ? rotsta_success : rotsta_db_save_fail;
    (void)xQueueSend(db_done_q, &done, 0);
}

static void db_thread_entry(void *argument)
{
    (void)argument;

    for (;;) {
        db_req_t req;

        /* 所有运行期请求都从队列串行进入，db 状态只由本线程修改 */
        if (xQueueReceive(db_req_q, &req, portMAX_DELAY) != pdPASS) {
            continue;
        }

        if (_snapshot_type((db_item_ty)req.type, (db_save_ty)req.save_type) != rotsta_success) {
            continue;
        }

        if (req.save_type == DB_SAVE_TY_NOW) {
            printf(TAG "save successfully immediately\r\n");
            _flush_dirty();
            if (req.sync) {
                _sync_done((db_item_ty)req.type);
            }
            continue;
        }

        /* Delayed save: every new request restarts the 5s window. */
        TickType_t delay_start = xTaskGetTickCount();
        printf(TAG "ty delay waiting 5s......\r\n");
        for (;;) {
            db_req_t next;

            if (xQueueReceive(db_req_q, &next, DB_SAVE_DELAY_TICKS) == pdPASS) {
                (void)_snapshot_type((db_item_ty)next.type, (db_save_ty)next.save_type);
                if (next.save_type == DB_SAVE_TY_NOW) {
                    printf(TAG "save successfully immediately\r\n");
                    _flush_dirty();
                    if (next.sync) {
                        _sync_done((db_item_ty)next.type);
                    }
                    break;
                }
                delay_start = xTaskGetTickCount();
                continue;
            }

            printf(TAG "save successfully after a 5-second delay, elapsed=%u tick\r\n", (unsigned)(xTaskGetTickCount() - delay_start));
            _flush_dirty();
            break;
        }
    }
}

rotsta_t db_update(db_item_ty type, db_save_ty save_type)
{
    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }
    if (save_type >= DB_SAVE_TY_MAX) {
        return rotsta_db_invalid_save_type;
    }

    if ((DB_SAVE_TY_NOW == save_type) && (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED)) {
        /* 调度器启动前只有当前上下文访问 db，直接同步处理 */
        rotsta_t result = _snapshot_type(type, save_type);
        uint32_t dirty;

        if (result != rotsta_success) {
            return result;
        }
        _flush_dirty();
        dirty = db.dirty_mask;

        if ((dirty != 0U) && (db_req_q != NULL)) {
            db_req_t retry = { .type = (uint8_t)type, .save_type = DB_SAVE_TY_NOW };
            (void)xQueueSend(db_req_q, &retry, 0); /* 保存失败：调度器启动后由 db 线程重试 */
        }
        return ((dirty & DB_ITEM_BIT(type)) == 0U) ? rotsta_success : rotsta_db_save_fail;
    }

    if (db_req_q == NULL) {
        return rotsta_db_not_init;
    }

    db_req_t req = {
        .type = (uint8_t)type,
        .save_type = (uint8_t)save_type,
        .sync = 0U,
    };
    return (xQueueSend(db_req_q, &req, 0) == pdPASS) ? rotsta_success : rotsta_db_lock_fail;
}

/* 立即保存并等待 db 线程写完 flash；同一时间只允许一个任务等待。 */
rotsta_t db_update_sync(db_item_ty type, uint32_t timeout_ms)
{
    rotsta_t result;
    uint8_t done = 0U;

    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) {
        return db_update(type, DB_SAVE_TY_NOW);
    }
    if ((db_req_q == NULL) || (db_done_q == NULL)) {
        return rotsta_db_not_init;
    }
    if (db_sync_busy) {
        return rotsta_db_lock_fail;
    }
    db_sync_busy = true;

    /* 清掉可能残留的完成消息 */
    (void)xQueueReceive(db_done_q, &done, 0);

    db_req_t req = {
        .type = (uint8_t)type,
        .save_type = (uint8_t)DB_SAVE_TY_NOW,
        .sync = 1U,
    };
    if (xQueueSend(db_req_q, &req, 0) != pdPASS) {
        db_sync_busy = false;
        return rotsta_db_lock_fail;
    }

    if (xQueueReceive(db_done_q, &done, pdMS_TO_TICKS(timeout_ms)) != pdPASS) {
        db_sync_busy = false;
        return rotsta_timeout;
    }

    result = db_sync_result;
    db_sync_busy = false;
    return result;
}

rotsta_t db_register(db_item_ty type, void *buf, uint32_t buf_size)
{
    volatile item_t *item;
    rotsta_t result;

    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }
    if ((buf == NULL) || (buf_size == 0U) || ((buf_size & 3U) != 0U) || (buf_size > db.item[type].msg.cap)) {
        return rotsta_invalid_argument;
    }

    item = &db.item[type];
    if (item->registered) {
        return ((item->buf == buf) && (item->buf_size == buf_size)) ? rotsta_success : rotsta_invalid_argument;
    }

    item->buf        = buf;
    item->buf_size   = buf_size;
    item->generation = 0U;
    item->retry      = 0U;

    result = _item_read(type);
    if (result != rotsta_success) {
        item->buf = NULL;
        item->buf_size = 0U;
        return result;
    }

    /* 只在调度器启动前由 db_init 调用，不存在并发 */
    item->registered = true;

    return rotsta_success;
}

rotsta_t db_init(void)
{
    rotsta_t result;

    result = hal_flash_init();
    if (result != rotsta_success) {
        return rotsta_db_init_fail;
    }

    db_req_q = xQueueCreate(DB_REQ_Q_LEN, sizeof(db_req_t));
    if (db_req_q == NULL) {
        return rotsta_db_init_fail;
    }

    db_done_q = xQueueCreate(1U, sizeof(uint8_t));
    if (db_done_q == NULL) {
        return rotsta_db_init_fail;
    }

    if (xTaskCreate(db_thread_entry, "task_handle_db", THREAD_STACK_DB / sizeof(StackType_t), NULL, THREAD_PRIORITY_DB, &task_handle_db) != pdPASS) {
        return rotsta_db_init_fail;
    }

    result = db_register_kbd();
    if (result != rotsta_success) {
        return rotsta_db_register_fail;
    }

    return rotsta_success;
}
