#ifndef ROTUTIL_H
#define ROTUTIL_H

#ifdef __cplusplus
extern "C" {
#endif

#define ROT_DIV_CEIL(size, align)           (((size) +  (align) - 1) /   (align))
#define ROT_DIV_ROUND_NEAREST(size, align)  (((size) +  (align) / 2) /   (align)) /* round to nearest integer */
#define ROT_ALIGN_UP(size, align)           (((size) +  (align) - 1) & ~((align) - 1))
#define ROT_ALIGN_DOWN(size, align)         ((size) & ~((align) - 1))

#define ROT_ATTR_ALIGNED(byte)              __attribute__((aligned(byte)))
#define ROT_ATTR_SECTION(sec_name)          __attribute__((section(#sec_name)))
#define ROT_ATTR_PACKED                     __attribute__((packed))```````
#define ROT_ATTR_WEAK                       __attribute__((weak))
#define ROT_ATTR_DEPRECATED(mess)           __attribute__ ((deprecated(mess)))
#define ROT_ATTR_UNUSED                     __attribute__ ((unused))
#define ROT_ATTR_USED                       __attribute__ ((used))

#define rotutil_bit_wrt(val, bit)           ((val) = (bit))
#define rotutil_bit_get(val, bit)           ((val) & (bit))
#define rotutil_bit_set(val, bit)           ((val) |= (bit)) 
#define rotutil_bit_not(val, bit)           ((val) ^= (bit))
#define rotutil_bit_clr(val, bit)           ((val) &= ~(bit))
#define rotutil_bit_mod(val, cbit, sbit)    ((val) = (((val) & (~(cbit))) | (sbit)))
#define rotutil_swap(a, b)                  ((a) ^= (b), (b) ^= (a), (a) ^= (b))

#define rotutil_get_le16(pdata)             ((uint16_t)((uint16_t)(pdata)[0] | ((uint16_t)(pdata)[1] << 8)))
#define rotutil_put_le16(pdata, val)        ((pdata)[0] = (uint8_t)(val), (pdata)[1] = (uint8_t)((val) >> 8))
#define rotutil_get_le32(pdata)             ((uint32_t)(pdata)[0] | ((uint32_t)(pdata)[1] << 8) | ((uint32_t)(pdata)[2] << 16) | ((uint32_t)(pdata)[3] << 24))
#define rotutil_put_le32(pdata, val)        ((pdata)[0] = (uint8_t)(val), (pdata)[1] = (uint8_t)((val) >> 8), (pdata)[2] = (uint8_t)((val) >> 16), (pdata)[3] = (uint8_t)((val) >> 24))



#ifdef __cplusplus
}
#endif

#endif
