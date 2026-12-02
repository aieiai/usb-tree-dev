/**
 * @Author: wj
 * @Brief:  key advanced.
 * @Date:   2024/07/02
 */

#ifndef KEY_ADVANCED_H
#define KEY_ADVANCED_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "rotsta.h"
#include "keycode.h"

#define MAGIC_OBA 0x41424F5FU /* "_OBA" */
#define OBA_VER   1U

#define KADV_SLOT_MAX       (40U)   /* 高级键定义最大条目数 */
#define KADV_SOCD_MAX       (8U)    /* 同时生效的 SOCD 规则最大数量 */

#define KADV_TAP_MS         (200U)  /* MT/TGL 单击与按住判定时长 */
#define KADV_TAP_HOLD_MS    (8U)    /* MT 单击输出最短保持时长，保证主机能收到按下和抬起 */
/* keyadv 事件处理返回的待刷新报告 */
enum {
    KADV_DIRTY_KBD = (1U << 0),
    KADV_DIRTY_CSM = (1U << 1),
    KADV_DIRTY_SYS = (1U << 2),
};

/* SOCD 模式，顺序与上位机选项一致 */
enum {
    KADV_SOCD_LAST = 0,     /* 后输入优先 */
    KADV_SOCD_K1,           /* 按键 1 绝对优先 */
    KADV_SOCD_K2,           /* 按键 2 绝对优先 */
    KADV_SOCD_NEUTRAL,      /* 中立：两键同按时都不输出 */
    KADV_SOCD_MD_MAX,
};

/* 单条高级键定义，键位映射通过 KCT_ADV 的 co 引用其下标 */
typedef struct {
    uint32_t p1;            /* MT: 单击键码, TGL: 切换键码, SOCD: 按键 1 物理键序号 */
    uint32_t p2;            /* MT: 按住键码, SOCD: 按键 2 物理键序号 */
    uint8_t  ty;            /* ADV_MT / ADV_TGL / ADV_SOCD */
    uint8_t  md;            /* SOCD 模式，其它类型填 0 */
    uint16_t rsv;
} __attribute__((aligned(4))) kadv_def_t;

/* on-board advanced */
typedef struct {
    uint32_t magic;
    uint32_t crc32;
    uint32_t version;
    uint8_t  name[32];

    uint8_t  cnt;           /* 有效定义数量 */
    uint8_t  rsv[3];

    kadv_def_t def[KADV_SLOT_MAX];
} __attribute__((aligned(4))) oba_t;

extern oba_t g_oba;

rotsta_t oba_db_register(void);
rotsta_t keyadv_init(void);

/* core 调用：SOCD 归属查询 */
bool keyadv_socd_owns(uint8_t ki);

/* core 调用：按键事件投递到高级键线程（非阻塞），返回需要额外刷新的报告 */
uint8_t keyadv_post_socd_press(uint8_t ki, const rotkc_t *pkc);
uint8_t keyadv_post_socd_release(uint8_t ki);
uint8_t keyadv_post_slot_press(uint8_t ki, const rotkc_t *pkc);
uint8_t keyadv_post_slot_release(uint8_t ki);

/* core 每帧调用：应用高级键线程产生的输出动作 */
uint8_t keyadv_apply_actions(void);

/* 校准挂起 / USB 故障：失效在途事件与动作，并释放高级键输出 */
uint8_t keyadv_reset(void);

#endif /* KEY_ADVANCED_H */
