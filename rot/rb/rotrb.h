/**
 * @author: rot
 * @brief:  Frame-based ring buffer. Each item is stored as [4-byte length][data].
 *          put/get/peek/drop support one producer + one consumer. cover/reset,
 *          count and tail operations require external serialization.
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

/* The frame header is always exactly four bytes and is encoded little-endian. */
typedef uint32_t rotrb_siz_t;
#define ROTRB_HDR_SIZE (4U)

/*
 * GCC/Clang atomic builtins provide acquire/release ordering for the SPSC
 * producer/consumer use case (e.g. USB callback -> worker thread).
 * Operations that can move both cursors or inspect/rewrite the queue tail
 * still require external serialization, as documented below.
 */
#if defined(__GNUC__) || defined(__clang__)
#define ROTRB_LOAD_RELAXED(ptr)       __atomic_load_n((ptr), __ATOMIC_RELAXED)
#define ROTRB_LOAD_ACQUIRE(ptr)       __atomic_load_n((ptr), __ATOMIC_ACQUIRE)
#define ROTRB_STORE_RELAXED(ptr, val) __atomic_store_n((ptr), (val), __ATOMIC_RELAXED)
#define ROTRB_STORE_RELEASE(ptr, val) __atomic_store_n((ptr), (val), __ATOMIC_RELEASE)
#else
#error "rotrb requires GCC/Clang __atomic builtins for cursor ordering"
#endif

#define ROTRB_INIT(name, buffer, size) \
    rotrb_t rotrb_##name = { .in = 0U, .out = 0U, .mask = (rotrb_siz_t)((size) - 1U), .buf = (uint8_t *)(buffer) }

typedef struct {
    rotrb_siz_t in;       /* Monotonic producer cursor. */
    rotrb_siz_t out;      /* Monotonic consumer cursor. */
    rotrb_siz_t mask;     /* Buffer size - 1; buffer size must be a power of two. */
    uint8_t *buf;
} rotrb_t;

static inline rotrb_siz_t rotrb_get_size(const rotrb_t *rb)
{
    return (rb == NULL) ? 0U : (rb->mask + 1U);
}

static inline rotrb_siz_t rotrb_get_used(const rotrb_t *rb)
{
    rotrb_siz_t in;
    rotrb_siz_t out;

    if ((rb == NULL) || (rb->buf == NULL)) {
        return 0U;
    }
    in = ROTRB_LOAD_ACQUIRE(&rb->in);
    out = ROTRB_LOAD_ACQUIRE(&rb->out);
    return in - out;
}

static inline rotrb_siz_t rotrb_get_free(const rotrb_t *rb)
{
    rotrb_siz_t capacity;
    rotrb_siz_t used;

    if ((rb == NULL) || (rb->buf == NULL)) {
        return 0U;
    }
    capacity = rb->mask + 1U;
    used = rotrb_get_used(rb);
    return (used > capacity) ? 0U : (capacity - used);
}

static inline bool rotrb_is_empty(const rotrb_t *rb)
{
    if ((rb == NULL) || (rb->buf == NULL)) {
        return true;
    }
    return ROTRB_LOAD_ACQUIRE(&rb->in) == ROTRB_LOAD_ACQUIRE(&rb->out);
}

/* True when even the smallest non-empty frame (4-byte header + 1 data byte) cannot fit. */
static inline bool rotrb_is_full(const rotrb_t *rb)
{
    return rotrb_get_free(rb) < (ROTRB_HDR_SIZE + 1U);
}

static inline bool rotrb_init(rotrb_t *rb, void *buf, rotrb_siz_t size)
{
    if ((rb == NULL) || (buf == NULL) ||
        (size < (ROTRB_HDR_SIZE + 1U)) ||
        ((size & (size - 1U)) != 0U) ||
        (size > ((UINT32_MAX / 2U) + 1U))) {
        return false;
    }

    rb->buf = (uint8_t *)buf;
    rb->mask = size - 1U;
    ROTRB_STORE_RELAXED(&rb->in, 0U);
    ROTRB_STORE_RELAXED(&rb->out, 0U);
    return true;
}

/* Reset only while the queue is quiescent or externally locked. */
static inline void rotrb_reset(rotrb_t *rb)
{
    if ((rb == NULL) || (rb->buf == NULL)) {
        return;
    }
    ROTRB_STORE_RELAXED(&rb->in, 0U);
    ROTRB_STORE_RELAXED(&rb->out, 0U);
}

static inline void rotrb_read_bytes(const rotrb_t *rb, rotrb_siz_t offset,
                                    void *buf, rotrb_siz_t size)
{
    rotrb_siz_t pos = offset & rb->mask;
    rotrb_siz_t remain = (rb->mask + 1U) - pos;

    if (size <= remain) {
        memcpy(buf, rb->buf + pos, size);
    } else {
        memcpy(buf, rb->buf + pos, remain);
        memcpy((uint8_t *)buf + remain, rb->buf, size - remain);
    }
}

static inline void rotrb_write_bytes(rotrb_t *rb, rotrb_siz_t offset,
                                     const void *buf, rotrb_siz_t size)
{
    rotrb_siz_t pos = offset & rb->mask;
    rotrb_siz_t remain = (rb->mask + 1U) - pos;

    if (size <= remain) {
        memcpy(rb->buf + pos, buf, size);
    } else {
        memcpy(rb->buf + pos, buf, remain);
        memcpy(rb->buf, (const uint8_t *)buf + remain, size - remain);
    }
}

static inline void rotrb_encode_length(uint8_t hdr[ROTRB_HDR_SIZE], rotrb_siz_t len)
{
    hdr[0] = (uint8_t)(len & 0xFFU);
    hdr[1] = (uint8_t)((len >> 8U) & 0xFFU);
    hdr[2] = (uint8_t)((len >> 16U) & 0xFFU);
    hdr[3] = (uint8_t)((len >> 24U) & 0xFFU);
}

static inline rotrb_siz_t rotrb_decode_length(const uint8_t hdr[ROTRB_HDR_SIZE])
{
    return ((rotrb_siz_t)hdr[0]) |
           ((rotrb_siz_t)hdr[1] << 8U) |
           ((rotrb_siz_t)hdr[2] << 16U) |
           ((rotrb_siz_t)hdr[3] << 24U);
}

/* Parse the oldest frame from a stable cursor snapshot. */
static inline bool rotrb_read_oldest_header(const rotrb_t *rb,
                                            rotrb_siz_t out,
                                            rotrb_siz_t in,
                                            rotrb_siz_t *len,
                                            rotrb_siz_t *need)
{
    uint8_t hdr[ROTRB_HDR_SIZE];
    rotrb_siz_t used = in - out;
    rotrb_siz_t capacity = rb->mask + 1U;
    rotrb_siz_t frame_len;
    rotrb_siz_t frame_size;

    if ((used < ROTRB_HDR_SIZE) || (used > capacity)) {
        return false;
    }
    rotrb_read_bytes(rb, out, hdr, ROTRB_HDR_SIZE);
    frame_len = rotrb_decode_length(hdr);
    if ((frame_len == 0U) || (frame_len > (capacity - ROTRB_HDR_SIZE))) {
        return false;
    }
    frame_size = ROTRB_HDR_SIZE + frame_len;
    if (frame_size > used) {
        return false;
    }

    *len = frame_len;
    *need = frame_size;
    return true;
}

/* Enqueue one complete frame. Returns false without changing the queue if it does not fit. */
static inline bool rotrb_put(rotrb_t *rb, const void *buf, rotrb_siz_t size)
{
    rotrb_siz_t in;
    rotrb_siz_t out;
    rotrb_siz_t capacity;
    rotrb_siz_t used;
    rotrb_siz_t need;
    uint8_t hdr[ROTRB_HDR_SIZE];

    if ((rb == NULL) || (rb->buf == NULL) || (buf == NULL) || (size == 0U)) {
        return false;
    }
    capacity = rb->mask + 1U;
    if ((capacity < (ROTRB_HDR_SIZE + 1U)) || (size > (capacity - ROTRB_HDR_SIZE))) {
        return false;
    }
    need = ROTRB_HDR_SIZE + size;
    in = ROTRB_LOAD_RELAXED(&rb->in);
    out = ROTRB_LOAD_ACQUIRE(&rb->out);
    used = in - out;
    if ((used > capacity) || (need > (capacity - used))) {
        return false;
    }

    rotrb_encode_length(hdr, size);
    rotrb_write_bytes(rb, in, hdr, ROTRB_HDR_SIZE);
    rotrb_write_bytes(rb, in + ROTRB_HDR_SIZE, buf, size);

    /* Publish the complete header + payload in one release operation. */
    ROTRB_STORE_RELEASE(&rb->in, in + need);
    return true;
}

/* Read and consume one complete frame; a too-small destination does not consume it. */
static inline bool rotrb_get(rotrb_t *rb, void *buf, rotrb_siz_t cap, rotrb_siz_t *size)
{
    rotrb_siz_t out;
    rotrb_siz_t in;
    rotrb_siz_t len;
    rotrb_siz_t need;

    if ((rb == NULL) || (rb->buf == NULL) || (buf == NULL) || (size == NULL)) {
        return false;
    }
    out = ROTRB_LOAD_RELAXED(&rb->out);
    in = ROTRB_LOAD_ACQUIRE(&rb->in);
    if (!rotrb_read_oldest_header(rb, out, in, &len, &need) || (len > cap)) {
        return false;
    }

    rotrb_read_bytes(rb, out + ROTRB_HDR_SIZE, buf, len);
    *size = len;
    ROTRB_STORE_RELEASE(&rb->out, out + need);
    return true;
}

/* Copy the oldest frame without consuming it. */
static inline bool rotrb_peek(rotrb_t *rb, void *buf, rotrb_siz_t cap, rotrb_siz_t *size)
{
    rotrb_siz_t out;
    rotrb_siz_t in;
    rotrb_siz_t len;
    rotrb_siz_t need;

    if ((rb == NULL) || (rb->buf == NULL) || (buf == NULL) || (size == NULL)) {
        return false;
    }
    out = ROTRB_LOAD_RELAXED(&rb->out);
    in = ROTRB_LOAD_ACQUIRE(&rb->in);
    if (!rotrb_read_oldest_header(rb, out, in, &len, &need) || (len > cap)) {
        return false;
    }

    (void)need;
    rotrb_read_bytes(rb, out + ROTRB_HDR_SIZE, buf, len);
    *size = len;
    return true;
}

/* Drop the oldest complete frame. */
static inline bool rotrb_drop(rotrb_t *rb)
{
    rotrb_siz_t out;
    rotrb_siz_t in;
    rotrb_siz_t len;
    rotrb_siz_t need;

    if ((rb == NULL) || (rb->buf == NULL)) {
        return false;
    }
    out = ROTRB_LOAD_RELAXED(&rb->out);
    in = ROTRB_LOAD_ACQUIRE(&rb->in);
    if (!rotrb_read_oldest_header(rb, out, in, &len, &need)) {
        return false;
    }
    (void)len;
    ROTRB_STORE_RELEASE(&rb->out, out + need);
    return true;
}

/*
 * Enqueue one frame, dropping oldest complete frames until enough space exists.
 * This operation changes the consumer cursor and therefore requires external
 * serialization against rotrb_get()/rotrb_drop().
 */
static inline bool rotrb_cover(rotrb_t *rb, const void *buf, rotrb_siz_t size)
{
    rotrb_siz_t capacity;
    rotrb_siz_t need;

    if ((rb == NULL) || (rb->buf == NULL) || (buf == NULL) || (size == 0U)) {
        return false;
    }
    capacity = rb->mask + 1U;
    if ((capacity < (ROTRB_HDR_SIZE + 1U)) || (size > (capacity - ROTRB_HDR_SIZE))) {
        return false;
    }
    need = ROTRB_HDR_SIZE + size;

    while (rotrb_get_free(rb) < need) {
        if (!rotrb_drop(rb)) {
            return false;
        }
    }
    return rotrb_put(rb, buf, size);
}

/* Count frames by walking their headers. Use under external serialization. */
static inline rotrb_siz_t rotrb_get_count(const rotrb_t *rb)
{
    rotrb_siz_t pos;
    rotrb_siz_t in;
    rotrb_siz_t remaining;
    rotrb_siz_t count = 0U;
    rotrb_siz_t capacity;

    if ((rb == NULL) || (rb->buf == NULL)) {
        return 0U;
    }
    pos = ROTRB_LOAD_ACQUIRE(&rb->out);
    in = ROTRB_LOAD_ACQUIRE(&rb->in);
    remaining = in - pos;
    capacity = rb->mask + 1U;
    if (remaining > capacity) {
        return 0U;
    }

    while (remaining != 0U) {
        rotrb_siz_t len;
        rotrb_siz_t need;
        if (!rotrb_read_oldest_header(rb, pos, pos + remaining, &len, &need)) {
            return 0U;
        }
        pos += need;
        remaining -= need;
        count++;
    }
    return count;
}

/* Copy the newest queued frame. Use under external serialization. */
static inline bool rotrb_peek_last(rotrb_t *rb, void *buf, rotrb_siz_t cap,
                                   rotrb_siz_t *size)
{
    rotrb_siz_t pos;
    rotrb_siz_t in;
    rotrb_siz_t remaining;
    rotrb_siz_t last_pos = 0U;
    rotrb_siz_t last_len = 0U;
    rotrb_siz_t capacity;
    bool found = false;

    if ((rb == NULL) || (rb->buf == NULL) || (buf == NULL) || (size == NULL)) {
        return false;
    }
    pos = ROTRB_LOAD_ACQUIRE(&rb->out);
    in = ROTRB_LOAD_ACQUIRE(&rb->in);
    remaining = in - pos;
    capacity = rb->mask + 1U;
    if (remaining > capacity) {
        return false;
    }

    while (remaining != 0U) {
        rotrb_siz_t len;
        rotrb_siz_t need;
        if (!rotrb_read_oldest_header(rb, pos, pos + remaining, &len, &need)) {
            return false;
        }
        last_pos = pos;
        last_len = len;
        found = true;
        pos += need;
        remaining -= need;
    }
    if (!found || (last_len > cap)) {
        return false;
    }

    rotrb_read_bytes(rb, last_pos + ROTRB_HDR_SIZE, buf, last_len);
    *size = last_len;
    return true;
}

/* Rewrite the newest frame payload in place; its length must remain unchanged. */
static inline bool rotrb_rewrite_last(rotrb_t *rb, const void *buf, rotrb_siz_t size)
{
    rotrb_siz_t pos;
    rotrb_siz_t in;
    rotrb_siz_t remaining;
    rotrb_siz_t last_pos = 0U;
    rotrb_siz_t last_len = 0U;
    rotrb_siz_t capacity;
    bool found = false;

    if ((rb == NULL) || (rb->buf == NULL) || (buf == NULL) || (size == 0U)) {
        return false;
    }
    pos = ROTRB_LOAD_ACQUIRE(&rb->out);
    in = ROTRB_LOAD_ACQUIRE(&rb->in);
    remaining = in - pos;
    capacity = rb->mask + 1U;
    if (remaining > capacity) {
        return false;
    }

    while (remaining != 0U) {
        rotrb_siz_t len;
        rotrb_siz_t need;
        if (!rotrb_read_oldest_header(rb, pos, pos + remaining, &len, &need)) {
            return false;
        }
        last_pos = pos;
        last_len = len;
        found = true;
        pos += need;
        remaining -= need;
    }
    if (!found || (last_len != size)) {
        return false;
    }

    rotrb_write_bytes(rb, last_pos + ROTRB_HDR_SIZE, buf, size);
    return true;
}

#ifdef __cplusplus
}
#endif

#endif /* ROTRB_H */
