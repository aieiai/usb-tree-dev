#ifndef KBD_CONFIG_H
#define KBD_CONFIG_H

#include <stdint.h>
#include "_config.h"

// The number of operating systems supported by the keyboard.
#ifndef KBD_SYS_MAX
#define KBD_SYS_MAX (4)
#endif

// The number of keyboard layers.
#ifndef KBD_MAP_MAX
#define KBD_MAP_MAX (4)
#endif

// The number of keys.
#ifndef KBD_KEY_MAX
#define KBD_KEY_MAX (42)
#endif

// The maximum number of rgb lights
#ifndef KBD_RGB_MAX
#define KBD_RGB_MAX (42)
#endif

// Macros to check if a system index is valid.
#define KBD_CK_KS(ks) ((ks) < KBD_SYS_MAX)
// Macros to check if a key index is valid.
#define KBD_CK_KI(ki) ((ki) < KBD_KEY_MAX)
// Macros to check if a map index is valid.
#define KBD_CK_KM(km) ((km) < KBD_MAP_MAX)



// Δ: delta time, microseconds (us)
#ifndef KBD_DT
#define KBD_DT (125)
#endif

// The shift value for converting milliseconds to ticks based on the defined KBD_DT.
#ifndef KBD_DT_MSHIFT
#define KBD_DT_MSHIFT (3)
#endif

// Macros to convert between microseconds and ticks.
#define KBD_US2TICK(us) (((uint32_t)(us)) / (KBD_DT))
#define KBD_TICK2US(tick) (((uint32_t)(tick)) * (KBD_DT))

// Macros to convert between milliseconds and ticks, using either a shift or division based on KBD_DT_MSHIFT.
#ifndef KBD_DT_MSHIFT
#   define KBD_MS2TICK(ms) ((((uint32_t)(ms)) * 1000u) / (KBD_DT))
#   define KBD_TICK2MS(tick) ((((uint32_t)(tick)) * (KBD_DT)) / 1000u)
#else
#   define KBD_MS2TICK(ms) (((uint32_t)(ms)) << (KBD_DT_MSHIFT))
#   define KBD_TICK2MS(tick) (((uint32_t)(tick)) >> (KBD_DT_MSHIFT))
#endif



// Δ: delta distance, microseconds (us)
#ifndef KBD_DD
#define KBD_DD (1)
#endif

// The precision of step size in micrometers for the keyboard.
#ifndef KBD_STEP_PREC
#define KBD_STEP_PREC (1)
#endif

// Macros to convert between micrometers and millimeters.
#define KBD_UM2MM(um) ((float)(um) / 1000.0f)
#define KBD_MM2UM(mm) ((float)(mm) * 1000.0f)

// Macros to convert between micrometers and step size.
#define KBD_UM2STEP(um) ((uint16_t)((float)(um) / (float)(KBD_STEP_PREC)))
#define KBD_STEP2UM(step) ((uint16_t)((float)(step) * (float)(KBD_STEP_PREC)))

// The thickness of the PCB in micrometers.
#ifndef KBD_PCB_THICKNESS
#define KBD_PCB_THICKNESS (KBD_MM2UM(1.6f))
#endif

// The distance from the PCB to the Hall sensor.
#ifndef KBD_PCB2HALL_DIST
#define KBD_PCB2HALL_DIST (KBD_MM2UM(0.51f))
#endif



// ADC configuration for the keyboard.
#ifndef KBD_ADC_BIT
#define KBD_ADC_BIT (16)
#endif

// The polarity of the axis for the keyboard.
// 0: positive(South Pole, ADC value increases)
// 1: negative(North Pole, ADC value decreases)
#define SOUTHPOLE (0)
#define NORTHPOLE (1)

#ifndef KBD_POLAR
#define KBD_POLAR (NORTHPOLE)
#endif

// The effective voltage range of the ADC in millivolts.
#ifndef KBD_ADC_MVEF
#define KBD_ADC_MVEF (2500)
#endif

// Macros to convert between ADC values and millivolts.
#define KBD_ADC2MVOL(lsb) ((KBD_ADC_MVEF / (float)(0x01 << KBD_ADC_BIT)) * (lsb))
#define KBD_MVOL2ADC(mvol) (((float)(0x01 << KBD_ADC_BIT)) / KBD_ADC_MVEF * (mvol))


#endif  /* KBD_CONFIG_H */
