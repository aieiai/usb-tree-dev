#ifndef KEYFN_H
#define KEYFN_H

#include <stdint.h>

#include "rotsta.h"
#include "keycode.h"

#ifdef __cplusplus
extern "C" {
#endif

rotsta_t keyfn_init(void);

/* keycore 上下文调用：按下/抬起时传入按下时映射到的 KCT_FN 键码。
 * FN_KEY 同步完成层切换；其余功能异步入队给 fn 线程执行。 */
void keyfn_on_press(uint8_t ki, const rotkc_t *pkc);
void keyfn_on_release(uint8_t ki, const rotkc_t *pkc);

#ifdef __cplusplus
}
#endif

#endif /* KEYFN_H */
