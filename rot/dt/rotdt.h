// Rays Of Trace Diagnostic Tracking
#ifndef ROTDT_H
#define ROTDT_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include "rotsta.h"

enum {
    rotsta_rotdt_init_fail = ROTSTA_MAKE(rotsta_group_rotdt, 1),
};

/* 创建诊断日志队列/线程，并注册 hal_dt 回调。必须在其他模块打印日志前调用。 */
rotsta_t rotdt_init(void);

/* 写入诊断数据，可在任务或中断中调用，只做入队，不等待 USB 传输 */
void rotdt_write(const void *data, uint32_t len);
void rotdt_puts(const char *str);
void rotdt_printf(const char *fmt, ...);

/* 因缓冲区满或发送超时被丢弃的字节数 */
uint32_t rotdt_dropped(void);

/* 读取上位机下发的数据，返回实际长度；超时返回 -1 */
int rotdt_read(void *buf, uint32_t len, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif
