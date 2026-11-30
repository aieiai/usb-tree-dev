/**
 * @author: rot
 * @brief:  ring buffer. put/get/peek/drop support one producer + one consumer. cover/reset,
 *            count and tail operations require external serialization.
 * @date:   2024/06/13
 */
#ifndef ROTRB_H
#define ROTRB_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t rotrb_siz_t;

/*
 * Byte FIFO. No internal synchronization is provided. If producer and consumer
 * can run concurrently, the caller must protect accesses externally. Capacity
 * may be any value >= 2; wrap uses one conditional correction, not division or
 * modulo. cover/reset/poke_at also require external serialization.
 */
typedef struct {
    const uint8_t *data;
    rotrb_siz_t size;
} rotrb_span_t;

typedef struct __attribute__((aligned(4))) {
    rotrb_siz_t in;       /* Monotonic producer cursor. */
    rotrb_siz_t out;      /* Monotonic consumer cursor. */
    rotrb_siz_t in_pos;   /* Producer physical position. */
    rotrb_siz_t out_pos;  /* Consumer physical position. */
    rotrb_siz_t size;
    uint8_t *buf;
} rotrb_t;

#define ROTRB_INIT(name_, buffer_, size_) rotrb_t rotrb_##name_ = { \
        .in = 0U, .out = 0U, .in_pos = 0U, .out_pos = 0U, .size = (rotrb_siz_t)(size_), .buf = (uint8_t *)(buffer_) \
    }

#define ROTRB_IS_VALID(prb) (((prb) != NULL) && ((prb)->buf != NULL))

/* Advance a physical position without division or modulo. n must be <= size. */
static inline rotrb_siz_t rotrb_advance_(rotrb_siz_t pos, rotrb_siz_t n, rotrb_siz_t size) {
    rotrb_siz_t left = size - pos;
    return n >= left ? n - left : pos + n;
}

static inline void rotrb_copy_in_(rotrb_t *rb, rotrb_siz_t pos, const void *src, rotrb_siz_t len) {
    rotrb_siz_t first = rb->size - pos;

    if (first > len) first = len;
    if (first != 0U) memcpy(rb->buf + pos, src, first);
    if (len > first) memcpy(rb->buf, (const uint8_t *)src + first, len - first);
}

static inline void rotrb_copy_out_(const rotrb_t *rb, rotrb_siz_t pos, void *dst, rotrb_siz_t len) {
    rotrb_siz_t first = rb->size - pos;

    if (first > len) first = len;
    if (first != 0U) memcpy(dst, rb->buf + pos, first);
    if (len > first) memcpy((uint8_t *)dst + first, rb->buf, len - first);
}

static inline bool rotrb_init(rotrb_t *rb, void *buf, rotrb_siz_t size) {
    if ((rb == NULL) || (buf == NULL) || size < 2U || size > (UINT32_MAX / 2U)) {
        return false;
    }

    rb->in = 0U;
    rb->out = 0U;
    rb->in_pos = 0U;
    rb->out_pos = 0U;
    rb->size = size;
    rb->buf = (uint8_t *)buf;
    return true;
}

/* Reset requires external serialization against every producer/consumer. */
static inline void rotrb_reset(rotrb_t *rb) {
    if (!ROTRB_IS_VALID(rb)) {
        return;
    }

    rb->in_pos = 0U;
    rb->out_pos = 0U;
    rb->in = 0U;
    rb->out = 0U;
}

static inline rotrb_siz_t rotrb_get_size(const rotrb_t *rb) {
    return ROTRB_IS_VALID(rb) ? rb->size : 0U;
}

static inline rotrb_siz_t rotrb_get_used(const rotrb_t *rb) {
    if (!ROTRB_IS_VALID(rb)) {
        return 0U;
    }

    rotrb_siz_t in = rb->in;
    rotrb_siz_t out = rb->out;
    rotrb_siz_t used = in - out;
    return used <= rb->size ? used : 0U;
}

static inline rotrb_siz_t rotrb_get_free(const rotrb_t *rb) {
    rotrb_siz_t used;

    if (!ROTRB_IS_VALID(rb)) {
        return 0U;
    }
    used = rotrb_get_used(rb);
    return rb->size - used;
}

static inline bool rotrb_is_empty(const rotrb_t *rb) {
    if (!ROTRB_IS_VALID(rb)) {
        return true;
    }
    return rb->in == rb->out;
}

static inline bool rotrb_is_full(const rotrb_t *rb) {
    return ROTRB_IS_VALID(rb) && rotrb_get_used(rb) == rb->size;
}

/* Producer API: writes as many bytes as currently fit. */
static inline rotrb_siz_t rotrb_in(rotrb_t *rb, const void *buf, rotrb_siz_t size) {
    if (!ROTRB_IS_VALID(rb) || (buf == NULL && size != 0U) || size == 0U) {
        return 0U;
    }

    rotrb_siz_t in = rb->in;
    rotrb_siz_t out = rb->out;
    rotrb_siz_t used = in - out;
    if (used > rb->size) {
        return 0U;
    }
    
    rotrb_siz_t free = rb->size - used;
    rotrb_siz_t n = size < free ? size : free;
    if (n == 0U) {
        return 0U;
    }

    rotrb_copy_in_(rb, rb->in_pos, buf, n);
    rb->in_pos = rotrb_advance_(rb->in_pos, n, rb->size);
    rb->in = in + n;
    return n;
}

/* Two-part producer write, used to enqueue LEN + DATA with one cursor update. */
static inline bool rotrb_in_pkg(rotrb_t *rb, const void *src0, rotrb_siz_t len0, const void *src1, rotrb_siz_t len1) {
    if (!ROTRB_IS_VALID(rb) || (src0 == NULL && len0 != 0U) || (src1 == NULL && len1 != 0U) || len0 > UINT32_MAX - len1) {
        return false;
    }

    rotrb_siz_t total = len0 + len1;
    if (total == 0U || total > rb->size) {
        return false;
    }
    rotrb_siz_t in = rb->in;
    rotrb_siz_t out = rb->out;
    rotrb_siz_t used = in - out;
    if (used > rb->size || total > rb->size - used) {
        return false;
    }
    rotrb_siz_t pos = rb->in_pos;
    if (len0 != 0U) {
        rotrb_copy_in_(rb, pos, src0, len0);
        pos = rotrb_advance_(pos, len0, rb->size);
    }
    if (len1 != 0U) {
        rotrb_copy_in_(rb, pos, src1, len1);
    }
    rb->in_pos = rotrb_advance_(rb->in_pos, total, rb->size);
    rb->in = in + total;
    return true;
}

/* Consumer API: reads up to size bytes and consumes what was read. */
static inline rotrb_siz_t rotrb_out(rotrb_t *rb, void *buf, rotrb_siz_t size) {
    if (!ROTRB_IS_VALID(rb) || (buf == NULL && size != 0U) || size == 0U) {
        return 0U;
    }
    rotrb_siz_t out = rb->out;
    rotrb_siz_t in = rb->in;
    rotrb_siz_t used = in - out;
    if (used > rb->size) return 0U;
    rotrb_siz_t n = size < used ? size : used;
    if (n == 0U) return 0U;

    rotrb_copy_out_(rb, rb->out_pos, buf, n);
    rb->out_pos = rotrb_advance_(rb->out_pos, n, rb->size);
    rb->out = out + n;
    return n;
}

/* Non-consuming read at an offset from the current consumer cursor. */
static inline bool rotrb_peek_at(const rotrb_t *rb, rotrb_siz_t offset, void *buf, rotrb_siz_t size) {
    rotrb_siz_t out, in, used, pos;

    if (!ROTRB_IS_VALID(rb) || (buf == NULL && size != 0U)) {
        return false;
    }
    out = rb->out;
    in = rb->in;
    used = in - out;
    if (used > rb->size || offset > used || size > used - offset) return false;
    if (size != 0U) {
        pos = rotrb_advance_(rb->out_pos, offset, rb->size);
        rotrb_copy_out_(rb, pos, buf, size);
    }
    return true;
}

/* Return direct read-only spans. Keep the consumer cursor unchanged until done. */
static inline bool rotrb_peek_spans(const rotrb_t *rb, rotrb_siz_t offset, rotrb_siz_t size, rotrb_span_t span[2]) {
    if (!ROTRB_IS_VALID(rb) || span == NULL) {
        return false;
    }
    rotrb_siz_t out = rb->out;
    rotrb_siz_t in = rb->in;
    rotrb_siz_t used = in - out;
    if (used > rb->size || offset > used || size > used - offset) {
        return false;
    }

    rotrb_siz_t pos = rotrb_advance_(rb->out_pos, offset, rb->size);
    rotrb_siz_t first = rb->size - pos;
    if (first > size) {
        first = size;
    }
    span[0].data = rb->buf + pos;
    span[0].size = first;
    span[1].data = first < size ? rb->buf : NULL;
    span[1].size = size - first;
    return true;
}

static inline rotrb_siz_t rotrb_peek(rotrb_t *rb, void *buf, rotrb_siz_t size) {
    rotrb_siz_t used;

    if (!ROTRB_IS_VALID(rb) || (buf == NULL && size != 0U)) {
        return 0U;
    }
    used = rotrb_get_used(rb);
    if (size > used) {
        size = used;
    }
    if (size != 0U && !rotrb_peek_at(rb, 0U, buf, size)) {
        return 0U;
    }
    return size;
}

static inline rotrb_siz_t rotrb_drop(rotrb_t *rb, rotrb_siz_t size) {
    rotrb_siz_t out, in, used, n;

    if (!ROTRB_IS_VALID(rb) || size == 0U) {
        return 0U;
    }
    out = rb->out;
    in = rb->in;
    used = in - out;
    if (used > rb->size) {
        return 0U;
    }
    n = size < used ? size : used;
    if (n != 0U) {
        rb->out_pos = rotrb_advance_(rb->out_pos, n, rb->size);
        rb->out = out + n;
    }
    return n;
}

/*
 * Overwrite-oldest byte operation. This changes the consumer cursor and MUST
 * be externally serialized against all readers/writers. If input exceeds the
 * ring capacity, only its last capacity bytes are retained.
 */
/* Overwrite-oldest byte operation; external serialization is required. */
static inline rotrb_siz_t rotrb_cover(rotrb_t *rb, const void *buf, rotrb_siz_t size) {
    if (!ROTRB_IS_VALID(rb) || (buf == NULL && size != 0U) || size == 0U) {
        return 0U;
    }
    rotrb_siz_t cap = rb->size;
    rotrb_siz_t in = rb->in;
    rotrb_siz_t out = rb->out;

    if (size >= cap) {
        const uint8_t *src = (const uint8_t *)buf + (size - cap);
        rotrb_copy_in_(rb, rb->in_pos, src, cap);
        rb->out_pos = rb->in_pos;
        rb->in_pos = rotrb_advance_(rb->in_pos, cap, cap);
        rb->out = in;
        rb->in = in + cap;
        return cap;
    }

    rotrb_siz_t used = in - out;
    if (used > cap) {
        return 0U;
    }
    rotrb_siz_t free = cap - used;
    rotrb_siz_t drop = size > free ? size - free : 0U;
    if (drop != 0U) {
        rb->out_pos = rotrb_advance_(rb->out_pos, drop, cap);
        rb->out = out + drop;
    }
    return rotrb_in(rb, buf, size);
}

/* Rewrite existing bytes at an offset; caller must serialize all queue access. */
static inline bool rotrb_poke_at(rotrb_t *rb, rotrb_siz_t offset, const void *buf, rotrb_siz_t size) {
    if (!ROTRB_IS_VALID(rb) || (buf == NULL && size != 0U)) {
        return false;
    }
    rotrb_siz_t out = rb->out;
    rotrb_siz_t in = rb->in;
    rotrb_siz_t used = in - out;
    if (used > rb->size || offset > used || size > used - offset) {
        return false;
    }
    if (size != 0U) {
        rotrb_siz_t pos = rotrb_advance_(rb->out_pos, offset, rb->size);
        rotrb_copy_in_(rb, pos, buf, size);
    }
    return true;
}

#ifdef __cplusplus
}
#endif

#endif /* ROTRB_H */
