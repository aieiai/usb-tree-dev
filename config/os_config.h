#ifndef OS_CONFIG_H
#define OS_CONFIG_H

#include "FreeRTOS.h"


/* 任务是动态创建的，所有任务栈 + TCB + 队列/信号量都从这里分配。
 * 现有任务栈合计约 11KB，加上 idle/定时器任务和内核对象后留足余量。 */
#define configTOTAL_HEAP_SIZE                   ((size_t) (32 * 1024))
#define INCLUDE_xTaskGetSchedulerState          1

/* 以下栈大小按 -fstack-usage 的静态峰值 + 约 20% 余量确定（单位：字节） */
#define THREAD_STACK_DB         (1536U)     /* 峰值约 0.9~1.0KB，主要是 printf / flash */
#define THREAD_STACK_ROTCC      (3072U)
#define THREAD_STACK_CORE       (1024U)     /* 峰值约 0.5KB */
#define THREAD_STACK_DT         (1024U)     /* 峰值约 0.6KB，含 USB 发送链 */
#define THREAD_STACK_CALIB      (2560U)
#define THREAD_STACK_HID        (1024U)     /* 峰值约 0.7KB */
#define THREAD_STACK_ADV        (1024U)     /* 高级键状态机 */
#define THREAD_STACK_GP         (1024U)     /* 手柄状态聚合与发送 */

/* 线程优先级：FreeRTOS 数值越大优先级越高，0 为最低（idle）。
 * 保持与 ThreadX 版本相同的相对顺序：
 * HID > CORE > ADV/CALIB > GP/ROTCC > DB > DT。 */
#define THREAD_PRIORITY_HID     (configMAX_PRIORITIES - 16U)
#define THREAD_PRIORITY_CORE    (configMAX_PRIORITIES - 17U)
#define THREAD_PRIORITY_ADV     (configMAX_PRIORITIES - 18U)
#define THREAD_PRIORITY_CALIB   (configMAX_PRIORITIES - 18U)
#define THREAD_PRIORITY_GP      (configMAX_PRIORITIES - 19U)
#define THREAD_PRIORITY_ROTCC   (configMAX_PRIORITIES - 19U)
#define THREAD_PRIORITY_DB      (configMAX_PRIORITIES - 20U)
#define THREAD_PRIORITY_DT      (configMAX_PRIORITIES - 21U)


#endif
