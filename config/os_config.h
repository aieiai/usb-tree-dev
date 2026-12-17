#ifndef OS_CONFIG_H
#define OS_CONFIG_H

#include "FreeRTOSConfig.h"

// 新增任务/队列前先用 xPortGetFreeHeapSize() 确认
#ifdef configTOTAL_HEAP_SIZE
#undef configTOTAL_HEAP_SIZE
#endif
#define configTOTAL_HEAP_SIZE               ((size_t) (20 * 1024))

#ifdef INCLUDE_xTaskGetSchedulerState
#undef INCLUDE_xTaskGetSchedulerState
#endif
#define INCLUDE_xTaskGetSchedulerState      1

// 关闭时间片轮转：同优先级任务只在自己阻塞时切换，避免 任务 tick 轮转给 高优先级 路径引入抖动
#ifdef configUSE_TIME_SLICING
#undef configUSE_TIME_SLICING
#endif
#define configUSE_TIME_SLICING              0

// 2 = 每次任务切换校验栈尾 16 字节 canary。栈大小刚按实测重定过，先开着做验证；确认稳定后可以改回 0，省掉每次切换的十几个周期
#ifdef configCHECK_FOR_STACK_OVERFLOW
#undef configCHECK_FOR_STACK_OVERFLOW
#endif
#define configCHECK_FOR_STACK_OVERFLOW      2

// 线程优先级：FreeRTOS 数值越大优先级越高，0 为最低idle
#define THREAD_PRIORITY_HID     (configMAX_PRIORITIES - 1U)
#define THREAD_PRIORITY_CORE    (configMAX_PRIORITIES - 2U)
#define THREAD_PRIORITY_FN      (configMAX_PRIORITIES - 3U)
#define THREAD_PRIORITY_ADV     (configMAX_PRIORITIES - 4U)
#define THREAD_PRIORITY_GP      (configMAX_PRIORITIES - 4U)

#define THREAD_PRIORITY_ROTCC   (configMAX_PRIORITIES - 5U)
#define THREAD_PRIORITY_DB      (configMAX_PRIORITIES - 6U)
#define THREAD_PRIORITY_CALIB   (configMAX_PRIORITIES - 7U)
#define THREAD_PRIORITY_ROTDT   (configMAX_PRIORITIES - 8U)
#define THREAD_PRIORITY_RGB     (configMAX_PRIORITIES - 9U)

/* 以下栈大小按 -fstack-usage 的静态峰值 + 约 20% 余量确定（单位：字节） */
#define THREAD_STACK_WORDS(b_)  ((b_) / sizeof(StackType_t))
#define THREAD_STACK_DB         THREAD_STACK_WORDS(1536U)
#define THREAD_STACK_ROTCC      THREAD_STACK_WORDS(3072U)
#define THREAD_STACK_CORE       THREAD_STACK_WORDS(1024U)
#define THREAD_STACK_ROTDT      THREAD_STACK_WORDS(1024U)
#define THREAD_STACK_CALIB      THREAD_STACK_WORDS(2560U)
#define THREAD_STACK_HID        THREAD_STACK_WORDS(1024U)
#define THREAD_STACK_ADV        THREAD_STACK_WORDS(1536U)
#define THREAD_STACK_GP         THREAD_STACK_WORDS(1024U)
#define THREAD_STACK_RGB        THREAD_STACK_WORDS(1024U)
#define THREAD_STACK_FN         THREAD_STACK_WORDS(1024U)


#endif
