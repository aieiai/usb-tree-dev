#include "lpf.h"
#include "kbd_config.h"
#include "keymagnet.h"

#if defined(__GNUC__) && !defined(__OPTIMIZE__)
#pragma GCC optimize("O2")
#endif

#define LPF_TH  35
#define LPF_DFT  0.15f
#define LPF_STEP 0.30f
#define LPF_FOLLOW_TH 0.7f

typedef struct 
{
    bool dirPre;
    uint16_t count;
} lpf_t;


static lpf_t lpf[KBD_KEY_MAX] = {0};

float lpf_dynamic_update(uint8_t ki, float val, float val_pre)
{
    float kp      = LPF_DFT;
    int16_t dif   = val - val_pre;
    float udif    = (val > val_pre) ? val - val_pre : val_pre - val;
    uint8_t dir   = (dif > 0);
    lpf_t * plpf  = &lpf[ki];
    
    float stepFollow = (udif) / ((g_obmag.cal.lmt[ki].max - g_obmag.cal.lmt[ki].min) >> 1);

    if (dir == plpf->dirPre) {
        // x cycles
        if (udif > LPF_TH) {
            plpf->count++;
        }
        if (stepFollow > LPF_FOLLOW_TH) {
            kp += stepFollow;
        }
        else if (plpf->count >= 2) {
            kp += LPF_STEP;
        }
    }
    else { //update dir
        kp += (stepFollow > LPF_FOLLOW_TH) ? stepFollow : 0.05f;
        plpf->count  = 0;
        plpf->dirPre = dir;
    }
    kp = (kp > 1.0f) ? 1.0f : kp;
    return (val * kp) + (val_pre * (1.0f - kp));
}
