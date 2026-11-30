#ifndef ROTPKG_H
#define ROTPKG_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "rotrb.h"

/*
 * Packet queue built on rotrb. No internal synchronization is provided.
 * If callers access the queue concurrently, they must provide external
 * synchronization. The packet header is private to this in-memory queue.
 * Format: uint16_t little-endian length + payload.
 */
#define ROTPKG_HDR_SIZE  (2U)
#define ROTPKG_MAX_LEN   (UINT16_MAX)

typedef uint16_t rotpkg_len_t;

typedef struct {
    rotpkg_len_t len;
    rotrb_siz_t total;
    rotrb_siz_t start_out;
    rotrb_span_t span[2];
    bool active;
} rotpkg_lease_t;

static inline void rotpkg_encode_(uint8_t hdr[ROTPKG_HDR_SIZE], rotpkg_len_t len) {
    hdr[0] = (uint8_t)len;
    hdr[1] = (uint8_t)(len >> 8U);
}

/* Read one complete LEN + DATA record at offset. */
static inline bool rotpkg_head_(const rotrb_t *rb, rotrb_siz_t offset, rotrb_siz_t used, rotpkg_len_t *len, rotrb_siz_t *total) {
    uint8_t hdr[ROTPKG_HDR_SIZE];
    rotrb_siz_t bytes;

    if ((len == NULL) || (total == NULL) || (offset > used) || (used - offset < ROTPKG_HDR_SIZE) || (!rotrb_peek_at(rb, offset, hdr, ROTPKG_HDR_SIZE))) {
        return false;
    }

    *len = (rotpkg_len_t)((uint16_t)hdr[0] | ((uint16_t)hdr[1] << 8U));
    bytes = ROTPKG_HDR_SIZE + (rotrb_siz_t)*len;
    if (bytes > used - offset) {
        return false;
    }
    *total = bytes;
    return true;
}

/*
 * Queue one complete packet. Header and payload are copied before the ring
 * buffer cursor is advanced; insufficient space leaves the queue unchanged.
 */
static inline bool rotpkg_put(rotrb_t *rb, const void *data, rotpkg_len_t len) {
    uint8_t hdr[ROTPKG_HDR_SIZE];

    if (((data == NULL) && (len != 0U)) || (rb == NULL) || (rb->buf == NULL) || ((rotrb_siz_t)ROTPKG_HDR_SIZE + len > rotrb_get_size(rb))) {
        return false;
    }

    rotpkg_encode_(hdr, len);
    return rotrb_in_pkg(rb, hdr, ROTPKG_HDR_SIZE, data, len);
}

/*
 * Get payload spans without copying. The queued packet is not consumed until
 * rotpkg_release(). Keep one lease at a time. The caller must ensure that no
 * other consumer removes this packet and no cover/reset/poke operation changes
 * the queued bytes while the spans are being used.
 */
static inline bool rotpkg_acquire(rotrb_t *rb, rotpkg_lease_t *lease) {
    rotrb_siz_t used, total, start_out;
    rotpkg_len_t len;

    if (lease == NULL) {
        return false;
    }
    lease->active = false;
    if ((rb == NULL) || (rb->buf == NULL)) {
        return false;
    }
    start_out = rb->out;
    used = rotrb_get_used(rb);
    if (!rotpkg_head_(rb, 0U, used, &len, &total) || !rotrb_peek_spans(rb, ROTPKG_HDR_SIZE, len, lease->span) || rb->out != start_out) {
        return false;
    }

    lease->len = len;
    lease->total = total;
    lease->start_out = start_out;
    lease->active = true;
    return true;
}

static inline bool rotpkg_release(rotrb_t *rb, rotpkg_lease_t *lease) {
    if ((rb == NULL) || (lease == NULL) || (!lease->active) || (rb->out != lease->start_out)) {
        return false;
    }
    if (rotrb_drop(rb, lease->total) != lease->total) {
        return false;
    }
    lease->active = false;
    return true;
}

/* Cancel an acquire without consuming the queued packet. */
static inline void rotpkg_cancel(rotpkg_lease_t *lease) {
    if (lease != NULL) {
        lease->active = false;
    }
}

/* Copy and consume one complete packet. Insufficient capacity leaves it queued. */
static inline bool rotpkg_get(rotrb_t *rb, void *data, rotpkg_len_t cap, rotpkg_len_t *len) {
    rotpkg_lease_t lease = {0};

    if ((len == NULL) || (!rotpkg_acquire(rb, &lease)) || (lease.len > cap) || ((data == NULL) && (lease.len != 0U))) {
        if (lease.active) {
            rotpkg_cancel(&lease);
        }
        return false;
    }
    if (lease.span[0].size != 0U) {
        memcpy(data, lease.span[0].data, lease.span[0].size);
    }
    if (lease.span[1].size != 0U) {
        memcpy((uint8_t *)data + lease.span[0].size, lease.span[1].data, lease.span[1].size);
    }

    *len = lease.len;
    return rotpkg_release(rb, &lease);
}

/* Copy the oldest complete packet without consuming it. */
static inline bool rotpkg_peek(rotrb_t *rb, void *data, rotpkg_len_t cap, rotpkg_len_t *len) {
    rotpkg_lease_t lease = {0};

    if ((len == NULL) || (!rotpkg_acquire(rb, &lease)) || (lease.len > cap) || ((data == NULL) && (lease.len != 0U))) {
        if (lease.active) {
            rotpkg_cancel(&lease);
        }
        return false;
    }
    if (lease.span[0].size != 0U) {
        memcpy(data, lease.span[0].data, lease.span[0].size);
    }
    if (lease.span[1].size != 0U) {
        memcpy((uint8_t *)data + lease.span[0].size, lease.span[1].data, lease.span[1].size);
    }
    *len = lease.len;
    rotpkg_cancel(&lease);
    return true;
}

/* Discard one complete packet, never a partial header or payload. */
static inline bool rotpkg_drop(rotrb_t *rb) {
    rotpkg_lease_t lease;
    return rotpkg_acquire(rb, &lease) && rotpkg_release(rb, &lease);
}

/* Walk all complete packets. Caller must serialize this helper with queue changes. */
static inline bool rotpkg_scan_(const rotrb_t *rb, rotrb_siz_t *count, rotrb_siz_t *last_off, rotpkg_len_t *last_len) {
    rotrb_siz_t used, off = 0U, nrec = 0U;
    rotpkg_len_t len = 0U;

    if ((rb == NULL) || (rb->buf == NULL)) {
        return false;
    }
    used = rotrb_get_used(rb);
    while (off < used) {
        rotrb_siz_t total;
        if (!rotpkg_head_(rb, off, used, &len, &total)) {
            return false;
        }
        if (last_off != NULL) {
            *last_off = off;
        }
        off += total;
        ++nrec;
    }
    if (count != NULL) {
        *count = nrec;
    }
    if (last_len != NULL) {
        *last_len = len;
    }
    return true;
}

static inline rotrb_siz_t rotpkg_get_count(const rotrb_t *rb) {
    rotrb_siz_t count = 0U;
    return rotpkg_scan_(rb, &count, NULL, NULL) ? count : 0U;
}

/* Copy the newest complete packet without consuming it. */
static inline bool rotpkg_peek_last(rotrb_t *rb, void *data, rotpkg_len_t cap, rotpkg_len_t *len) {
    rotrb_siz_t count, off, used, total;
    rotpkg_len_t n;

    if ((len == NULL) || (!rotpkg_scan_(rb, &count, &off, NULL)) || (count == 0U)) {
        return false;
    }
    used = rotrb_get_used(rb);
    if ((!rotpkg_head_(rb, off, used, &n, &total)) || (n > cap) || ((data == NULL) && (n != 0U))) {
        return false;
    }
    (void)total;
    if (n != 0U && !rotrb_peek_at(rb, off + ROTPKG_HDR_SIZE, data, n)) {
        return false;
    }
    *len = n;
    return true;
}

/* Rewrite newest packet payload in place; its length cannot change. */
static inline bool rotpkg_rewrite_last(rotrb_t *rb, const void *data, rotpkg_len_t len) {
    rotrb_siz_t count, off, used, total;
    rotpkg_len_t old_len;

    if (data == NULL && len != 0U) {
        return false;
    }
    if ((!rotpkg_scan_(rb, &count, &off, NULL)) || (count == 0U)) {
        return false;
    }
    used = rotrb_get_used(rb);
    if ((!rotpkg_head_(rb, off, used, &old_len, &total)) || (old_len != len)) {
        return false;
    }
    (void)total;
    return rotrb_poke_at(rb, off + ROTPKG_HDR_SIZE, data, len);
}

/*
 * Enqueue a packet, dropping oldest complete packets until it fits.
 * Caller must serialize with all other queue operations because this moves out.
 */
static inline bool rotpkg_cover(rotrb_t *rb, const void *data, rotpkg_len_t len) {
    rotrb_siz_t need;

    if ((rb == NULL) || (rb->buf == NULL) || ((data == NULL) && (len != 0U))) {
        return false;
    }
    need = ROTPKG_HDR_SIZE + (rotrb_siz_t)len;
    if (need > rotrb_get_size(rb)) {
        return false;
    }

    while (rotrb_get_free(rb) < need) {
        if (!rotpkg_drop(rb)) {
            return false;
        }
    }
    return rotpkg_put(rb, data, len);
}

static inline void rotpkg_reset(rotrb_t *rb) {
    rotrb_reset(rb);
}

#ifdef __cplusplus
}
#endif

#endif /* ROTPKG_H */
