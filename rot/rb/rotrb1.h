#ifndef ROTRB1_H
#define ROTRB1_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#define ROTRB1_INIT(name, buf, size)  rotrb1_t rotrb1_##name = { .in = 0U, .out = 0U, .mask = size - 1U, .buf = buf }

typedef uint32_t rotrb1_siz_t;

typedef struct {
    rotrb1_siz_t in;
    rotrb1_siz_t out;
    rotrb1_siz_t mask;
    void *buf;
} rotrb1_t;


static inline bool rotrb1_init(rotrb1_t *rb, void *buf, rotrb1_siz_t size) {
    if ((NULL == rb) || (NULL == buf)) {
        return false;
    }
    rb->in = 0U;
    rb->out = 0U;
    rb->mask = size - 1U;
    rb->buf = buf;
    return true;
}

static inline void rotrb1_reset(rotrb1_t *rb) {
    rb->in  = 0U;
    rb->out = 0U;
}

static inline uint32_t rotrb1_get_size(rotrb1_t *rb) {
    return rb->mask + 1U;
}

static inline uint32_t rotrb1_get_used(rotrb1_t *rb) {
    return rb->in - rb->out; // (rb->in - rb->out + rb->mask + 1U) & rb->mask;
}

static inline uint32_t rotrb1_get_free(rotrb1_t *rb) {
    return (rb->mask + 1U) - (rb->in - rb->out);
}

static inline bool rotrb1_is_empty(rotrb1_t *rb) {
    return (rb->in == rb->out);
}

static inline bool rotrb1_is_full(rotrb1_t *rb) {
    return (rb->in - rb->out) > rb->mask; // (rb->in == (rb->out + 1U) & rb->mask);
}

static inline uint32_t rotrb1_in(rotrb1_t *rb, void *buf, rotrb1_siz_t size) {
    uint32_t offset = rb->in & rb->mask;
    uint32_t free   = (rb->mask + 1U) - (rb->in - rb->out);
    uint32_t remain = rb->mask + 1U - offset;

    size   = (size > free) ? free : size;
    remain = remain > size ? size : remain;

    memcpy(((uint8_t *)(rb->buf)) + offset, buf, remain);
    memcpy(rb->buf, (uint8_t *)buf + remain, size - remain);

    rb->in += size;
    return size;
}

static inline uint32_t rotrb1_cover(rotrb1_t *rb, void *buf, rotrb1_siz_t size) {
    uint32_t offset = rb->in & rb->mask;
    uint32_t free   = (rb->mask + 1U) - (rb->in - rb->out);
    uint32_t remain = rb->mask + 1U - offset;

    rb->out += (size > free) ? (size - free) : 0U;
    size     = (size > free) ? (size > (rb->mask + 1)) ? (rb->mask + 1) : size : size;
    remain   = remain > size ? size : remain;

    memcpy(((uint8_t *)(rb->buf)) + offset, buf, remain);
    memcpy(rb->buf, (uint8_t *)buf + remain, size - remain);

    rb->in += size;
    return size;
}

static inline uint32_t rotrb1_out(rotrb1_t *rb, void *buf, rotrb1_siz_t size) {
    uint32_t offset = rb->out & rb->mask;
    uint32_t used   = rb->in - rb->out;
    uint32_t remain = rb->mask + 1U - offset;

    size   = (size > used) ? used : size;
    remain = remain > size ? size : remain;

    memcpy(buf, ((uint8_t *)(rb->buf)) + offset, remain);
    memcpy((uint8_t *)buf + remain, rb->buf, size - remain);

    rb->out += size;
    return size;
}

static inline uint32_t rotrb1_peek(rotrb1_t *rb, void *buf, rotrb1_siz_t size) {
    size = rotrb1_out(rb, buf, size);
    rb->out -= size;
    return size;
}

static inline uint32_t rotrb1_drop(rotrb1_t *rb, rotrb1_siz_t size) {
    uint32_t used = rb->in - rb->out;
    size = (size > used) ? used : size;
    rb->out += size;
    return size;
}



#ifdef __cplusplus
}
#endif

#endif

