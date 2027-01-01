/*
 * dracua Linux window capture backend & pure-C11 baseline sRGB JPEG encoder.
 *
 * - X11 / Xvfb: XComposite + XShm offscreen pixmap capture, with clean fallback to XGetImage
 *   on bare Xvfb (verified live on Xvfb: with Composite enabled a covered window captures its own
 *   offscreen backing pixmap, while without Composite an occluded window's XGetImage fallback
 *   cannot isolate covered pixels). Always destroys XImage via img->f.destroy_image(img).
 * - Wayland: live PipeWire MemFd capture is Not implemented in production (only portal grant
 *   enforcement, DMA-BUF-only refusal without GBM/EGL, and mock MemFd decoder/encoder tests
 *   exist today; production Wayland capture fails closed with
 *   DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE (-8)).
 * - Pure-C11 baseline JPEG encoder avoids libjpeg struct-ABI mismatches and keeps zero extra links.
 * - Reports meta->pixel_to_logical_x/y as logical_size / out_size (points per pixel, matching macOS).
 */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "dracua_linux_runtime.h"

#if defined(__linux__) || defined(DRACUA_LINUX_TEST_POSIX_MOCK) || defined(DRACUA_LINUX_TEST_JPEG)

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__) || defined(DRACUA_LINUX_TEST_POSIX_MOCK)
#include <fcntl.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ---------------------------------------------------------------- pure-C11 baseline JPEG */

typedef struct dracua_jbuf {
    uint8_t *data;
    size_t len;
    size_t cap;
    int oom;
    uint32_t bit_buf;
    int bit_count;
} dracua_jbuf_t;

static void dracua_jb_put_byte(dracua_jbuf_t *jb, uint8_t b) {
    if (jb->oom) {
        return;
    }
    if (jb->len == jb->cap) {
        size_t next = (jb->cap == 0u) ? 4096u : jb->cap * 2u;
        uint8_t *grown = (uint8_t *)realloc(jb->data, next);
        if (grown == NULL) {
            jb->oom = 1;
            return;
        }
        jb->data = grown;
        jb->cap = next;
    }
    jb->data[jb->len++] = b;
}

static void dracua_jb_put_be16(dracua_jbuf_t *jb, uint16_t v) {
    dracua_jb_put_byte(jb, (uint8_t)((v >> 8) & 0xFFu));
    dracua_jb_put_byte(jb, (uint8_t)(v & 0xFFu));
}

static void dracua_jb_put_bits(dracua_jbuf_t *jb, uint32_t bits, int nbits) {
    jb->bit_buf = (jb->bit_buf << nbits) | (bits & ((1u << nbits) - 1u));
    jb->bit_count += nbits;
    while (jb->bit_count >= 8) {
        jb->bit_count -= 8;
        uint8_t out = (uint8_t)((jb->bit_buf >> jb->bit_count) & 0xFFu);
        dracua_jb_put_byte(jb, out);
        if (out == 0xFFu) {
            dracua_jb_put_byte(jb, 0x00u);
        }
    }
}

static void dracua_jb_flush_bits(dracua_jbuf_t *jb) {
    if (jb->bit_count > 0) {
        int pad = 8 - jb->bit_count;
        uint32_t mask = (1u << pad) - 1u;
        dracua_jb_put_bits(jb, mask, pad);
    }
}

static const uint8_t DRACUA_ZIGZAG[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

static const uint8_t DRACUA_STD_LUM_QT[64] = {
    16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
    14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
    18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99
};

static const uint8_t DRACUA_STD_CHR_QT[64] = {
    17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99
};

/* Standard Annex K Huffman tables. */
static const uint8_t DRACUA_DC_LUM_BITS[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t DRACUA_DC_LUM_VALS[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t DRACUA_DC_CHR_BITS[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
static const uint8_t DRACUA_DC_CHR_VALS[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};

static const uint8_t DRACUA_AC_LUM_BITS[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125};
static const uint8_t DRACUA_AC_LUM_VALS[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
    0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0,
    0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
    0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
    0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5,
    0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2,
    0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
    0xF9, 0xFA
};

static const uint8_t DRACUA_AC_CHR_BITS[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 119};
static const uint8_t DRACUA_AC_CHR_VALS[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
    0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0,
    0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26,
    0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
    0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5,
    0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3,
    0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA,
    0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
    0xF9, 0xFA
};

typedef struct dracua_huff_lut {
    uint16_t code[256];
    uint8_t size[256];
} dracua_huff_lut_t;

static void dracua_build_huff_lut(const uint8_t bits[16], const uint8_t *vals,
                                  dracua_huff_lut_t *lut) {
    memset(lut, 0, sizeof(*lut));
    uint16_t code = 0u;
    size_t k = 0u;
    for (int len = 1; len <= 16; len++) {
        for (int i = 0; i < (int)bits[len - 1]; i++) {
            uint8_t sym = vals[k++];
            lut->code[sym] = code;
            lut->size[sym] = (uint8_t)len;
            code++;
        }
        code = (uint16_t)(code << 1);
    }
}

static void dracua_write_dht(dracua_jbuf_t *jb, uint8_t tc_th, const uint8_t bits[16],
                             const uint8_t *vals, size_t nvals) {
    dracua_jb_put_be16(jb, 0xFFC4u);
    dracua_jb_put_be16(jb, (uint16_t)(2u + 1u + 16u + nvals));
    dracua_jb_put_byte(jb, tc_th);
    for (int i = 0; i < 16; i++) {
        dracua_jb_put_byte(jb, bits[i]);
    }
    for (size_t i = 0u; i < nvals; i++) {
        dracua_jb_put_byte(jb, vals[i]);
    }
}

static int dracua_jpeg_mag_bits(int v, uint32_t *out_bits) {
    if (v == 0) {
        *out_bits = 0u;
        return 0;
    }
    int mag = (v < 0) ? -v : v;
    int nb = 0;
    while (mag > 0) {
        nb++;
        mag >>= 1;
    }
    *out_bits = (v < 0) ? (uint32_t)(v + (1 << nb) - 1) : (uint32_t)v;
    return nb;
}

static const float DRACUA_DCT_COS[8][8] = {
    {1.000000000f, 1.000000000f, 1.000000000f, 1.000000000f, 1.000000000f, 1.000000000f, 1.000000000f, 1.000000000f},
    {0.980785280f, 0.831469612f, 0.555570233f, 0.195090322f, -0.195090322f, -0.555570233f, -0.831469612f, -0.980785280f},
    {0.923879533f, 0.382683432f, -0.382683432f, -0.923879533f, -0.923879533f, -0.382683432f, 0.382683432f, 0.923879533f},
    {0.831469612f, -0.195090322f, -0.980785280f, -0.555570233f, 0.555570233f, 0.980785280f, 0.195090322f, -0.831469612f},
    {0.707106781f, -0.707106781f, -0.707106781f, 0.707106781f, 0.707106781f, -0.707106781f, -0.707106781f, 0.707106781f},
    {0.555570233f, -0.980785280f, 0.195090322f, 0.831469612f, -0.831469612f, -0.195090322f, 0.980785280f, -0.555570233f},
    {0.382683432f, -0.923879533f, 0.923879533f, -0.382683432f, -0.382683432f, 0.923879533f, -0.923879533f, 0.382683432f},
    {0.195090322f, -0.555570233f, 0.831469612f, -0.980785280f, 0.980785280f, -0.831469612f, 0.555570233f, -0.195090322f},
};

static int dracua_round_int(float v) {
    return (v >= 0.0f) ? (int)(v + 0.5f) : (int)(v - 0.5f);
}

static void dracua_encode_block(dracua_jbuf_t *jb, const float in[64], const uint8_t qt[64],
                                const dracua_huff_lut_t *dc_lut, const dracua_huff_lut_t *ac_lut,
                                int *prev_dc) {
    float tmp[64];
    for (int y = 0; y < 8; y++) {
        for (int u = 0; u < 8; u++) {
            float sum = 0.0f;
            for (int x = 0; x < 8; x++) {
                sum += in[y * 8 + x] * DRACUA_DCT_COS[u][x];
            }
            float cu = (u == 0) ? 0.7071067811865475f : 1.0f;
            tmp[y * 8 + u] = 0.5f * cu * sum;
        }
    }
    int qcoef[64];
    for (int u = 0; u < 8; u++) {
        for (int v = 0; v < 8; v++) {
            float sum = 0.0f;
            for (int y = 0; y < 8; y++) {
                sum += tmp[y * 8 + u] * DRACUA_DCT_COS[v][y];
            }
            float cv = (v == 0) ? 0.7071067811865475f : 1.0f;
            float dct = 0.5f * cv * sum;
            qcoef[v * 8 + u] = dracua_round_int(dct / (float)qt[v * 8 + u]);
        }
    }

    int zz[64];
    for (int i = 0; i < 64; i++) {
        zz[i] = qcoef[DRACUA_ZIGZAG[i]];
    }

    int diff = zz[0] - *prev_dc;
    *prev_dc = zz[0];
    uint32_t bits = 0u;
    int cat = dracua_jpeg_mag_bits(diff, &bits);
    dracua_jb_put_bits(jb, dc_lut->code[cat], dc_lut->size[cat]);
    if (cat > 0) {
        dracua_jb_put_bits(jb, bits, cat);
    }

    int zero_run = 0;
    for (int i = 1; i < 64; i++) {
        if (zz[i] == 0) {
            zero_run++;
            continue;
        }
        while (zero_run >= 16) {
            dracua_jb_put_bits(jb, ac_lut->code[0xF0], ac_lut->size[0xF0]);
            zero_run -= 16;
        }
        cat = dracua_jpeg_mag_bits(zz[i], &bits);
        uint8_t sym = (uint8_t)((zero_run << 4) | cat);
        dracua_jb_put_bits(jb, ac_lut->code[sym], ac_lut->size[sym]);
        dracua_jb_put_bits(jb, bits, cat);
        zero_run = 0;
    }
    if (zero_run > 0) {
        dracua_jb_put_bits(jb, ac_lut->code[0x00], ac_lut->size[0x00]);
    }
}

static void dracua_scale_qt(uint8_t out[64], const uint8_t base[64], uint32_t quality) {
    int q = (quality == 0u) ? 80 : (int)quality;
    if (q < 1) {
        q = 1;
    }
    if (q > 100) {
        q = 100;
    }
    int scale = (q < 50) ? (5000 / q) : (200 - q * 2);
    for (int i = 0; i < 64; i++) {
        int val = ((int)base[i] * scale + 50) / 100;
        if (val < 1) {
            val = 1;
        }
        if (val > 255) {
            val = 255;
        }
        out[i] = (uint8_t)val;
    }
}

/* Downscales RGB24 buffer using box/bilinear sampling when max_edge > 0 and image exceeds it. */
static int32_t dracua_downscale_rgb24(const uint8_t *src, uint32_t src_w, uint32_t src_h,
                                      uint32_t max_edge, uint8_t **out_rgb, uint32_t *out_w,
                                      uint32_t *out_h) {
    if (src == NULL || src_w == 0u || src_h == 0u || src_w > 65535u || src_h > 65535u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    uint32_t dw = src_w;
    uint32_t dh = src_h;
    if (max_edge > 0u && (src_w > max_edge || src_h > max_edge)) {
        if (src_w >= src_h) {
            dw = max_edge;
            dh = (uint32_t)(((uint64_t)src_h * max_edge + (src_w / 2u)) / src_w);
        } else {
            dh = max_edge;
            dw = (uint32_t)(((uint64_t)src_w * max_edge + (src_h / 2u)) / src_h);
        }
        if (dw == 0u) {
            dw = 1u;
        }
        if (dh == 0u) {
            dh = 1u;
        }
    }
    if (dw > 65535u || dh > 65535u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    size_t nbytes = (size_t)dw * (size_t)dh * 3u;
    uint8_t *dst = (uint8_t *)malloc(nbytes);
    if (dst == NULL) {
        return DRACUA_LINUX_ERR_INTERNAL;
    }
    if (dw == src_w && dh == src_h) {
        memcpy(dst, src, nbytes);
    } else {
        for (uint32_t y = 0u; y < dh; y++) {
            float sy = ((float)y + 0.5f) * (float)src_h / (float)dh - 0.5f;
            if (sy < 0.0f) {
                sy = 0.0f;
            }
            uint32_t y0 = (uint32_t)sy;
            uint32_t y1 = (y0 + 1u < src_h) ? (y0 + 1u) : (src_h - 1u);
            float fy = sy - (float)y0;
            for (uint32_t x = 0u; x < dw; x++) {
                float sx = ((float)x + 0.5f) * (float)src_w / (float)dw - 0.5f;
                if (sx < 0.0f) {
                    sx = 0.0f;
                }
                uint32_t x0 = (uint32_t)sx;
                uint32_t x1 = (x0 + 1u < src_w) ? (x0 + 1u) : (src_w - 1u);
                float fx = sx - (float)x0;
                const uint8_t *p00 = src + ((size_t)y0 * src_w + x0) * 3u;
                const uint8_t *p10 = src + ((size_t)y0 * src_w + x1) * 3u;
                const uint8_t *p01 = src + ((size_t)y1 * src_w + x0) * 3u;
                const uint8_t *p11 = src + ((size_t)y1 * src_w + x1) * 3u;
                uint8_t *dp = dst + ((size_t)y * dw + x) * 3u;
                for (int c = 0; c < 3; c++) {
                    float top = (float)p00[c] * (1.0f - fx) + (float)p10[c] * fx;
                    float bot = (float)p01[c] * (1.0f - fx) + (float)p11[c] * fx;
                    float val = top * (1.0f - fy) + bot * fy;
                    if (val < 0.0f) {
                        val = 0.0f;
                    }
                    if (val > 255.0f) {
                        val = 255.0f;
                    }
                    dp[c] = (uint8_t)(val + 0.5f);
                }
            }
        }
    }
    *out_rgb = dst;
    *out_w = dw;
    *out_h = dh;
    return DRACUA_LINUX_OK;
}

DRACUA_LINUX_RUNTIME_INTERNAL int32_t dracua_jpeg_encode_rgb24(const uint8_t *rgb, uint32_t width,
                                                               uint32_t height, uint32_t quality,
                                                               uint8_t **out_jpeg,
                                                               size_t *out_len) {
    if (rgb == NULL || width == 0u || height == 0u || width > 65535u || height > 65535u ||
        out_jpeg == NULL || out_len == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    *out_jpeg = NULL;
    *out_len = 0u;

    uint8_t lum_qt[64];
    uint8_t chr_qt[64];
    dracua_scale_qt(lum_qt, DRACUA_STD_LUM_QT, quality);
    dracua_scale_qt(chr_qt, DRACUA_STD_CHR_QT, quality);

    dracua_huff_lut_t dc_lum, dc_chr, ac_lum, ac_chr;
    dracua_build_huff_lut(DRACUA_DC_LUM_BITS, DRACUA_DC_LUM_VALS, &dc_lum);
    dracua_build_huff_lut(DRACUA_DC_CHR_BITS, DRACUA_DC_CHR_VALS, &dc_chr);
    dracua_build_huff_lut(DRACUA_AC_LUM_BITS, DRACUA_AC_LUM_VALS, &ac_lum);
    dracua_build_huff_lut(DRACUA_AC_CHR_BITS, DRACUA_AC_CHR_VALS, &ac_chr);

    dracua_jbuf_t jb;
    memset(&jb, 0, sizeof(jb));

    /* SOI + APP0 (JFIF 1.01) */
    dracua_jb_put_be16(&jb, 0xFFD8u);
    dracua_jb_put_be16(&jb, 0xFFE0u);
    dracua_jb_put_be16(&jb, 16u);
    dracua_jb_put_byte(&jb, 'J');
    dracua_jb_put_byte(&jb, 'F');
    dracua_jb_put_byte(&jb, 'I');
    dracua_jb_put_byte(&jb, 'F');
    dracua_jb_put_byte(&jb, 0u);
    dracua_jb_put_be16(&jb, 0x0101u);
    dracua_jb_put_byte(&jb, 0u);
    dracua_jb_put_be16(&jb, 1u);
    dracua_jb_put_be16(&jb, 1u);
    dracua_jb_put_byte(&jb, 0u);
    dracua_jb_put_byte(&jb, 0u);

    /* DQT (luminance id=0, chrominance id=1) */
    dracua_jb_put_be16(&jb, 0xFFDBu);
    dracua_jb_put_be16(&jb, 67u);
    dracua_jb_put_byte(&jb, 0u);
    for (int i = 0; i < 64; i++) {
        dracua_jb_put_byte(&jb, lum_qt[DRACUA_ZIGZAG[i]]);
    }
    dracua_jb_put_be16(&jb, 0xFFDBu);
    dracua_jb_put_be16(&jb, 67u);
    dracua_jb_put_byte(&jb, 1u);
    for (int i = 0; i < 64; i++) {
        dracua_jb_put_byte(&jb, chr_qt[DRACUA_ZIGZAG[i]]);
    }

    /* SOF0 (baseline DCT, 8-bit, 3 components, 4:4:4) */
    dracua_jb_put_be16(&jb, 0xFFC0u);
    dracua_jb_put_be16(&jb, 17u);
    dracua_jb_put_byte(&jb, 8u);
    dracua_jb_put_be16(&jb, (uint16_t)height);
    dracua_jb_put_be16(&jb, (uint16_t)width);
    dracua_jb_put_byte(&jb, 3u);
    dracua_jb_put_byte(&jb, 1u);
    dracua_jb_put_byte(&jb, 0x11u);
    dracua_jb_put_byte(&jb, 0u);
    dracua_jb_put_byte(&jb, 2u);
    dracua_jb_put_byte(&jb, 0x11u);
    dracua_jb_put_byte(&jb, 1u);
    dracua_jb_put_byte(&jb, 3u);
    dracua_jb_put_byte(&jb, 0x11u);
    dracua_jb_put_byte(&jb, 1u);

    /* DHT */
    dracua_write_dht(&jb, 0x00u, DRACUA_DC_LUM_BITS, DRACUA_DC_LUM_VALS, sizeof(DRACUA_DC_LUM_VALS));
    dracua_write_dht(&jb, 0x10u, DRACUA_AC_LUM_BITS, DRACUA_AC_LUM_VALS, sizeof(DRACUA_AC_LUM_VALS));
    dracua_write_dht(&jb, 0x01u, DRACUA_DC_CHR_BITS, DRACUA_DC_CHR_VALS, sizeof(DRACUA_DC_CHR_VALS));
    dracua_write_dht(&jb, 0x11u, DRACUA_AC_CHR_BITS, DRACUA_AC_CHR_VALS, sizeof(DRACUA_AC_CHR_VALS));

    /* SOS */
    dracua_jb_put_be16(&jb, 0xFFDAu);
    dracua_jb_put_be16(&jb, 12u);
    dracua_jb_put_byte(&jb, 3u);
    dracua_jb_put_byte(&jb, 1u);
    dracua_jb_put_byte(&jb, 0x00u);
    dracua_jb_put_byte(&jb, 2u);
    dracua_jb_put_byte(&jb, 0x11u);
    dracua_jb_put_byte(&jb, 3u);
    dracua_jb_put_byte(&jb, 0x11u);
    dracua_jb_put_byte(&jb, 0u);
    dracua_jb_put_byte(&jb, 63u);
    dracua_jb_put_byte(&jb, 0u);

    int prev_y = 0, prev_cb = 0, prev_cr = 0;
    float yb[64], cbb[64], crb[64];
    for (uint32_t by = 0u; by < height && !jb.oom; by += 8u) {
        for (uint32_t bx = 0u; bx < width && !jb.oom; bx += 8u) {
            for (int y = 0; y < 8; y++) {
                uint32_t py = (by + (uint32_t)y < height) ? (by + (uint32_t)y) : (height - 1u);
                for (int x = 0; x < 8; x++) {
                    uint32_t px = (bx + (uint32_t)x < width) ? (bx + (uint32_t)x) : (width - 1u);
                    const uint8_t *p = rgb + ((size_t)py * width + px) * 3u;
                    float r = (float)p[0];
                    float g = (float)p[1];
                    float b = (float)p[2];
                    yb[y * 8 + x] = 0.299f * r + 0.587f * g + 0.114f * b - 128.0f;
                    cbb[y * 8 + x] = -0.168736f * r - 0.331264f * g + 0.5f * b;
                    crb[y * 8 + x] = 0.5f * r - 0.418688f * g - 0.081312f * b;
                }
            }
            dracua_encode_block(&jb, yb, lum_qt, &dc_lum, &ac_lum, &prev_y);
            dracua_encode_block(&jb, cbb, chr_qt, &dc_chr, &ac_chr, &prev_cb);
            dracua_encode_block(&jb, crb, chr_qt, &dc_chr, &ac_chr, &prev_cr);
        }
    }
    dracua_jb_flush_bits(&jb);
    dracua_jb_put_be16(&jb, 0xFFD9u); /* EOI */

    if (jb.oom) {
        free(jb.data);
        return DRACUA_LINUX_ERR_INTERNAL;
    }
    *out_jpeg = jb.data;
    *out_len = jb.len;
    return DRACUA_LINUX_OK;
}

#if (defined(__linux__) || defined(DRACUA_LINUX_TEST_POSIX_MOCK)) && !defined(DRACUA_LINUX_TEST_JPEG)

/* ---------------------------------------------------------------- pixel format conversion */

static uint8_t dracua_extract_channel(unsigned long pixel, unsigned long mask) {
    if (mask == 0ul) {
        return 0u;
    }
    unsigned long shift = 0ul;
    unsigned long m = mask;
    while ((m & 1ul) == 0ul && shift < 32ul) {
        m >>= 1;
        shift++;
    }
    unsigned long val = (pixel & mask) >> shift;
    if (m == 0xFFul) {
        return (uint8_t)val;
    }
    return (m > 0ul) ? (uint8_t)((val * 255ul) / m) : 0u;
}

static uint8_t *dracua_ximage_to_rgb24(X11Image *img) {
    if (img == NULL || img->data == NULL || img->width <= 0 || img->height <= 0) {
        return NULL;
    }
    size_t w = (size_t)img->width;
    size_t h = (size_t)img->height;
    uint8_t *rgb = (uint8_t *)malloc(w * h * 3u);
    if (rgb == NULL) {
        return NULL;
    }
    unsigned long rmask = img->red_mask ? img->red_mask : 0x00FF0000ul;
    unsigned long gmask = img->green_mask ? img->green_mask : 0x0000FF00ul;
    unsigned long bmask = img->blue_mask ? img->blue_mask : 0x000000FFul;
    int bpp = img->bits_per_pixel;
    for (int y = 0; y < img->height; y++) {
        const uint8_t *row = (const uint8_t *)img->data + (size_t)y * (size_t)img->bytes_per_line;
        uint8_t *out = rgb + (size_t)y * w * 3u;
        for (int x = 0; x < img->width; x++) {
            unsigned long px = 0ul;
            if (bpp == 32) {
                const uint32_t *p32 = (const uint32_t *)(row + (size_t)x * 4u);
                px = (unsigned long)(*p32);
            } else if (bpp == 24) {
                const uint8_t *p24 = row + (size_t)x * 3u;
                px = (unsigned long)p24[0] | ((unsigned long)p24[1] << 8) |
                     ((unsigned long)p24[2] << 16);
            } else if (img->f.get_pixel != NULL) {
                px = img->f.get_pixel(img, x, y);
            }
            out[x * 3 + 0] = dracua_extract_channel(px, rmask);
            out[x * 3 + 1] = dracua_extract_channel(px, gmask);
            out[x * 3 + 2] = dracua_extract_channel(px, bmask);
        }
    }
    return rgb;
}

static uint8_t *dracua_pw_frame_to_rgb24(const dracua_pw_frame_info_t *f, const uint8_t *mapped) {
    if (f == NULL || mapped == NULL || f->width == 0u || f->height == 0u ||
        f->width > 65535u || f->height > 65535u) {
        return NULL;
    }
    size_t min_stride = (size_t)f->width * 4u;
    if (f->stride < min_stride) {
        return NULL;
    }
    if ((size_t)f->offset > f->map_size ||
        (size_t)f->stride > (f->map_size - (size_t)f->offset) / (size_t)f->height) {
        return NULL;
    }
    uint8_t *rgb = (uint8_t *)malloc((size_t)f->width * (size_t)f->height * 3u);
    if (rgb == NULL) {
        return NULL;
    }
    int is_bgr = (f->pixel_fmt == DRACUA_PW_FMT_BGRX || f->pixel_fmt == DRACUA_PW_FMT_BGRA);
    for (uint32_t y = 0u; y < f->height; y++) {
        const uint8_t *row = mapped + f->offset + (size_t)y * f->stride;
        uint8_t *dst = rgb + (size_t)y * f->width * 3u;
        for (uint32_t x = 0u; x < f->width; x++) {
            const uint8_t *px = row + (size_t)x * 4u;
            if (is_bgr) {
                dst[x * 3u + 0u] = px[2];
                dst[x * 3u + 1u] = px[1];
                dst[x * 3u + 2u] = px[0];
            } else {
                dst[x * 3u + 0u] = px[0];
                dst[x * 3u + 1u] = px[1];
                dst[x * 3u + 2u] = px[2];
            }
        }
    }
    return rgb;
}

static int32_t dracua_encode_and_copy_capture(const uint8_t *src_rgb, uint32_t src_w, uint32_t src_h,
                                              uint32_t logical_w, uint32_t logical_h,
                                              uint32_t max_edge, uint32_t quality,
                                              dracua_linux_capture_t *meta, uint8_t *jpeg_buf,
                                              size_t jpeg_cap) {
    uint8_t *scaled = NULL;
    uint32_t out_w = 0u;
    uint32_t out_h = 0u;
    int32_t rc = dracua_downscale_rgb24(src_rgb, src_w, src_h, max_edge, &scaled, &out_w, &out_h);
    if (rc != DRACUA_LINUX_OK) {
        return rc;
    }
    uint8_t *jpeg = NULL;
    size_t jpeg_len = 0u;
    rc = dracua_jpeg_encode_rgb24(scaled, out_w, out_h, quality, &jpeg, &jpeg_len);
    free(scaled);
    if (rc != DRACUA_LINUX_OK) {
        return rc;
    }

    uint32_t lw = (logical_w > 0u) ? logical_w : src_w;
    uint32_t lh = (logical_h > 0u) ? logical_h : src_h;
    meta->width = out_w;
    meta->height = out_h;
    meta->original_width = src_w;
    meta->original_height = src_h;
    /* Points per pixel, matching macOS capture metadata. */
    meta->pixel_to_logical_x = (double)lw / (double)out_w;
    meta->pixel_to_logical_y = (double)lh / (double)out_h;
    meta->bytes_written = (uint32_t)jpeg_len;

    uint64_t copied = 0u;
    int32_t crc = dracua_linux_copy_out(jpeg, jpeg_len, jpeg_buf, jpeg_cap, &copied);
    free(jpeg);
    return crc;
}

/* ---------------------------------------------------------------- X11/Xvfb capture */

static int dracua_x11_window_is_covered(X11Display *dpy, X11Window root, X11Window win, int cap_w,
                                        int cap_h) {
    if (dpy == NULL || root == 0ul || win == 0ul || cap_w <= 0 || cap_h <= 0 ||
        g_x11.query_tree == NULL || g_x11.translate_coordinates == NULL) {
        return 0;
    }
    int wx = 0;
    int wy = 0;
    X11Window child = 0ul;
    g_x11_last_error = 0;
    if (g_x11.translate_coordinates(dpy, win, root, 0, 0, &wx, &wy, &child) == 0 ||
        g_x11_last_error != 0) {
        return 0;
    }

    /* Walk up from win to its top-level ancestor directly under root (handles WM reparenting). */
    X11Window top_win = win;
    for (int hop = 0; hop < 32; hop++) {
        X11Window r_ret = 0ul;
        X11Window p_ret = 0ul;
        X11Window *kids = NULL;
        unsigned int nkids = 0u;
        g_x11_last_error = 0;
        int qrc = g_x11.query_tree(dpy, top_win, &r_ret, &p_ret, &kids, &nkids);
        if (kids != NULL) {
            g_x11.free_mem(kids);
        }
        if (qrc == 0 || g_x11_last_error != 0 || p_ret == 0ul) {
            break;
        }
        if (p_ret == root) {
            break;
        }
        top_win = p_ret;
    }

    X11Window r_ret = 0ul;
    X11Window p_ret = 0ul;
    X11Window *children = NULL;
    unsigned int nchildren = 0u;
    g_x11_last_error = 0;
    if (g_x11.query_tree(dpy, root, &r_ret, &p_ret, &children, &nchildren) == 0 ||
        children == NULL || g_x11_last_error != 0) {
        if (children != NULL) {
            g_x11.free_mem(children);
        }
        return 0;
    }

    int found = 0;
    unsigned int top_idx = 0u;
    for (unsigned int i = 0u; i < nchildren; i++) {
        if (children[i] == top_win) {
            found = 1;
            top_idx = i;
            break;
        }
    }

    int covered = 0;
    if (found) {
        int64_t wx0 = (int64_t)wx;
        int64_t wy0 = (int64_t)wy;
        int64_t wx1 = wx0 + (int64_t)cap_w;
        int64_t wy1 = wy0 + (int64_t)cap_h;
        /* XQueryTree returns children bottom-to-top; indices > top_idx are stacked above top_win. */
        for (unsigned int j = top_idx + 1u; j < nchildren; j++) {
            X11WindowAttributes sa;
            memset(&sa, 0, sizeof(sa));
            g_x11_last_error = 0;
            if (g_x11.get_window_attributes(dpy, children[j], &sa) == 0 || g_x11_last_error != 0) {
                continue;
            }
            if (sa.map_state != 2 || sa.c_class == 2 || sa.width <= 0 || sa.height <= 0) {
                continue;
            }
            int64_t sx0 = (int64_t)sa.x;
            int64_t sy0 = (int64_t)sa.y;
            int64_t sx1 = sx0 + (int64_t)sa.width;
            int64_t sy1 = sy0 + (int64_t)sa.height;
            if (!(sx1 <= wx0 || wx1 <= sx0 || sy1 <= wy0 || wy1 <= sy0)) {
                covered = 1;
                break;
            }
        }
    }

    g_x11.free_mem(children);
    return covered;
}

static int32_t dracua_capture_x11(uint64_t window_id, uint32_t max_edge, uint32_t quality,
                                  dracua_linux_capture_t *meta, uint8_t *jpeg_buf,
                                  size_t jpeg_cap) {
    if (!g_x11.loaded_x11) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    X11Display *dpy = dracua_x11_open_display();
    if (dpy == NULL) {
        return DRACUA_LINUX_ERR_X11_UNAVAILABLE;
    }
    g_x11.set_error_handler(dracua_x11_nonfatal_error_handler);
    g_x11_last_error = 0;

    X11Window win = (X11Window)window_id;
    X11Window root = g_x11.default_root_window(dpy);
    X11WindowAttributes attrs;
    memset(&attrs, 0, sizeof(attrs));
    if (g_x11.get_window_attributes(dpy, win, &attrs) == 0 || g_x11_last_error != 0 ||
        attrs.width <= 0 || attrs.height <= 0) {
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }

    unsigned long drawable = (unsigned long)win;
    X11Pixmap comp_pix = 0ul;
    int redirected = 0;

    if (g_x11.loaded_xcomp && g_x11.free_pixmap != NULL) {
        int ev = 0, er = 0;
        if (g_x11.xcomp_query_extension(dpy, &ev, &er) != 0) {
            g_x11_last_error = 0;
            g_x11.xcomp_redirect_window(dpy, win, DRACUA_X11_COMPOSITE_REDIRECT_AUTOMATIC);
            g_x11.sync(dpy, 0);
            if (g_x11_last_error == 0) {
                redirected = 1;
                comp_pix = g_x11.xcomp_name_window_pixmap(dpy, win);
                g_x11.sync(dpy, 0);
                if (comp_pix != 0ul && g_x11_last_error == 0) {
                    drawable = (unsigned long)comp_pix;
                } else {
                    if (comp_pix != 0ul) {
                        g_x11.free_pixmap(dpy, comp_pix);
                        comp_pix = 0ul;
                    }
                    g_x11_last_error = 0;
                }
            }
        }
    }

    /* Without Composite, reading an unviewable or occluded window returns black/covering pixels. */
    if (comp_pix == 0ul &&
        (attrs.map_state != 2 ||
         dracua_x11_window_is_covered(dpy, root, win, attrs.width, attrs.height))) {
        if (redirected) {
            g_x11.xcomp_unredirect_window(dpy, win, DRACUA_X11_COMPOSITE_REDIRECT_AUTOMATIC);
            g_x11.sync(dpy, 0);
        }
        g_x11.close_display(dpy);
        return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    }

    uint8_t *rgb = NULL;
    uint32_t cap_w = (uint32_t)attrs.width;
    uint32_t cap_h = (uint32_t)attrs.height;

    /* Fast path: MIT-SHM XShmGetImage. */
    if (g_x11.loaded_xshm && g_x11.xshm_query_extension(dpy) != 0) {
        X11ShmSegmentInfo shminfo;
        memset(&shminfo, 0, sizeof(shminfo));
        shminfo.shmid = -1;
        X11Image *simg = g_x11.xshm_create_image(
            dpy, attrs.visual, (unsigned int)attrs.depth, DRACUA_X11_ZPIXMAP, NULL, &shminfo,
            cap_w, cap_h);
        if (simg != NULL && simg->bytes_per_line > 0 && simg->height > 0) {
            size_t shm_bytes = (size_t)simg->bytes_per_line * (size_t)simg->height;
            shminfo.shmid = shmget(IPC_PRIVATE, shm_bytes, IPC_CREAT | 0600);
            if (shminfo.shmid >= 0) {
                shminfo.shmaddr = (char *)shmat(shminfo.shmid, NULL, 0);
                if (shminfo.shmaddr != (char *)-1) {
                    simg->data = shminfo.shmaddr;
                    shminfo.readOnly = 0;
                    g_x11_last_error = 0;
                    int attached = g_x11.xshm_attach(dpy, &shminfo);
                    g_x11.sync(dpy, 0);
                    if (attached != 0 && g_x11_last_error == 0) {
                        int got = g_x11.xshm_get_image(dpy, drawable, simg, 0, 0,
                                                       DRACUA_X11_ALL_PLANES);
                        g_x11.sync(dpy, 0);
                        if (got != 0 && g_x11_last_error == 0) {
                            rgb = dracua_ximage_to_rgb24(simg);
                        }
                        g_x11.xshm_detach(dpy, &shminfo);
                        g_x11.sync(dpy, 0);
                    }
                    shmdt(shminfo.shmaddr);
                }
                shmctl(shminfo.shmid, IPC_RMID, NULL);
            }
            if (simg->f.destroy_image != NULL) {
                simg->f.destroy_image(simg);
            }
        } else if (simg != NULL && simg->f.destroy_image != NULL) {
            simg->f.destroy_image(simg);
        }
    }

    /* Bare-Xvfb / fallback path: XGetImage on the window or named pixmap. */
    if (rgb == NULL && g_x11.get_image != NULL) {
        g_x11_last_error = 0;
        X11Image *img = g_x11.get_image(dpy, drawable, 0, 0, cap_w, cap_h, DRACUA_X11_ALL_PLANES,
                                        DRACUA_X11_ZPIXMAP);
        if (img == NULL && drawable != (unsigned long)win && attrs.map_state == 2 &&
            !dracua_x11_window_is_covered(dpy, root, win, attrs.width, attrs.height)) {
            g_x11_last_error = 0;
            img = g_x11.get_image(dpy, (unsigned long)win, 0, 0, cap_w, cap_h,
                                  DRACUA_X11_ALL_PLANES, DRACUA_X11_ZPIXMAP);
        }
        if (img != NULL && g_x11_last_error == 0) {
            rgb = dracua_ximage_to_rgb24(img);
        }
        if (img != NULL && img->f.destroy_image != NULL) {
            img->f.destroy_image(img);
        }
    }

    if (comp_pix != 0ul && g_x11.free_pixmap != NULL) {
        g_x11.free_pixmap(dpy, comp_pix);
    }
    if (redirected) {
        g_x11.xcomp_unredirect_window(dpy, win, DRACUA_X11_COMPOSITE_REDIRECT_AUTOMATIC);
        g_x11.sync(dpy, 0);
    }
    g_x11.close_display(dpy);

    if (rgb == NULL) {
        return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    }
    int32_t rc = dracua_encode_and_copy_capture(rgb, cap_w, cap_h, cap_w, cap_h, max_edge, quality,
                                                meta, jpeg_buf, jpeg_cap);
    free(rgb);
    return rc;
}

/* ---------------------------------------------------------------- Wayland PipeWire capture */

#define DRACUA_PW_SEAL_SHRINK 0x0002

static int dracua_pw_has_shrink_seal(int fd) {
#if defined(__linux__) && defined(F_GET_SEALS) && defined(F_SEAL_SHRINK)
    int seals = fcntl(fd, F_GET_SEALS);
    return (seals >= 0 && (seals & F_SEAL_SHRINK) != 0);
#else
    if (g_pw.get_memfd_seals != NULL) {
        int seals = g_pw.get_memfd_seals(fd);
        return (seals >= 0 && (seals & DRACUA_PW_SEAL_SHRINK) != 0);
    }
    (void)fd;
    return 0;
#endif
}

static int32_t dracua_capture_wayland(uint64_t window_id, uint32_t max_edge, uint32_t quality,
                                      uint32_t timeout_ms, dracua_linux_capture_t *meta,
                                      uint8_t *jpeg_buf, size_t jpeg_cap) {
    pthread_mutex_lock(&g_state_mu);
    dracua_linux_portal_state_t pstate = g_portal_lc.state;
    pthread_mutex_unlock(&g_state_mu);

    int32_t grc = dracua_linux_portal_check_grant(&pstate, 0, 1);
    if (grc != DRACUA_LINUX_OK) {
        return grc;
    }
    if (!g_pw.loaded_pw) {
        return DRACUA_LINUX_ERR_DLOPEN_MISSING;
    }
    if (g_pw.grab_memfd_frame == NULL) {
        return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    }

    int64_t start_ms = dracua_mono_ms();
    dracua_pw_frame_info_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.fd = -1;
    int32_t frc = g_pw.grab_memfd_frame(window_id, timeout_ms, &frame);
    int64_t end_ms = dracua_mono_ms();
    if (frc == DRACUA_LINUX_ERR_CAPTURE_TIMEOUT ||
        (start_ms >= 0 && end_ms >= start_ms && (uint32_t)(end_ms - start_ms) >= timeout_ms &&
         frc != DRACUA_LINUX_OK)) {
        if (frame.fd >= 0) {
            close(frame.fd);
        }
        return DRACUA_LINUX_ERR_CAPTURE_TIMEOUT;
    }
    if (frc != DRACUA_LINUX_OK) {
        if (frame.fd >= 0) {
            close(frame.fd);
        }
        return frc;
    }

    /* Stream must stay bound to the requested window_id. */
    if (frame.window_id != window_id) {
        if (frame.fd >= 0) {
            close(frame.fd);
        }
        return DRACUA_LINUX_ERR_WINDOW_NOT_FOUND;
    }

    /* Honest refusal for DMA-BUF-only streams (zero GBM/EGL dependency). */
    if (frame.data_type != DRACUA_PW_DATA_MEMFD) {
        if (frame.fd >= 0) {
            close(frame.fd);
        }
        return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    }
    if (frame.pixel_fmt != DRACUA_PW_FMT_BGRX && frame.pixel_fmt != DRACUA_PW_FMT_RGBX &&
        frame.pixel_fmt != DRACUA_PW_FMT_BGRA && frame.pixel_fmt != DRACUA_PW_FMT_RGBA) {
        if (frame.fd >= 0) {
            close(frame.fd);
        }
        return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    }
    if (frame.fd < 0 || frame.map_size == 0u || frame.width == 0u || frame.height == 0u ||
        frame.width > 65535u || frame.height > 65535u) {
        if (frame.fd >= 0) {
            close(frame.fd);
        }
        return DRACUA_LINUX_ERR_PIPEWIRE_UNAVAILABLE;
    }

    /* Require F_SEAL_SHRINK BEFORE fstat so the producer cannot truncate the memfd after fstat. */
    if (!dracua_pw_has_shrink_seal(frame.fd)) {
        close(frame.fd);
        return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    }

    /* Verify real MemFd backing file size via fstat before mmap to prevent SIGBUS. */
    struct stat st;
    if (fstat(frame.fd, &st) != 0 || st.st_size <= 0 ||
        (uint64_t)st.st_size < (uint64_t)frame.map_size) {
        close(frame.fd);
        return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    }

    void *mapped = mmap(NULL, frame.map_size, PROT_READ, MAP_SHARED, frame.fd, 0);
    close(frame.fd);
    if (mapped == MAP_FAILED) {
        return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    }
    uint8_t *rgb = dracua_pw_frame_to_rgb24(&frame, (const uint8_t *)mapped);
    munmap(mapped, frame.map_size);
    if (rgb == NULL) {
        return DRACUA_LINUX_ERR_CAPTURE_UNAVAILABLE;
    }
    int32_t rc = dracua_encode_and_copy_capture(rgb, frame.width, frame.height, frame.width,
                                                frame.height, max_edge, quality, meta, jpeg_buf,
                                                jpeg_cap);
    free(rgb);
    return rc;
}

DRACUA_LINUX_EXPORT int32_t dracua_linux_capture_window_jpeg(uint64_t window_id, uint32_t max_edge,
                                                             uint32_t quality, uint32_t timeout_ms,
                                                             dracua_linux_capture_t *meta,
                                                             uint8_t *jpeg_buf, size_t jpeg_cap) {
    dracua_ensure_runtime_init();
    if (meta == NULL) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    memset(meta, 0, sizeof(*meta));
    if (window_id == 0u || quality > 100u || timeout_ms == 0u || timeout_ms > 60000u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }
    if (jpeg_buf == NULL && jpeg_cap > 0u) {
        return DRACUA_LINUX_ERR_INVALID_ARG;
    }

    int32_t session_kind = dracua_detect_session_kind();
    if (session_kind == DRACUA_LINUX_SESSION_WAYLAND ||
        session_kind == DRACUA_LINUX_SESSION_HEADLESS_WAYLAND) {
        return dracua_capture_wayland(window_id, max_edge, quality, timeout_ms, meta, jpeg_buf,
                                      jpeg_cap);
    }
    return dracua_capture_x11(window_id, max_edge, quality, meta, jpeg_buf, jpeg_cap);
}

#endif /* __linux__ || DRACUA_LINUX_TEST_POSIX_MOCK */

#else
typedef int dracua_linux_capture_nonlinux_unused_t;
#endif
