#ifndef HAL_DT_H
#define HAL_DT_H

#include <stdint.h>
#include "../descriptor/hid_descriptor.h"


/* 诊断追踪通道（Diagnostic Tracking 接口，interface 3）：
 *  - WinUSB 模式：厂商自定义接口 + 批量端点；
 *  - HID 退回模式（WinUSB 关）：HID 接口 + 中断端点，免驱。
 * 本层只负责 USB 端点对接，收发队列/线程/日志格式化由上层 rotdt 实现。 */

#if HAL_USB_DT_WINUSB_ENABLE
#define HAL_DT_PACKET_SIZE      (256U)
#define HAL_DT_RX_PACKET_SIZE   (512U)
#else
#define HAL_DT_PACKET_SIZE      (64U)
#define HAL_DT_RX_PACKET_SIZE   (64U)
#endif


typedef struct {
    /* OUT 端点收到一包主机下发数据（中断上下文） */
    void (*rx)(const uint8_t *data, uint16_t len, void *ctx);
    /* IN 传输完成（中断上下文） */
    void (*tx_complete)(void *ctx);
    /* 主机完成 SET_CONFIGURATION（中断上下文） */
    void (*configured)(void *ctx);
} hal_dt_cbs_t;

/* 注册上层回调；在 USB 初始化之前调用 */
void hal_dt_set_callbacks(const hal_dt_cbs_t *cbs, void *ctx);

/* 注册 DT 接口与端点，必须在 usbd_initialize() 之前调用一次 */
void hal_dt_usb_init(uint8_t busid);

/* 主机完成 SET_CONFIGURATION 后由 hal_usb 派发 */
void hal_dt_usb_configured(uint8_t busid);

/* 启动一次 IN 传输，立即返回。data 必须在 tx_complete 回调前保持有效。
 * 返回 0 表示已启动；负值表示参数非法 / 主机未配置 / 端点忙。 */
int hal_dt_send(const void *data, uint16_t len);

#endif
