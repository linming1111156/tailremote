#ifndef WIRE_BYTES_H
#define WIRE_BYTES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline uint16_t tr_wire_read_u16le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static inline int16_t tr_wire_read_i16le(const uint8_t *p) {
    uint16_t u = tr_wire_read_u16le(p);
    int16_t v = 0;
    memcpy(&v, &u, sizeof(v));
    return v;
}

static inline uint32_t tr_wire_read_u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t tr_wire_read_u64le(const uint8_t *p) {
    return (uint64_t)tr_wire_read_u32le(p) | ((uint64_t)tr_wire_read_u32le(p + 4) << 32);
}

static inline void tr_wire_write_u16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void tr_wire_write_i16le(uint8_t *p, int16_t v) {
    uint16_t u = 0;
    memcpy(&u, &v, sizeof(u));
    tr_wire_write_u16le(p, u);
}

static inline void tr_wire_write_u32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void tr_wire_write_u64le(uint8_t *p, uint64_t v) {
    tr_wire_write_u32le(p, (uint32_t)(v & 0xFFFFFFFFu));
    tr_wire_write_u32le(p + 4, (uint32_t)(v >> 32));
}

static inline bool tr_wire_f32_bits_finite(uint32_t bits) {
    return (bits & 0x7F800000u) != 0x7F800000u;
}

static inline bool tr_wire_f32_finite(float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    return tr_wire_f32_bits_finite(bits);
}

static inline bool tr_wire_f64_finite(double v) {
    uint64_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7FF0000000000000ULL) != 0x7FF0000000000000ULL;
}

static inline bool tr_wire_read_f32le_finite(const uint8_t *p, float *out) {
    uint32_t bits = tr_wire_read_u32le(p);
    if (!tr_wire_f32_bits_finite(bits)) return false;
    float v = 0.0f;
    memcpy(&v, &bits, sizeof(v));
    *out = v;
    return true;
}

static inline void tr_wire_write_f32le(uint8_t *p, float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    tr_wire_write_u32le(p, bits);
}

#ifdef __cplusplus
}
#endif
#endif
