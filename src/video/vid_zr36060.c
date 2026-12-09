/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          Zoran ZR36060 integrated JPEG codec, from its data sheet
 *          (544-00019-0, Info\Specs\Video\Video Capture\Zoran).
 *
 *          The host interface (ADDR[1:0]: 0 the code FIFO in Code Slave
 *          mode, 1 and 2 the 10-bit host address, 3 the data there), the
 *          1 KB internal memory with its registers (000h-021h control,
 *          022h/023h ID 33h/01h, 030h-05Fh video) and JPEG marker
 *          segments (SOF 060h, SOS 07Ah, DRI 0C0h, DQT 0CCh, DHT 1D4h,
 *          APP 380h, COM 3C0h, each stored as it appears in a stream,
 *          marker first), made effective by the Load bit.
 *
 *          Compression: a field at the video port becomes one baseline
 *          JPEG image in the code FIFO -- SOI, the optional segments the
 *          Markers Enable register asks for in the chip's fixed order
 *          (APP, COM, DRI, DQT, DHT), SOF0, SOS, the scan, EOI and one to
 *          four FFh bytes to a multiple of four (5.2.2). The quantisation
 *          tables are the DQT segment's times the Scale Factor (011h/012h,
 *          8.8), the Huffman tables the DHT segment's; the active area is
 *          the SOF's size taken from the middle of the field, HScale/
 *          VScale (032h) decimating. After the field: ACV (016h-019h) is
 *          the scan's size in bits, ACV_TRUN 0 (no block is ever
 *          truncated: MBCV and AF are not applied), and without FSF the
 *          Scale Factor moves towards TCV_NET (009h-00Ch) -- the real
 *          chip's formula is not published: here SF x ACV / TCV, at most
 *          doubled or halved a field. END, EOAV and ProCnt in the
 *          Interrupt Status register; with an enabled event the chip
 *          waits for the host to read it (WAIT-ISR) before the next field.
 *          While START is asserted every field is compressed, once the
 *          last one's code has been read out (FRAME is not modelled).
 *
 *          Decompression (Codec Mode 00h): code bytes written to the FIFO
 *          up to an EOI are decoded (baseline, three components, the
 *          tables in the stream or else the loaded ones, restart
 *          intervals) into a field of 4:2:2 the video side can fetch.
 *
 *          BEIGE_ZR36060_LOG=1 logs fields and loads, =2 register writes.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/vid_zr36060.h>

#define ZR_LOAD     0x000
#define ZR_CFSR     0x001
#define ZR_CIR      0x002
#define ZR_CMR      0x003
#define ZR_MBCV     0x005
#define ZR_MER      0x006
#define ZR_IMR      0x007
#define ZR_ISR      0x008
#define ZR_TCV_NET  0x009
#define ZR_TCV_DATA 0x00d
#define ZR_SF       0x011
#define ZR_AF       0x013
#define ZR_ACV      0x016
#define ZR_ACT      0x01a
#define ZR_ACV_TRUN 0x01e
#define ZR_DEVID    0x022
#define ZR_REV      0x023
#define ZR_SR       0x032 /* scaling */
#define ZR_SOF      0x060
#define ZR_SOS      0x07a
#define ZR_DRI      0x0c0
#define ZR_DQT      0x0cc
#define ZR_DHT      0x1d4
#define ZR_APP      0x380
#define ZR_COM      0x3c0

#define CMR_COMP  0x80
#define CMR_ATP   0x40
#define CMR_PASS2 0x20
#define CMR_TLM   0x10
#define CMR_BRC   0x04
#define CMR_FSF   0x02

#define MER_APP 0x80
#define MER_COM 0x40
#define MER_DRI 0x20
#define MER_DQT 0x10
#define MER_DHT 0x08

#define ISR_EOAV   0x08
#define ISR_EOI    0x04
#define ISR_END    0x02
#define ISR_DATERR 0x01

#define ZR_MAX_W 768
#define ZR_MAX_H 640

typedef struct zr_huff_t {
    int      valid;
    uint8_t  bits[17];
    uint8_t  vals[256];
    /* encoding */
    uint16_t code[256];
    uint8_t  size[256];
    /* decoding */
    int      mincode[17];
    int      maxcode[18];
    int      valptr[17];
} zr_huff_t;

typedef struct zr_comp_t {
    int id;
    int h;
    int v;
    int tq;
    int td;
    int ta;
    int pred;
} zr_comp_t;

struct zr36060_t {
    uint8_t  ram[1024];
    uint16_t haddr;
    int      reset; /* RESET# low */
    int      sleep; /* SLEEP# low */
    int      loaded;
    int      start; /* START asserted */

    uint8_t  isr;
    uint8_t  procnt;
    int      wait_isr;
    uint32_t fields;

    /* tables as loaded */
    uint8_t   q[4][64]; /* in zigzag order, unscaled */
    zr_huff_t huff[2][4];

    /* compression: the field's code, read out through the FIFO */
    uint8_t *code;
    size_t   code_len;
    size_t   code_pos;
    size_t   code_cap;
    int      field_open;

    /* decompression */
    uint8_t *din;
    size_t   din_len;
    size_t   din_cap;
    uint8_t *out;
    int      out_w;
    int      out_h;
    int      out_new;
};

static const uint8_t zr_zigzag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

/* ISO 10918-1 Annex K tables: what a stream without DHT segments, and a
   chip whose DHT memory was never written, fall back on. */
static const uint8_t zr_std_dc_bits[2][16] = {
    { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 }
};
static const uint8_t zr_std_dc_vals[12]     = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const uint8_t zr_std_ac_bits[2][16]  = {
    { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d },
    { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 }
};
static const uint8_t zr_std_ac_vals[2][162] = {
    { 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71,
     0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
     0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
     0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
     0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83,
     0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
     0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
     0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
     0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa },
    { 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22,
     0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
     0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36,
     0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
     0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
     0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
     0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
     0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
     0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa }
};
/* Annex K.1/K.2 quantisation tables, in zigzag order */
static const uint8_t zr_std_q[2][64] = {
    { 16, 11, 12, 14, 12, 10, 16, 14, 13, 14, 18, 17, 16, 19, 24, 40, 26, 24, 22, 22, 24, 49,
     35, 37, 29, 40, 58, 51, 61, 60, 57, 51, 56, 55, 64, 72, 92, 78, 64, 68, 87, 69, 55, 56,
     80, 109, 81, 87, 95, 98, 103, 104, 103, 62, 77, 113, 121, 112, 100, 120, 92, 101, 103, 99 },
    { 17, 18, 18, 24, 21, 24, 47, 26, 26, 47, 99, 66, 56, 66, 99, 99, 99, 99, 99, 99, 99, 99,
     99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
     99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99 }
};

/* --- Logging ------------------------------------------------------------- */

static int
zr_log_level(void)
{
    static int lvl = -1;

    if (lvl < 0) {
        const char *e = getenv("BEIGE_ZR36060_LOG");
        lvl           = e ? atoi(e) : 0;
    }
    return lvl;
}

static void
zr_log(int lvl, const char *fmt, ...)
{
    va_list ap;

    if (zr_log_level() >= lvl) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

/* --- Tables -------------------------------------------------------------- */

static uint32_t
zr_be(const zr36060_t *z, int a, int n)
{
    uint32_t v = 0;

    for (int i = 0; i < n; i++)
        v = (v << 8) | z->ram[(a + i) & 0x3ff];
    return v;
}

static void
zr_set_be(zr36060_t *z, int a, int n, uint32_t v)
{
    for (int i = n - 1; i >= 0; i--) {
        z->ram[(a + i) & 0x3ff] = v & 0xff;
        v >>= 8;
    }
}

/* Builds a table's codes from its BITS and HUFFVAL lists (Annex C); 0 when
   the lists are not a Huffman code. */
static int
zr_huff_build(zr_huff_t *h, const uint8_t *bits16, const uint8_t *vals, int nvals_max)
{
    int n    = 0;
    int code = 0;
    int k    = 0;

    memset(h, 0, sizeof(*h));
    for (int i = 0; i < 16; i++) {
        h->bits[i + 1] = bits16[i];
        n += bits16[i];
    }
    if ((n == 0) || (n > 256) || (n > nvals_max))
        return 0;
    memcpy(h->vals, vals, n);
    for (int l = 1; l <= 16; l++) {
        h->valptr[l]  = k;
        h->mincode[l] = code;
        for (int i = 0; i < h->bits[l]; i++) {
            if (code >= (1 << l))
                return 0;
            h->code[h->vals[k]] = (uint16_t) code;
            h->size[h->vals[k]] = (uint8_t) l;
            code++;
            k++;
        }
        h->maxcode[l] = h->bits[l] ? (code - 1) : -1;
        code <<= 1;
    }
    h->maxcode[17] = 0x7fffffff;
    h->valid       = 1;
    return n;
}

static void
zr_std_tables(zr36060_t *z)
{
    for (int i = 0; i < 2; i++) {
        zr_huff_build(&z->huff[0][i], zr_std_dc_bits[i], zr_std_dc_vals, 12);
        zr_huff_build(&z->huff[1][i], zr_std_ac_bits[i], zr_std_ac_vals[i], 162);
        memcpy(z->q[i], zr_std_q[i], 64);
    }
}

/* A DQT segment's body: tables of 8-bit entries. */
static void
zr_parse_dqt(zr36060_t *z, const uint8_t *p, int len)
{
    while (len >= 65) {
        const int tq = p[0] & 0x0f;

        if ((p[0] >> 4) != 0) /* 16-bit entries: not baseline */
            return;
        if (tq < 4)
            memcpy(z->q[tq], p + 1, 64);
        p += 65;
        len -= 65;
    }
}

static void
zr_parse_dht(zr36060_t *z, const uint8_t *p, int len)
{
    while (len >= 17) {
        const int tc = (p[0] >> 4) & 1;
        const int th = p[0] & 3;
        int       n  = 0;
        zr_huff_t h;

        for (int i = 0; i < 16; i++)
            n += p[1 + i];
        if ((n > 256) || (17 + n > len))
            return;
        if (zr_huff_build(&h, p + 1, p + 17, n))
            z->huff[tc][th] = h;
        p += 17 + n;
        len -= 17 + n;
    }
}

/* The Load bit: the tables in the internal memory become the working ones. */
static void
zr_load(zr36060_t *z)
{
    int len;

    if ((z->ram[ZR_DQT] == 0xff) && (z->ram[ZR_DQT + 1] == 0xdb)) {
        len = (int) zr_be(z, ZR_DQT + 2, 2) - 2;
        if ((len > 0) && (ZR_DQT + 4 + len <= ZR_DHT))
            zr_parse_dqt(z, &z->ram[ZR_DQT + 4], len);
    }
    if ((z->ram[ZR_DHT] == 0xff) && (z->ram[ZR_DHT + 1] == 0xc4)) {
        len = (int) zr_be(z, ZR_DHT + 2, 2) - 2;
        if ((len > 0) && (ZR_DHT + 4 + len <= ZR_APP))
            zr_parse_dht(z, &z->ram[ZR_DHT + 4], len);
    }
    z->loaded = 1;
    zr_log(1, "ZR36060: load; mode %02X, markers %02X, SF %04X, TCV_NET %u, SOF %ux%u, scaling %02X, code if %02X\n",
           z->ram[ZR_CMR], z->ram[ZR_MER], zr_be(z, ZR_SF, 2), zr_be(z, ZR_TCV_NET, 4), zr_be(z, ZR_SOF + 7, 2),
           zr_be(z, ZR_SOF + 5, 2), z->ram[ZR_SR], z->ram[ZR_CIR]);
}

static void
zr_reset(zr36060_t *z)
{
    memset(z->ram, 0, sizeof(z->ram));
    z->ram[ZR_CIR] = 0x01; /* code master */
    z->ram[ZR_CMR] = CMR_COMP;
    z->haddr       = 0;
    z->loaded      = 0;
    z->isr         = ISR_END;
    z->procnt      = 1;
    z->wait_isr    = 0;
    z->code_len = z->code_pos = 0;
    z->field_open             = 0;
    z->din_len                = 0;
    z->out_new                = 0;
    zr_std_tables(z);
}

/* --- Compression --------------------------------------------------------- */

typedef struct zr_bits_t {
    zr36060_t *z;
    uint32_t   acc;
    int        n;
} zr_bits_t;

static void
zr_put_byte(zr36060_t *z, uint8_t b)
{
    if (z->code_len >= z->code_cap) {
        const size_t ncap = z->code_cap ? (z->code_cap * 2) : 65536;
        uint8_t     *nb   = (uint8_t *) realloc(z->code, ncap);

        if (!nb)
            return;
        z->code     = nb;
        z->code_cap = ncap;
    }
    z->code[z->code_len++] = b;
}

static void
zr_put_bits(zr_bits_t *bw, uint32_t code, int size)
{
    if (!size)
        return;
    bw->acc = (bw->acc << size) | (code & ((1u << size) - 1));
    bw->n += size;
    while (bw->n >= 8) {
        const uint8_t b = (uint8_t) (bw->acc >> (bw->n - 8));

        zr_put_byte(bw->z, b);
        if (b == 0xff)
            zr_put_byte(bw->z, 0x00);
        bw->n -= 8;
    }
}

static void
zr_flush_bits(zr_bits_t *bw)
{
    if (bw->n > 0)
        zr_put_bits(bw, 0x7f, 8 - bw->n);
    bw->acc = 0;
    bw->n   = 0;
}

/* A memory segment as it goes into the stream: marker, length, body. */
static void
zr_put_segment(zr36060_t *z, int a, int max)
{
    int len = (int) zr_be(z, a + 2, 2) + 2;

    if (z->ram[a] != 0xff)
        return;
    if (len > max)
        len = max;
    for (int i = 0; i < len; i++)
        zr_put_byte(z, z->ram[(a + i) & 0x3ff]);
}

/* The forward DCT (the AAN float form), then quantisation by 'q' (natural
   order divisors with the AAN scale folded in). */
static void
zr_fdct_quant(const float *in, const float *qdiv, int16_t *out)
{
    float d[64];
    float t0;
    float t1;
    float t2;
    float t3;
    float t4;
    float t5;
    float t6;
    float t7;
    float t10;
    float t11;
    float t12;
    float t13;
    float z1;
    float z2;
    float z3;
    float z4;
    float z5;
    float z11;
    float z13;

    memcpy(d, in, sizeof(d));
    for (int pass = 0; pass < 2; pass++) {
        const int st = pass ? 8 : 1; /* element step along the transform */
        const int ln = pass ? 1 : 8; /* step between the eight transforms */

        for (int i = 0; i < 8; i++) {
            float *p = d + i * ln;

            t0 = p[0 * st] + p[7 * st];
            t7 = p[0 * st] - p[7 * st];
            t1 = p[1 * st] + p[6 * st];
            t6 = p[1 * st] - p[6 * st];
            t2 = p[2 * st] + p[5 * st];
            t5 = p[2 * st] - p[5 * st];
            t3 = p[3 * st] + p[4 * st];
            t4 = p[3 * st] - p[4 * st];

            t10 = t0 + t3;
            t13 = t0 - t3;
            t11 = t1 + t2;
            t12 = t1 - t2;

            p[0 * st] = t10 + t11;
            p[4 * st] = t10 - t11;
            z1        = (t12 + t13) * 0.707106781f;
            p[2 * st] = t13 + z1;
            p[6 * st] = t13 - z1;

            t10 = t4 + t5;
            t11 = t5 + t6;
            t12 = t6 + t7;
            z5  = (t10 - t12) * 0.382683433f;
            z2  = 0.541196100f * t10 + z5;
            z4  = 1.306562965f * t12 + z5;
            z3  = t11 * 0.707106781f;
            z11 = t7 + z3;
            z13 = t7 - z3;

            p[5 * st] = z13 + z2;
            p[3 * st] = z13 - z2;
            p[1 * st] = z11 + z4;
            p[7 * st] = z11 - z4;
        }
    }
    for (int i = 0; i < 64; i++) {
        const float v = d[i] * qdiv[i];

        out[i] = (int16_t) ((v < 0.0f) ? (int) (v - 0.5f) : (int) (v + 0.5f));
    }
}

static void
zr_encode_block(zr_bits_t *bw, const int16_t *blk, int *pred, const zr_huff_t *dc, const zr_huff_t *ac)
{
    int diff = blk[0] - *pred;
    int v    = diff;
    int nb   = 0;
    int run  = 0;

    *pred = blk[0];
    if (v < 0) {
        v = -v;
        diff--;
    }
    while (v) {
        nb++;
        v >>= 1;
    }
    zr_put_bits(bw, dc->code[nb], dc->size[nb]);
    if (nb)
        zr_put_bits(bw, (uint32_t) diff, nb);

    for (int k = 1; k < 64; k++) {
        int c = blk[zr_zigzag[k]];

        if (!c) {
            run++;
            continue;
        }
        while (run > 15) {
            zr_put_bits(bw, ac->code[0xf0], ac->size[0xf0]);
            run -= 16;
        }
        v = c;
        if (v < 0) {
            v = -v;
            c--;
        }
        nb = 0;
        while (v) {
            nb++;
            v >>= 1;
        }
        zr_put_bits(bw, ac->code[(run << 4) | nb], ac->size[(run << 4) | nb]);
        zr_put_bits(bw, (uint32_t) c, nb);
        run = 0;
    }
    if (run)
        zr_put_bits(bw, ac->code[0x00], ac->size[0x00]);
}

static const float zr_aan[8] = { 1.0f, 1.387039845f, 1.306562965f, 1.175875602f,
                                 1.0f, 0.785694958f, 0.541196100f, 0.275899379f };

int
zr36060_field_in(zr36060_t *z, zr36060_line_t line, void *priv, int width, int lines, int even)
{
    const uint8_t cmr = z->ram[ZR_CMR];
    const uint8_t mer = z->ram[ZR_MER];
    zr_comp_t     comp[3];
    zr_bits_t     bw;
    float         qdiv[4][64];
    uint8_t       qs[4][64];
    uint32_t      sf;
    int           w;
    int           h;
    int           hs;
    int           vs;
    int           x0;
    int           y0;
    int           hmax = 1;
    int           ri;
    int           mcus;
    int           mcu_w;
    int           mcux;
    int           mcuy;
    size_t        scan_start;
    uint32_t      acv;
    static uint8_t *plane[3];
    static int      plane_w;
    static int      plane_h;

    if (z->reset || z->sleep || !z->start || !z->loaded || !(cmr & CMR_COMP) || z->field_open || z->wait_isr)
        return 0;

    /* the frame: three components, 4:2:2 as the chip makes it */
    if ((z->ram[ZR_SOF] != 0xff) || (z->ram[ZR_SOF + 1] != 0xc0) || (z->ram[ZR_SOF + 9] != 3))
        return 0;
    h = (int) zr_be(z, ZR_SOF + 5, 2);
    w = (int) zr_be(z, ZR_SOF + 7, 2);
    if ((w < 8) || (h < 8) || (w > ZR_MAX_W) || (h > ZR_MAX_H))
        return 0;
    for (int c = 0; c < 3; c++) {
        comp[c].id   = z->ram[ZR_SOF + 10 + c * 3];
        comp[c].h    = z->ram[ZR_SOF + 11 + c * 3] >> 4;
        comp[c].v    = z->ram[ZR_SOF + 11 + c * 3] & 0x0f;
        comp[c].tq   = z->ram[ZR_SOF + 12 + c * 3] & 3;
        comp[c].td   = (z->ram[ZR_SOS + 6 + c * 2] >> 4) & 3;
        comp[c].ta   = z->ram[ZR_SOS + 6 + c * 2] & 3;
        comp[c].pred = 0;
        if ((comp[c].h < 1) || (comp[c].h > 2) || (comp[c].v != 1))
            return 0;
        if (!z->huff[0][comp[c].td].valid || !z->huff[1][comp[c].ta].valid)
            return 0;
        if (comp[c].h > hmax)
            hmax = comp[c].h;
    }

    /* the scaled quantisation tables */
    sf = zr_be(z, ZR_SF, 2);
    if (!sf)
        sf = 1;
    for (int t = 0; t < 4; t++)
        for (int i = 0; i < 64; i++) {
            uint32_t q = (z->q[t][i] * sf + 128) >> 8;
            const int n = zr_zigzag[i];

            q        = (q < 1) ? 1 : ((q > 255) ? 255 : q);
            qs[t][i] = (uint8_t) q;
            qdiv[t][n] = 1.0f / ((float) q * zr_aan[n >> 3] * zr_aan[n & 7] * 8.0f);
        }

    /* the active area: the SOF's size from the middle of what arrives */
    hs = 1 << (z->ram[ZR_SR] & 3);
    if (hs > 4)
        hs = 1;
    vs = (z->ram[ZR_SR] & 4) ? 2 : 1;
    x0 = ((width - w * hs) / 2) & ~1;
    y0 = (lines - h * vs) / 2;
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;

    mcu_w = 8 * hmax;
    mcux  = (w + mcu_w - 1) / mcu_w;
    mcuy  = (h + 7) / 8;
    if ((plane_w < mcux * mcu_w) || (plane_h < mcuy * 8)) {
        plane_w = mcux * mcu_w;
        plane_h = mcuy * 8;
        for (int c = 0; c < 3; c++) {
            free(plane[c]);
            plane[c] = (uint8_t *) malloc((size_t) plane_w * plane_h);
        }
    }
    if (!plane[0] || !plane[1] || !plane[2])
        return 0;
    for (int y = 0; y < mcuy * 8; y++) {
        const int      sy = y0 + ((y < h) ? y : (h - 1)) * vs;
        const uint8_t *in = (sy < lines) ? line(priv, sy) : NULL;
        uint8_t       *py = plane[0] + (size_t) y * plane_w;
        uint8_t       *pu = plane[1] + (size_t) y * plane_w;
        uint8_t       *pv = plane[2] + (size_t) y * plane_w;

        for (int x = 0; x < mcux * mcu_w; x++) {
            const int xx = (x < w) ? x : (w - 1);
            int       sx = x0 + xx * hs;
            int       yv = 16;
            int       uv = 128;
            int       vv = 128;

            if (in && (sx < width)) {
                if (hs > 1) {
                    int acc = 0;
                    int n   = 0;

                    for (int k = 0; (k < hs) && (sx + k < width); k++, n++)
                        acc += in[(sx + k) * 2];
                    yv = acc / n;
                } else
                    yv = in[sx * 2];
                sx &= ~1;
                uv = in[sx * 2 + 1];
                vv = in[sx * 2 + 3];
            }
            py[x] = (uint8_t) yv;
            pu[x] = (uint8_t) uv; /* at luma resolution; picked every other below */
            pv[x] = (uint8_t) vv;
        }
    }

    /* the stream */
    z->code_len   = 0;
    z->code_pos   = 0;
    z->isr        = 0;
    z->procnt     = (z->procnt + 1) & 3;
    zr_put_byte(z, 0xff);
    zr_put_byte(z, 0xd8);
    if (mer & MER_APP)
        zr_put_segment(z, ZR_APP, 64);
    if (mer & MER_COM)
        zr_put_segment(z, ZR_COM, 64);
    ri = 0;
    if ((mer & MER_DRI) && (z->ram[ZR_DRI] == 0xff) && (z->ram[ZR_DRI + 1] == 0xdd)) {
        ri = (int) zr_be(z, ZR_DRI + 4, 2);
        zr_put_segment(z, ZR_DRI, 6);
    }
    if ((mer & MER_DQT) && (z->ram[ZR_DQT] == 0xff)) {
        /* the scaled tables, as they are used */
        int len = (int) zr_be(z, ZR_DQT + 2, 2) - 2;

        if (len > (ZR_DHT - ZR_DQT - 4))
            len = ZR_DHT - ZR_DQT - 4;
        zr_put_byte(z, 0xff);
        zr_put_byte(z, 0xdb);
        zr_put_byte(z, z->ram[ZR_DQT + 2]);
        zr_put_byte(z, z->ram[ZR_DQT + 3]);
        for (int o = 0; o + 65 <= len; o += 65) {
            const int tq = z->ram[ZR_DQT + 4 + o] & 3;

            zr_put_byte(z, z->ram[ZR_DQT + 4 + o]);
            for (int i = 0; i < 64; i++)
                zr_put_byte(z, qs[tq][i]);
        }
    }
    if ((mer & MER_DHT) && (z->ram[ZR_DHT] == 0xff))
        zr_put_segment(z, ZR_DHT, ZR_APP - ZR_DHT);
    zr_put_segment(z, ZR_SOF, 19);
    zr_put_segment(z, ZR_SOS, 14);
    scan_start = z->code_len;

    bw.z   = z;
    bw.acc = 0;
    bw.n   = 0;
    mcus   = 0;
    for (int my = 0; my < mcuy; my++)
        for (int mx = 0; mx < mcux; mx++) {
            if (ri && mcus && !(mcus % ri)) {
                zr_flush_bits(&bw);
                zr_put_byte(z, 0xff);
                zr_put_byte(z, (uint8_t) (0xd0 + (((mcus / ri) - 1) & 7)));
                comp[0].pred = comp[1].pred = comp[2].pred = 0;
            }
            for (int c = 0; c < 3; c++) {
                const int sub = hmax / comp[c].h; /* 1, or 2: every other sample */

                for (int b = 0; b < comp[c].h; b++) {
                    float          f[64];
                    int16_t        blk[64];
                    const uint8_t *p = plane[c] + (size_t) (my * 8) * plane_w + mx * mcu_w + b * 8 * sub;

                    for (int yy = 0; yy < 8; yy++)
                        for (int xx = 0; xx < 8; xx++)
                            f[yy * 8 + xx] = (float) p[(size_t) yy * plane_w + xx * sub] - 128.0f;
                    zr_fdct_quant(f, qdiv[comp[c].tq], blk);
                    zr_encode_block(&bw, blk, &comp[c].pred, &z->huff[0][comp[c].td], &z->huff[1][comp[c].ta]);
                }
            }
            mcus++;
        }
    zr_flush_bits(&bw);
    acv = (uint32_t) (z->code_len - scan_start) * 8;
    zr_put_byte(z, 0xff);
    zr_put_byte(z, 0xd9);
    /* to a multiple of four, one to four bytes of FFh (5.2.2) */
    do
        zr_put_byte(z, 0xff);
    while (z->code_len & 3);

    /* the pass's results, and the next field's scale factor */
    zr_set_be(z, ZR_ACV, 4, acv);
    zr_set_be(z, ZR_ACV_TRUN, 4, 0);
    if (!(cmr & CMR_FSF)) {
        const uint32_t tcv = zr_be(z, ZR_TCV_NET, 4);

        if (tcv) {
            uint64_t nsf = ((uint64_t) sf * acv) / tcv;

            if (nsf > (uint64_t) sf * 2)
                nsf = (uint64_t) sf * 2;
            if (nsf < sf / 2)
                nsf = sf / 2;
            nsf = (nsf < 1) ? 1 : ((nsf > 0xffff) ? 0xffff : nsf);
            zr_set_be(z, ZR_SF, 2, (uint32_t) nsf);
        }
    }
    z->isr |= ISR_EOAV;
    z->field_open = 1;
    z->fields++;
    if ((z->fields <= 4) || !(z->fields & 63))
        zr_log(1, "ZR36060: %s field %u compressed, %ux%u (source %ix%i from %i,%i), SF %04X -> %04X, %u bytes, scan %u bits\n",
               even ? "even" : "odd", z->fields, w, h, width, lines, x0, y0, sf, zr_be(z, ZR_SF, 2), (unsigned) z->code_len, acv);
    return 1;
}

int
zr36060_code_avail(const zr36060_t *z)
{
    return z->field_open ? (int) (z->code_len - z->code_pos) : 0;
}

int
zr36060_compressing(const zr36060_t *z)
{
    return !z->reset && !z->sleep && z->loaded && (z->ram[ZR_CMR] & CMR_COMP);
}

static void
zr_field_end(zr36060_t *z)
{
    z->field_open = 0;
    z->isr |= ISR_END;
    if (z->isr & z->ram[ZR_IMR] & 0x0f)
        z->wait_isr = 1;
}

/* --- Decompression ------------------------------------------------------- */

typedef struct zr_dec_t {
    const uint8_t *p;
    const uint8_t *end;
    uint32_t       acc;
    int            n;
    int            marker; /* a marker met in the scan data */
} zr_dec_t;

static int
zr_get_bit(zr_dec_t *d)
{
    if (!d->n) {
        uint8_t b = 0;

        if (!d->marker && (d->p < d->end)) {
            b = *d->p++;
            if (b == 0xff) {
                if ((d->p < d->end) && (*d->p == 0x00))
                    d->p++;
                else {
                    d->marker = 1;
                    d->p--;
                    b = 0;
                }
            }
        }
        d->acc = b;
        d->n   = 8;
    }
    d->n--;
    return (d->acc >> d->n) & 1;
}

static int
zr_get_bits(zr_dec_t *d, int n)
{
    int v = 0;

    while (n--)
        v = (v << 1) | zr_get_bit(d);
    return v;
}

static int
zr_decode_sym(zr_dec_t *d, const zr_huff_t *h)
{
    int code = 0;

    for (int l = 1; l <= 16; l++) {
        code = (code << 1) | zr_get_bit(d);
        if ((h->maxcode[l] >= 0) && (code <= h->maxcode[l]) && (code >= h->mincode[l]))
            return h->vals[(h->valptr[l] + code - h->mincode[l]) & 0xff];
    }
    return 0;
}

static int
zr_extend(int v, int n)
{
    return (n && (v < (1 << (n - 1)))) ? (v - (1 << n) + 1) : v;
}

static void
zr_idct(const float *in, uint8_t *out, int stride)
{
    static float c[8][8];
    static int   have;
    float        t[64];

    if (!have) {
        for (int x = 0; x < 8; x++)
            for (int u = 0; u < 8; u++)
                c[x][u] = (float) (((u == 0) ? 0.353553391 : 0.5) * cos((2 * x + 1) * u * 3.14159265358979 / 16.0));
        have = 1;
    }
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            float s = 0.0f;

            for (int u = 0; u < 8; u++)
                s += c[x][u] * in[y * 8 + u];
            t[y * 8 + x] = s;
        }
    for (int x = 0; x < 8; x++)
        for (int y = 0; y < 8; y++) {
            float s = 128.5f;
            int   v;

            for (int u = 0; u < 8; u++)
                s += c[y][u] * t[u * 8 + x];
            v                   = (int) s;
            out[y * stride + x] = (uint8_t) ((v < 0) ? 0 : ((v > 255) ? 255 : v));
        }
}

/* One image in z->din, from SOI to EOI. */
static void
zr_decode(zr36060_t *z)
{
    const uint8_t *p   = z->din;
    const uint8_t *end = z->din + z->din_len;
    zr_comp_t      comp[3];
    int            ncomp = 0;
    int            w     = 0;
    int            h     = 0;
    int            ri    = 0;
    int            hmax  = 1;
    int            vmax  = 1;
    int            mcux;
    int            mcuy;
    int            pw;
    int            ph;
    uint8_t       *plane[3] = { NULL, NULL, NULL };
    zr_dec_t       d;
    int            mcus = 0;
    int            ok   = 0;

    memset(comp, 0, sizeof(comp));
    while (p + 4 <= end) {
        int m;
        int len;

        if (*p != 0xff) {
            p++;
            continue;
        }
        m = p[1];
        if ((m == 0xff) || (m == 0x00)) {
            p++;
            continue;
        }
        p += 2;
        if ((m == 0xd8) || ((m >= 0xd0) && (m <= 0xd7)))
            continue;
        if (m == 0xd9)
            break;
        len = (p[0] << 8) | p[1];
        if ((len < 2) || (p + len > end))
            break;
        switch (m) {
            case 0xdb:
                zr_parse_dqt(z, p + 2, len - 2);
                break;
            case 0xc4:
                zr_parse_dht(z, p + 2, len - 2);
                break;
            case 0xdd:
                ri = (p[2] << 8) | p[3];
                break;
            case 0xc0:
                h     = (p[3] << 8) | p[4];
                w     = (p[5] << 8) | p[6];
                ncomp = p[7];
                if ((ncomp != 3) || (len < 8 + 9))
                    return;
                for (int c = 0; c < 3; c++) {
                    comp[c].id = p[8 + c * 3];
                    comp[c].h  = p[9 + c * 3] >> 4;
                    comp[c].v  = p[9 + c * 3] & 0x0f;
                    comp[c].tq = p[10 + c * 3] & 3;
                    if ((comp[c].h < 1) || (comp[c].h > 2) || (comp[c].v < 1) || (comp[c].v > 2))
                        return;
                    if (comp[c].h > hmax)
                        hmax = comp[c].h;
                    if (comp[c].v > vmax)
                        vmax = comp[c].v;
                }
                break;
            case 0xda:
                if ((ncomp != 3) || (p[2] != 3) || (len < 12))
                    return;
                for (int i = 0; i < 3; i++)
                    for (int c = 0; c < 3; c++)
                        if (comp[c].id == p[3 + i * 2]) {
                            comp[c].td = (p[4 + i * 2] >> 4) & 3;
                            comp[c].ta = p[4 + i * 2] & 3;
                        }
                p += len;
                ok = 1;
                break;
            default:
                break;
        }
        if (ok)
            break;
        p += len;
    }
    if (!ok || (w < 8) || (h < 8) || (w > ZR_MAX_W) || (h > ZR_MAX_H))
        return;
    for (int c = 0; c < 3; c++)
        if (!z->huff[0][comp[c].td].valid || !z->huff[1][comp[c].ta].valid)
            return;

    mcux = (w + 8 * hmax - 1) / (8 * hmax);
    mcuy = (h + 8 * vmax - 1) / (8 * vmax);
    pw   = mcux * 8 * hmax;
    ph   = mcuy * 8 * vmax;
    for (int c = 0; c < 3; c++) {
        plane[c] = (uint8_t *) malloc((size_t) pw * ph);
        if (!plane[c]) {
            free(plane[0]);
            free(plane[1]);
            return;
        }
        memset(plane[c], 128, (size_t) pw * ph);
    }

    d.p      = p;
    d.end    = end;
    d.acc    = 0;
    d.n      = 0;
    d.marker = 0;
    for (int my = 0; (my < mcuy) && (d.p < d.end); my++)
        for (int mx = 0; mx < mcux; mx++) {
            if (ri && mcus && !(mcus % ri)) {
                /* to the restart marker */
                d.n      = 0;
                d.marker = 0;
                while ((d.p + 1 < d.end) && !((d.p[0] == 0xff) && (d.p[1] >= 0xd0) && (d.p[1] <= 0xd7)))
                    d.p++;
                if (d.p + 1 < d.end)
                    d.p += 2;
                comp[0].pred = comp[1].pred = comp[2].pred = 0;
            }
            for (int c = 0; c < 3; c++)
                for (int bv = 0; bv < comp[c].v; bv++)
                    for (int bh = 0; bh < comp[c].h; bh++) {
                        const zr_huff_t *dc = &z->huff[0][comp[c].td];
                        const zr_huff_t *ac = &z->huff[1][comp[c].ta];
                        const uint8_t   *q  = z->q[comp[c].tq];
                        float            f[64];
                        int              s;

                        memset(f, 0, sizeof(f));
                        s = zr_decode_sym(&d, dc) & 0x0f;
                        comp[c].pred += zr_extend(zr_get_bits(&d, s), s);
                        f[0] = (float) (comp[c].pred * q[0]);
                        for (int k = 1; k < 64; k++) {
                            const int rs = zr_decode_sym(&d, ac);
                            const int r  = rs >> 4;

                            s = rs & 0x0f;
                            if (!s) {
                                if (r != 15)
                                    break;
                                k += 15;
                                continue;
                            }
                            k += r;
                            if (k > 63)
                                break;
                            f[zr_zigzag[k]] = (float) (zr_extend(zr_get_bits(&d, s), s) * q[k]);
                        }
                        /* each component's own grid: its blocks side by side */
                        zr_idct(f,
                                plane[c] + (size_t) (my * comp[c].v + bv) * 8 * pw + (mx * comp[c].h + bh) * 8,
                                pw);
                    }
            mcus++;
        }

    /* to a field of 4:2:2 on the video bus, scaled up as the Scaling
       register says (3.4.3, 3.4.4: pixels and lines repeated) */
    {
        const int hs = ((z->ram[ZR_SR] & 3) == 3) ? 1 : (1 << (z->ram[ZR_SR] & 3));
        const int vs = (z->ram[ZR_SR] & 4) ? 2 : 1;
        const int ow = (w * hs) & ~1;
        const int oh = h * vs;
        uint8_t  *o  = (uint8_t *) realloc(z->out, (size_t) ow * oh * 2 + 4);

        if (o) {
            z->out = o;
            for (int y = 0; y < oh; y++) {
                const int      sy = y / vs;
                const uint8_t *py = plane[0] + (size_t) ((sy * comp[0].v) / vmax) * pw;
                const uint8_t *pu = plane[1] + (size_t) ((sy * comp[1].v) / vmax) * pw;
                const uint8_t *pv = plane[2] + (size_t) ((sy * comp[2].v) / vmax) * pw;
                uint8_t       *ol = o + (size_t) y * ow * 2;

                for (int x = 0; x < ow; x += 2) {
                    const int sx = x / hs;
                    const int s1 = (x + 1) / hs;

                    ol[x * 2]     = py[(sx * comp[0].h) / hmax];
                    ol[x * 2 + 1] = pu[(sx * comp[1].h) / hmax];
                    ol[x * 2 + 2] = py[(s1 * comp[0].h) / hmax];
                    ol[x * 2 + 3] = pv[(sx * comp[2].h) / hmax];
                }
            }
            z->out_w   = ow;
            z->out_h   = oh;
            z->out_new = 1;
        }
    }
    for (int c = 0; c < 3; c++)
        free(plane[c]);
    z->fields++;
    if ((z->fields <= 4) || !(z->fields & 63))
        zr_log(1, "ZR36060: field %u decompressed, %ix%i from %u bytes\n", z->fields, w, h, (unsigned) z->din_len);
}

static void
zr_code_in(zr36060_t *z, uint8_t b)
{
    if (z->reset || z->sleep || (z->ram[ZR_CMR] & CMR_COMP))
        return;
    /* the bytes before an SOI are a preamble (the last field's padding) */
    if (z->din_len == 0) {
        if (b != 0xff)
            return;
    } else if (z->din_len == 1) {
        if (b == 0xff)
            return;
        if (b != 0xd8) {
            z->din_len = 0;
            return;
        }
        z->isr    = 0;
        z->procnt = (z->procnt + 1) & 3;
    }
    if (z->din_len >= z->din_cap) {
        const size_t ncap = z->din_cap ? (z->din_cap * 2) : 65536;
        uint8_t     *nb;

        if (ncap > (8u << 20)) {
            z->din_len = 0;
            return;
        }
        nb = (uint8_t *) realloc(z->din, ncap);
        if (!nb)
            return;
        z->din     = nb;
        z->din_cap = ncap;
    }
    z->din[z->din_len++] = b;
    if ((z->din_len >= 4) && (b == 0xd9) && (z->din[z->din_len - 2] == 0xff)) {
        zr_decode(z);
        z->din_len = 0;
        z->isr |= ISR_EOI | ISR_END | ISR_EOAV;
        if (z->isr & z->ram[ZR_IMR] & 0x0f)
            z->wait_isr = 1;
    }
}

int
zr36060_decompressing(const zr36060_t *z)
{
    return !z->reset && !z->sleep && !(z->ram[ZR_CMR] & CMR_COMP);
}

const uint8_t *
zr36060_field_out(zr36060_t *z, int *width, int *lines)
{
    if (!z->out || !z->out_w)
        return NULL;
    z->out_new = 0;
    *width     = z->out_w;
    *lines     = z->out_h;
    return z->out;
}

uint32_t
zr36060_fields_done(const zr36060_t *z)
{
    return z->fields;
}

/* --- Host interface ------------------------------------------------------ */

uint8_t
zr36060_read(zr36060_t *z, int a)
{
    uint8_t ret = 0xff;

    if (z->reset || z->sleep)
        return 0xff;
    switch (a & 3) {
        case 0: /* the code FIFO */
            if (z->field_open && (z->code_pos < z->code_len)) {
                ret = z->code[z->code_pos++];
                if (z->code_pos >= z->code_len)
                    zr_field_end(z);
            }
            return ret;
        case 1:
        case 2:
            break; /* write-only */
        case 3:
            switch (z->haddr) {
                case ZR_LOAD:
                    ret = z->ram[ZR_LOAD] & 0x01; /* SyncRst; Load reads 0 */
                    break;
                case ZR_CFSR: {
                    /* Busy never (a load is done at once); CBUSY while the
                       FIFO is empty (compression) */
                    const int n = zr36060_code_avail(z);

                    ret = 0x00;
                    if (z->ram[ZR_CMR] & CMR_COMP) {
                        if (!n)
                            ret |= 0x04;
                        else
                            ret |= (n >= 192) ? 3 : (n >> 6);
                    }
                    break;
                }
                case ZR_ISR:
                    ret         = (uint8_t) ((z->procnt << 6) | (z->isr & 0x0f));
                    z->wait_isr = 0;
                    break;
                case ZR_DEVID:
                    ret = 0x33;
                    break;
                case ZR_REV:
                    ret = 0x01;
                    break;
                default:
                    ret = z->ram[z->haddr & 0x3ff];
                    break;
            }
            zr_log(2, "ZR36060: read %03X = %02X\n", z->haddr, ret);
            break;
    }
    return ret;
}

void
zr36060_write(zr36060_t *z, int a, uint8_t val)
{
    if (z->reset || z->sleep)
        return;
    switch (a & 3) {
        case 0:
            zr_code_in(z, val);
            break;
        case 1:
            z->haddr = (z->haddr & 0x0ff) | ((val & 3) << 8);
            break;
        case 2:
            z->haddr = (z->haddr & 0x300) | val;
            break;
        case 3:
            zr_log(2, "ZR36060: %03X = %02X\n", z->haddr, val);
            switch (z->haddr) {
                case ZR_CFSR:
                case ZR_ISR:
                case ZR_DEVID:
                case ZR_REV:
                    break; /* read-only */
                case ZR_LOAD:
                    z->ram[ZR_LOAD] = val & 0x01;
                    if (val & 0x80)
                        zr_load(z);
                    break;
                case ZR_CMR:
                    if ((z->ram[ZR_CMR] ^ val) & CMR_COMP) {
                        /* the other direction: what was under way is gone */
                        z->field_open = 0;
                        z->code_len = z->code_pos = 0;
                        z->din_len                = 0;
                    }
                    z->ram[ZR_CMR] = val;
                    break;
                default:
                    z->ram[z->haddr & 0x3ff] = val;
                    break;
            }
            break;
    }
}

void
zr36060_set_pins(zr36060_t *z, int reset_n, int sleep_n)
{
    const int rst = !reset_n;

    if (rst && !z->reset)
        zr_reset(z);
    z->reset = rst;
    z->sleep = !sleep_n;
}

void
zr36060_set_start(zr36060_t *z, int on)
{
    if (z->start != !!on)
        zr_log(1, "ZR36060: START %s\n", on ? "asserted" : "released");
    z->start = !!on;
}

zr36060_t *
zr36060_init(void)
{
    zr36060_t *z = (zr36060_t *) calloc(1, sizeof(zr36060_t));

    if (z)
        zr_reset(z);
    return z;
}

void
zr36060_close(zr36060_t *z)
{
    if (!z)
        return;
    free(z->code);
    free(z->din);
    free(z->out);
    free(z);
}
