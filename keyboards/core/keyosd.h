#ifndef KEY_OS_DETECTION_H
#define KEY_OS_DETECTION_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 与 QMK quantum/os_detection.h 的 os_variant_t 一一对应。
 * QMK 没有 OS_ANDROID；Android/ChromeOS 主机通常落到 OS_UNSURE 或 OS_LINUX。 */
typedef enum {
    OS_UNSURE = 0,
    OS_LINUX,
    OS_WINDOWS,
    OS_MACOS,
    OS_IOS,
} os_variant_t;

/* 判定稳定窗口（QMK 的 OS_DETECTION_DEBOUNCE，2024 起默认 250 ms）。
 * 指最后一包 SETUP 之后静默这么久才对外报告，避免枚举中途反复改判。 */
#ifndef KEYOSD_DEBOUNCE_MS
#define KEYOSD_DEBOUNCE_MS 250
#endif

/* 调试：保存收到的 GET_DESCRIPTOR wLength 序列，便于按本机描述符重新标定。 */
#ifndef KEYOSD_DEBUG
#define KEYOSD_DEBUG 0
#endif
#ifndef KEYOSD_STORED_SETUPS
#define KEYOSD_STORED_SETUPS 50
#endif

struct usb_setup_packet;

/* USB 事件旁路：IRQ 上下文调用，在 RESET/DISCONNECTED 时清状态。 */
void keyosd_usb_event(uint8_t event);

/* 每个 SETUP 包：IRQ 上下文调用（由 usbd_core 的 usbd_setup_observer 转进来）。 */
void keyosd_process_setup(const struct usb_setup_packet *setup);

/* 等价于 QMK 的 process_wlength()，单独导出便于主机侧测试喂序列。ISR 上下文。 */
void keyosd_process_wlength(uint16_t w_length);

/* 结算去抖并发布结果；任务上下文。不调也可以，detected_host_os() 会惰性调用。
 * 若想在插入时自动触发 keyosd_changed()，再从任意周期任务里调它。 */
void keyosd_task(void);

/* QMK 同名 API；内部先结算去抖，返回稳定结果，未判定时为 OS_UNSURE。 */
os_variant_t detected_host_os(void);

/* 清空本轮采集；重新枚举（手柄模式切换、拔插）时必须调用。 */
void keyosd_reset(void);

/* 判定结果变化时回调（弱符号，默认空实现），任务上下文。 */
void keyosd_changed(os_variant_t os);

/* 打印本轮 wLength 序列（KEYOSD_DEBUG=1 时有效）。 */
void keyosd_dump(void);

#ifdef __cplusplus
}
#endif

#endif /* KEY_OS_DETECTION_H */
