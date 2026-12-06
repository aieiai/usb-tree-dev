/**
 * @Brief:  手柄后端：把 KCT_GP 键位聚合成手柄状态，由独立线程周期上报。
 *          只负责手柄输入状态与发送节奏，不参与扫键/键码映射。
 *
 *          KCT_GP 的 co 位定义（16 位控制位）：
 *            sy = GP_*_FUNC / GP_*_SYS / GP_*_SHOULDER / GP_CLS_EXPAND
 *                co = HAL_GAMEPAD_BTN_* 位掩码，按下置位、抬起清位；
 *            sy = GP_*_CROSS
 *                co = 方向位：bit0=上 bit1=下 bit2=左 bit3=右，
 *                多个方向同时按下自动合成方向帽（如 上+右 = 右上）；
 *            sy = GP_*_LS / GP_*_RS
 *                co = 轴向位：bit0=X- bit1=X+ bit2=Y- bit3=Y+，
 *                有效时输出满量程 -32767/+32767，反向同时按下回中；
 *            co = 0
 *                组级占位，不产生手柄输出。
 *
 *          sy 的数值在经典/Xbox 两组枚举里一致（LS/RS/SYS/SHOULDER/FUNC/CROSS），
 *          因此一套映射同时适用于两种 USB 模式，编码差异由 HAL 处理。
 */
#ifndef KEY_GAMEPAD_H
#define KEY_GAMEPAD_H

#include <stdint.h>

#include "rotsta.h"
#include "keycode.h"
#include "usb/gamepad/hal_gamepad.h"   /* HAL_GAMEPAD_BTN_* / HAL_GAMEPAD_HAT_* */

#ifdef __cplusplus
extern "C" {
#endif

/* 读取 g_obi.fs.gp_mode 选择手柄模式，并创建发送线程。
 * 必须在 hal_usb_init() 之前调用；运行中修改模式需要重启重新枚举。 */
rotsta_t keygamepad_init(void);

/* core 调用：KCT_GP 键按下/抬起（任务上下文）。 */
void keygamepad_press(uint8_t ki, const rotkc_t *pkc);
void keygamepad_release(uint8_t ki, const rotkc_t *pkc);

#ifdef __cplusplus
}
#endif

#endif /* KEY_GAMEPAD_H */
