#include "db.h"
#include "flash_layout.h"
#include "hal_flash.h"
#include "rotutil.h"

#include "FreeRTOS.h"
#include "task.h"
#include "os_config.h"
#include "rotatomic.h"

#define TAG "db: "

#ifndef DB_SNAPSHOT_SIZE
#define DB_SNAPSHOT_SIZE        (FLASH_SECTOR_SIZ)
#endif

#ifndef DB_SNAPSHOT_ENABLE
#define DB_SNAPSHOT_ENABLE      (0)
#endif

/*
 * 延迟落盘窗口：窗口内每来一条新通知都重新计时（防抖），停止修改
 * DB_SAVE_DELAY_MS 后统一写一次，连续改配置不会反复擦写 flash。
 */
#define DB_SAVE_DELAY_MS        (5000U)
#define DB_SAVE_DELAY_TICKS     pdMS_TO_TICKS(DB_SAVE_DELAY_MS)

/* 单条目写失败的重试上限：重试同样走延迟窗口退避，用完就丢弃，
 * 避免对着坏 flash 无限擦写。 */
#define DB_SAVE_RETRY_MAX       (3U)

/* 抢"落盘权"的最长等待。持有者是 db_update_sync 的调用者，持锁时间 = 一条数据的写入时间 */
#define DB_FLUSH_WAIT_MS        (1000U)

/*
 * db 线程的通知位。通知只携带"要做哪种落盘"，要写哪些数据全部记在
 * item[].dirty 里 —— 一条通知即可覆盖任意多个条目的批量修改，
 * 所以这里既不需要队列，也不需要按条目排队的中转缓冲。
 */
#define DB_NOTIFY_SAVE_NOW      (1UL << 0)
#define DB_NOTIFY_SAVE_LATER    (1UL << 1)
#define DB_ITEM_BIT(item_ty)    (1UL << (uint32_t)(item_ty))
#define DB_NOTIFY_MASK          (DB_NOTIFY_SAVE_NOW | DB_NOTIFY_SAVE_LATER)

typedef struct {
    uint32_t cap;
    uint32_t offset;
    const char *name;
} msg_t;

typedef struct {
    volatile uint32_t dirty;    /* 1: 相对 flash 有改动，等待落盘（原子存取） */
    uint8_t retry;              /* 落盘失败的重试计数，只由持有落盘权的上下文改写 */
    bool registered;
    void *buf;
    uint32_t buf_size;
    const msg_t msg;
} item_t;

typedef struct {
#if DB_SNAPSHOT_ENABLE
    uint8_t snapshot[DB_SNAPSHOT_SIZE] __attribute__((aligned(4)));
#endif
    item_t item[DB_ITEM_MAX];
} db_t;

static db_t db = {
    .item[DB_ITEM_OBFAC] = { .msg = { .offset = FLASH_OBF_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBF_SIZ,   .name = "db_obf   - factory"  } },
    .item[DB_ITEM_OBMAG] = { .msg = { .offset = FLASH_OBMAG_ADDR - FLASH_BASE_ADDR, .cap = FLASH_OBMAG_SIZ, .name = "db_obmag - magnet"   } },
    .item[DB_ITEM_OBCOM] = { .msg = { .offset = FLASH_OBCOM_ADDR - FLASH_BASE_ADDR, .cap = FLASH_OBCOM_SIZ, .name = "db_obcom - common"   } },
    .item[DB_ITEM_OBI]   = { .msg = { .offset = FLASH_OBI_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBI_SIZ,   .name = "db_obi   - info"     } },
    .item[DB_ITEM_OBM]   = { .msg = { .offset = FLASH_OBM_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBM_SIZ,   .name = "db_obm   - mapping"  } },
    .item[DB_ITEM_OBA]   = { .msg = { .offset = FLASH_OBA_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBA_SIZ,   .name = "db_oba   - advanced" } },
    .item[DB_ITEM_OBMA]  = { .msg = { .offset = FLASH_OBMA_ADDR  - FLASH_BASE_ADDR, .cap = FLASH_OBMA_SIZ,  .name = "db_obma  - macro data" } },
    .item[DB_ITEM_OBR]   = { .msg = { .offset = FLASH_OBR_ADDR   - FLASH_BASE_ADDR, .cap = FLASH_OBR_SIZ,   .name = "db_obr   - rgb"      } },
    .item[DB_ITEM_OBKP]  = { .msg = { .offset = FLASH_OBKP_ADDR  - FLASH_BASE_ADDR, .cap = FLASH_OBKP_SIZ,  .name = "db_obkp  - property" } },
};

static TaskHandle_t db_task_handle = NULL;
/* 落盘权：db 线程的批量落盘和 db_update_sync 的单条落盘共用，保证任一时刻只有一个上下文写 flash */
static volatile uint8_t db_flush_busy;

static bool _type_valid(db_item_ty type)
{
    return (uint32_t)type < (uint32_t)DB_ITEM_MAX;
}

static bool _item_ready(db_item_ty type)
{
    return _type_valid(type) &&
           db.item[type].registered &&
           (db.item[type].buf != NULL) &&
           (db.item[type].buf_size != 0U);
}

/* 调度器启动前、或者 db 线程没建起来时，没有线程可以接收通知 */
static bool _thread_available(void)
{
    return (db_task_handle != NULL) && (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);
}

/*
 * 唤醒 db 线程，只带"动作"（立即 / 延迟）。ISR 里也能调用：
 * 通知位是累加的，同一批里来多少条更新都只多一次上下文切换。
 */
static void _notify(uint32_t bits)
{
    if (db_task_handle == NULL) {
        return;
    }

    if (xPortIsInsideInterrupt() != pdFALSE) {
        BaseType_t higher_priority_task_woken = pdFALSE;
        if (xTaskNotifyFromISR(db_task_handle, bits, eSetBits, &higher_priority_task_woken) == pdPASS) {
            portYIELD_FROM_ISR(higher_priority_task_woken);
        }
    }
    else {
        (void)xTaskNotify(db_task_handle, bits, eSetBits);
    }
}

/* 置脏标记：更新方只做这一件事，写 flash 全部由持有落盘权的上下文完成 */
static void _dirty_mark(db_item_ty type)
{
    rotaomc_write(db.item[type].dirty, 1U);
}

/* 取出并清零脏标记。写的过程中应用再改会重新置 1，下一轮落盘再写一遍，
 * 所以不需要像原来那样额外维护代际号来判断"写期间有没有新改动"。 */
static bool _dirty_take(db_item_ty type)
{
    return (rotaomc_swap(db.item[type].dirty, 0U) != 0U);
}

static bool _flush_claim(uint32_t timeout_ms)
{
    TickType_t start;

    if (rotaomc_try_claim(db_flush_busy)) {
        return true;
    }
    /* 调度器没跑（开机初始化）、中断里不能阻塞、或者明确不等待：抢不到就算失败 */
    if ((timeout_ms == 0U) ||
        (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) ||
        (xPortIsInsideInterrupt() != pdFALSE)) {
        return false;
    }

    start = xTaskGetTickCount();
    while ((TickType_t)(xTaskGetTickCount() - start) < pdMS_TO_TICKS(timeout_ms)) {
        /* 持有者一定跑得动（它在写 flash，不会反过来等本上下文），让出 CPU 等它写完 */
        vTaskDelay(1U);
        if (rotaomc_try_claim(db_flush_busy)) {
            return true;
        }
    }
    return false;
}

static void _flush_unclaim(void)
{
    rotaomc_unclaim(db_flush_busy);
}

static rotsta_t _item_read(db_item_ty type)
{
    item_t *item = &db.item[type];
    rotsta_t result;

    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }

    memset(item->buf, 0, item->buf_size);
    result = hal_flash_read(item->msg.offset, item->buf, item->buf_size);
    if (result != rotsta_success) {
        printf(TAG "read %s failed: 0x%08x\r\n", item->msg.name, (unsigned)result);
        return result;
    }

    printf(TAG "%s loaded %u byte\r\n", item->msg.name, (unsigned)item->buf_size);
    return rotsta_success;
}

/* 写一个条目的一个分片。先比对再擦写：内容没变就不动 flash，省掉一次擦写寿命。 */
static rotsta_t _item_write(item_t *item, uint32_t offset, const void *data, uint32_t size)
{
    rotsta_t result;
    uint32_t flash_offset;
    uint32_t erase_size;
    bool equal = false;

    if ((!item->registered) || (data == NULL) || (size == 0U) ||
        ((offset & (FLASH_SECTOR_SIZ - 1U)) != 0U) || ((size & 3U) != 0U) ||
        (offset > item->buf_size) || (size > (item->buf_size - offset)) ||
        ((offset + size) > item->msg.cap)) {
        return rotsta_invalid_argument;
    }

    flash_offset = item->msg.offset + offset;
    erase_size = ROT_ALIGN_UP(size, FLASH_SECTOR_SIZ);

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
    printf(TAG "%s written %u byte @%u\r\n", item->msg.name, (unsigned)size, (unsigned)offset);
    return result;
}

/*
 * 把一个条目落盘。必须在持有落盘权时调用。
 * 返回的是这一次写入的真实结果，调用者（db_update_sync）可以直接拿去回包。
 */
static rotsta_t _save_item(db_item_ty type)
{
    item_t *item = &db.item[type];
    rotsta_t result = rotsta_success;
    const uint8_t *buf;
    uint32_t size;
    uint32_t offset;
#if DB_SNAPSHOT_ENABLE
    bool buffer_changed = false;
#endif

    if (!_item_ready(type)) {
        return rotsta_db_not_registered;
    }

    if (!_dirty_take(type)) {
        item->retry = 0U;
        return rotsta_success;  /* 没有改动，flash 里已经是这份数据 */
    }

    buf = (const uint8_t *)item->buf;
    size = item->buf_size;

    for (offset = 0U; offset < size; offset += DB_SNAPSHOT_SIZE) {
        uint32_t chunk = size - offset;
        const uint8_t *data = buf + offset;

        if (chunk > DB_SNAPSHOT_SIZE) {
            chunk = DB_SNAPSHOT_SIZE;
        }

#if DB_SNAPSHOT_ENABLE
        /* 抓一份快照再写，保证 flash 拿到的一定是同一时刻的完整数据 */
        memcpy(db.snapshot, data, chunk);
        data = (const uint8_t *)db.snapshot;
#endif

        result = _item_write(item, offset, data, chunk);
        if (result != rotsta_success) {
            break;
        }

#if DB_SNAPSHOT_ENABLE
        /* 应用在写 flash 期间改了缓冲，且还没调用 db_update：同样要补一次落盘 */
        if (memcmp(buf + offset, db.snapshot, chunk) != 0) {
            buffer_changed = true;
        }
#endif
    }

    if (result == rotsta_success) {
        item->retry = 0U;
#if DB_SNAPSHOT_ENABLE
        if (buffer_changed) {
            _dirty_mark(type);
            _notify(DB_NOTIFY_SAVE_LATER);
        }
#endif
        return rotsta_success;
    }

    /* 失败：重新置脏，让 db 线程在下一个延迟窗口重试；用完次数就丢弃 */
    if (item->retry < DB_SAVE_RETRY_MAX) {
        item->retry++;
        _dirty_mark(type);
        _notify(DB_NOTIFY_SAVE_LATER);
        printf(TAG "save %s failed: 0x%08x, retry %u/%u\r\n", item->msg.name, (unsigned)result,
               (unsigned)item->retry, (unsigned)DB_SAVE_RETRY_MAX);
    }
    else {
        item->retry = 0U;
        printf(TAG "save %s failed: 0x%08x, dropped\r\n", item->msg.name, (unsigned)result);
    }
    return result;
}

/* 把所有已注册条目里带脏标记的写一遍。必须在持有落盘权时调用。 */
static void _flush_dirty(void)
{
    for (uint32_t i = 0U; i < (uint32_t)DB_ITEM_MAX; i++) {
        if (_item_ready((db_item_ty)i)) {
            (void)_save_item((db_item_ty)i);
        }
    }
}

/* db 线程用：抢落盘权 → 批量写 → 放权。抢不到说明同步保存在写，交给下一轮。 */
static void _flush_batch(void)
{
    if (!_flush_claim(DB_FLUSH_WAIT_MS)) {
        printf(TAG "flush busy, save later\r\n");
        _notify(DB_NOTIFY_SAVE_LATER);
        return;
    }
    _flush_dirty();
    _flush_unclaim();
}

static void _thread_entry_db(void *argument)
{
    uint32_t pending = 0U;

    (void)argument;

    /* 开机阶段的更新是在调用者上下文同步写掉的（那时还没有线程）。
     * 这里只补一次底：万一某次写失败留下脏标记，线程一起来就重写，
     * 不用等到下一次用户修改。没有脏数据时这里什么都不做。 */
    _flush_batch();

    for (;;) {
        uint32_t bits = 0U;

        /* 没有待处理动作时无限等通知；通知位在等待里会被 xTaskNotifyWait 清掉 */
        if (pending == 0U) {
            if (xTaskNotifyWait(0U, 0xFFFFFFFFU, &bits, portMAX_DELAY) != pdPASS) {
                continue;
            }
            pending |= (bits & DB_NOTIFY_MASK);
        }

        if ((pending & DB_NOTIFY_SAVE_NOW) != 0U) {
            /* 立即落盘：当前所有脏条目一次写完，不等延迟窗口 */
            pending &= ~DB_NOTIFY_MASK;
            printf(TAG "save now\r\n");
            _flush_batch();
            continue;
        }

        if ((pending & DB_NOTIFY_SAVE_LATER) != 0U) {
            /* 延迟落盘：窗口内每来一条新通知就把 5s 重新计时；
             * 期间等到了 NOW 就立刻落盘。 */
            for (;;) {
                if (xTaskNotifyWait(0U, 0xFFFFFFFFU, &bits, DB_SAVE_DELAY_TICKS) != pdPASS) {
                    break;
                }
                pending |= (bits & DB_NOTIFY_MASK);
                if ((pending & DB_NOTIFY_SAVE_NOW) != 0U) {
                    break;
                }
            }
            pending &= ~DB_NOTIFY_MASK;
            printf(TAG "save later done\r\n");
            _flush_batch();
        }
    }
}

rotsta_t db_update(db_item_ty type, db_save_ty save_type)
{
    rotsta_t result;

    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }
    if (save_type >= DB_SAVE_TY_MAX) {
        return rotsta_db_invalid_save_type;
    }
    if (!_item_ready(type)) {
        return rotsta_db_not_registered;
    }

    /* 没有 db 线程（开机初始化 / 线程创建失败）：当前上下文直接写，
     * 这样返回值仍是真实的写入结果，初始化里的默认值也不会丢。 */
    if (!_thread_available()) {
        _dirty_mark(type);
        if (!_flush_claim(DB_FLUSH_WAIT_MS)) {
            /* 写不了：留个延迟请求，等 db 线程能跑的时候补写 */
            _notify(DB_NOTIFY_SAVE_LATER);
            return rotsta_db_lock_fail;
        }
        result = _save_item(type);
        _flush_unclaim();
        return result;
    }

    _dirty_mark(type);
    _notify((save_type == DB_SAVE_TY_NOW) ? DB_NOTIFY_SAVE_NOW : DB_NOTIFY_SAVE_LATER);
    return rotsta_success;
}

/*
 * 同步保存：保证返回时本条目的数据已经写进 flash。
 *
 * 做法是"分工不变、执行者变"：db 线程仍是批量落盘的唯一执行者，
 * 这里只是抢到落盘权后在本上下文写完这一个条目，然后直接返回这次
 * 写入的真实结果。既不用等 db 线程回报（省掉完成队列），也不用轮询。
 *
 * 只允许在任务上下文调用（会 vTaskDelay 等待落盘权）。
 */
rotsta_t db_update_sync(db_item_ty type, uint32_t timeout_ms)
{
    rotsta_t result;

    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }
    if (!_item_ready(type)) {
        return rotsta_db_not_registered;
    }
    /* 同步保存要等落盘权，中断上下文不能用（会 vTaskDelay） */
    if (xPortIsInsideInterrupt() != pdFALSE) {
        return rotsta_not_supported;
    }

    /* 没有 db 线程：db_update 本身就是同步写 */
    if (!_thread_available()) {
        return db_update(type, DB_SAVE_TY_NOW);
    }

    if (!_flush_claim(timeout_ms)) {
        return rotsta_timeout;
    }

    _dirty_mark(type);
    result = _save_item(type);
    _flush_unclaim();

    return result;
}

rotsta_t db_register(db_item_ty type, void *buf, uint32_t buf_size)
{
    item_t *item;
    rotsta_t result;

    if (!_type_valid(type)) {
        return rotsta_db_invalid_type;
    }
    /* buf 要 4 字节对齐，和 flash 读写的最小单位保持一致 */
    if ((buf == NULL) || (buf_size == 0U) || (((uintptr_t)buf & 3U) != 0U) ||
        ((buf_size & 3U) != 0U) || (buf_size > db.item[type].msg.cap)) {
        return rotsta_invalid_argument;
    }

    item = &db.item[type];
    if (item->registered) {
        return ((item->buf == buf) && (item->buf_size == buf_size)) ? rotsta_success : rotsta_invalid_argument;
    }

    item->buf = buf;
    item->buf_size = buf_size;
    item->retry = 0U;
    item->dirty = 0U;

    result = _item_read(type);
    if (result != rotsta_success) {
        item->buf = NULL;
        item->buf_size = 0U;
        return result;
    }

    /* 只在调度器启动前由 db_init() 调用，不存在并发 */
    item->registered = true;

    return rotsta_success;
}

rotsta_t db_init(void)
{
    rotsta_t result;

    result = hal_flash_init();
    if (rotsta_success != result) {
        return rotsta_db_init_fail;
    }

    /* 先注册并加载数据（此时调度器没跑，db_update 走同步写），再建线程 */
    result = db_register_kbd();
    if (rotsta_success != result) {
        return rotsta_db_register_fail;
    }

    if (NULL == db_task_handle) {
        if (pdPASS != xTaskCreate(_thread_entry_db, "task_db", THREAD_STACK_DB, NULL, THREAD_PRIORITY_DB, &db_task_handle)) {
            db_task_handle = NULL;
            return rotsta_db_init_fail;
        }
    }

    return rotsta_success;
}
