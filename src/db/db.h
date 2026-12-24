#ifndef DB_H
#define DB_H

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "rotsta.h"


#define MAGIC_OBI  (0x534F4249U) /* "OBI" */
#define OBI_VER    (1U)

enum {
    rotsta_db_init_fail = ROTSTA_MAKE(rotsta_group_db, 1),
    rotsta_db_not_init,
    rotsta_db_invalid_type,
    rotsta_db_not_registered,
    rotsta_db_invalid_save_type,
    rotsta_db_save_fail,
    rotsta_db_lock_fail,
    rotsta_db_register_fail,
};

typedef enum {
    DB_ITEM_OBFAC = 0,
    DB_ITEM_OBCOM,
    DB_ITEM_OBMAG,
    DB_ITEM_OBI,
    DB_ITEM_OBM,
    DB_ITEM_OBA,
    DB_ITEM_OBMA,
    DB_ITEM_OBR,
    DB_ITEM_OBKP,
    DB_ITEM_MAX,
} db_item_ty;

typedef enum {
    DB_SAVE_TY_NOW = 0,
    DB_SAVE_TY_D5S,
    DB_SAVE_TY_MAX,
} db_save_ty;


/*
 * 数据模型：每个条目注册一块常驻缓冲（应用直接读写这块内存），
 * flash 里同一份数据的写入只由 db 完成。应用改完缓冲后调用 db_update()
 * 置脏标记并通知 db 线程，db 线程按脏标记决定写哪些条目。
 *
 * 因此不需要队列：通知只带"动作"（立即 / 延迟），要写的数据由脏标记
 * 描述，一次通知可以覆盖任意多个条目的批量修改。
 *
 * 并发约定：
 *  - db_register() 只允许在调度器启动前调用（db_init 内部完成）；
 *  - db_update() 任务/中断上下文都能调，只做"置脏 + 通知"，不碰 flash；
 *  - db_update_sync() 只允许任务上下文调用，会等待 flash 写完再返回。
 */
rotsta_t db_init(void);
rotsta_t db_register(db_item_ty type, void *buf, uint32_t buf_size);
rotsta_t db_register_kbd(void);

/*
 * 标记条目已修改。返回 rotsta_success 表示请求已受理（有 db 线程时是异步的，
 * 真实写入结果看 db 线程日志）；没有 db 线程时（开机初始化、线程创建失败）
 * 在当前上下文同步写入，返回的就是真实写入结果。
 */
rotsta_t db_update(db_item_ty type, db_save_ty save_type);

/*
 * 同步保存：保证返回时该条目的数据已经写进 flash，返回真实写入结果。
 * 用于"必须先确认落盘再往下走"的场景（例如落盘后立即重启）。
 * 只允许在任务上下文调用。
 */
rotsta_t db_update_sync(db_item_ty type, uint32_t timeout_ms);



#endif
