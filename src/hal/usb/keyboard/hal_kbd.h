#ifndef HAL_KBD_H
#define HAL_KBD_H

#include <stdint.h>
#include <string.h>


/* 键盘接口（interface 0）：只负责 USB 端点对接。
 * 发送完成、LED 输出等事件通过回调交给上层，不在 HAL 内建任务/队列。 */

/* 单个 IN 报告的最大长度：NKRO 报告为 1 + 29 字节，这里留出余量 */
#define HAL_KBD_REPORT_MAX  (32U)
/* LED Output 报告长度（EP 0x01 的 mps 是 8） */
#define HAL_KBD_LED_OUT_MAX (8U)

typedef struct {
    /* IN 报告传输完成（中断上下文） */
    void (*tx_complete)(void *ctx);
    /* 主机下发 LED 位图（中断上下文）：bit0..4 = Num/Caps/Scroll/Compose/Kana */
    void (*led)(uint8_t leds, void *ctx);
} hal_kbd_cbs_t;

/* 注册上层回调；在 hal_kbd_send 之前调用 */
void hal_kbd_set_callbacks(const hal_kbd_cbs_t *cbs, void *ctx);

/* 启动一次 IN 报告传输，立即返回。
 * 返回 0 表示已启动；负值表示未配置 / 长度非法 / 端点忙。
 * 完成后通过 tx_complete 通知上层。 */
int hal_kbd_send(const uint8_t *report, uint16_t len);

/* USB 世代计数：RESET/DISCONNECTED/CONFIGURED 事件时递增，
 * 供 keycore 检测重枚举并清零 HID 状态。 */
uint32_t hal_kbd_usb_generation(void);


#endif
