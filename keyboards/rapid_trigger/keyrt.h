/**
 * @Author: wj
 * @Brief:  key rapid trigger.
 * @Date:   2024/07/02
 */
#ifndef KEY_RAPID_TRIGGER_H
#define KEY_RAPID_TRIGGER_H

#include <stdint.h>
#include <stdbool.h>


void keyrt_init(void);
void keyrt_reload(uint8_t ki);
void keyrt_reset(uint8_t ki);
void keyrt_reset_force(uint8_t ki);
void keyrt_process(uint8_t ki);


#define _keyrt_is_en(p_attr)    (p_attr->trg_ty != KTRG_TY_NOM)
#define _keyrt_is_ctn(p_attr)   (p_attr->trg_ty == KTRG_TY_RT_CTN)


#endif  /* KEY_RAPID_TRIGGER_H */
