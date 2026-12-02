#ifndef TX_TASK_CONFIG_H
#define TX_TASK_CONFIG_H


/* 以下栈大小按 -fstack-usage 的静态峰值 + 约 20% 余量确定 */
#define DB_THREAD_STACK         (1536U)     /* 峰值约 0.9~1.0KB，主要是 printf / flash */
#define ROTCC_THREAD_STACK      (3072U)
#define CORE_THREAD_STACK       (1024U)     /* 峰值约 0.5KB */
#define DT_THREAD_STACK         (1024U)     /* 峰值约 0.6KB，含 USB 发送链 */
#define CALIB_THREAD_STACK      (2560U)
#define HID_THREAD_STACK        (1024U)     /* 峰值约 0.7KB */
#define ADV_THREAD_STACK        (1024U)     /* 高级键状态机 */

/* 线程优先级：ThreadX 数值越小优先级越高，0~9 预留给内核定时器线程及系统 */
#define HID_THREAD_PRIORITY     (TX_MAX_PRIORITIES - 16U)
#define CORE_THREAD_PRIORITY    (TX_MAX_PRIORITIES - 15U)
#define ADV_THREAD_PRIORITY     (TX_MAX_PRIORITIES - 14U)   /* 与校准线程同级 */
#define CALIB_THREAD_PRIORITY   (TX_MAX_PRIORITIES - 14U)
#define ROTCC_THREAD_PRIORITY   (TX_MAX_PRIORITIES - 13U)
#define DB_THREAD_PRIORITY      (TX_MAX_PRIORITIES - 12U)
#define DT_THREAD_PRIORITY      (TX_MAX_PRIORITIES - 11U)


#endif
