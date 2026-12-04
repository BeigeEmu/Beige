/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BIOS identification: checksums and the LHA decoder.
 *
 *          The decoder follows Haruhiko Okumura's public-domain ar002
 *          (the -lh5- format LHA and Award BIOSes use).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "bios_id.h"

/* ---- CRC-32 (IEEE), CRC-16 (ARC, LHA's) --------------------------------- */

uint32_t
bid_crc32(const uint8_t *p, uint32_t n)
{
    static uint32_t table[256];
    static int      ready = 0;
    uint32_t        crc   = 0xffffffff;

    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? (0xedb88320 ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = 1;
    }

    for (uint32_t i = 0; i < n; i++)
        crc = table[(crc ^ p[i]) & 0xff] ^ (crc >> 8);

    return crc ^ 0xffffffff;
}

uint16_t
bid_crc16(const uint8_t *p, uint32_t n)
{
    uint16_t crc = 0;

    for (uint32_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++)
            crc = (crc & 1) ? ((crc >> 1) ^ 0xa001) : (crc >> 1);
    }

    return crc;
}

/* ---- SHA-1 -------------------------------------------------------------- */

#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void
sha1_block(uint32_t h[5], const uint8_t *b)
{
    uint32_t w[80];
    uint32_t a, bb, c, d, e;

    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t) b[i * 4] << 24) | ((uint32_t) b[i * 4 + 1] << 16) |
               ((uint32_t) b[i * 4 + 2] << 8) | b[i * 4 + 3];
    for (int i = 16; i < 80; i++)
        w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    a = h[0]; bb = h[1]; c = h[2]; d = h[3]; e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) {
            f = (bb & c) | (~bb & d);
            k = 0x5a827999;
        } else if (i < 40) {
            f = bb ^ c ^ d;
            k = 0x6ed9eba1;
        } else if (i < 60) {
            f = (bb & c) | (bb & d) | (c & d);
            k = 0x8f1bbcdc;
        } else {
            f = bb ^ c ^ d;
            k = 0xca62c1d6;
        }
        uint32_t t = ROL(a, 5) + f + e + k + w[i];
        e  = d;
        d  = c;
        c  = ROL(bb, 30);
        bb = a;
        a  = t;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e;
}

void
bid_sha1(const uint8_t *p, uint32_t n, uint8_t out[20])
{
    uint32_t h[5] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 };
    uint8_t  last[128];
    uint32_t full = n & ~63u;
    uint32_t rest = n - full;
    uint64_t bits = (uint64_t) n * 8;
    uint32_t tail;

    for (uint32_t i = 0; i < full; i += 64)
        sha1_block(h, p + i);

    memset(last, 0, sizeof(last));
    memcpy(last, p + full, rest);
    last[rest] = 0x80;
    tail       = (rest < 56) ? 64 : 128;
    for (int i = 0; i < 8; i++)
        last[tail - 1 - i] = (uint8_t) (bits >> (i * 8));
    sha1_block(h, last);
    if (tail == 128)
        sha1_block(h, last + 64);

    for (int i = 0; i < 5; i++) {
        out[i * 4]     = (uint8_t) (h[i] >> 24);
        out[i * 4 + 1] = (uint8_t) (h[i] >> 16);
        out[i * 4 + 2] = (uint8_t) (h[i] >> 8);
        out[i * 4 + 3] = (uint8_t) h[i];
    }
}

/* ---- LHA -lh4- .. -lh7- decoder ----------------------------------------- */

#define NC       (255 + 256 + 2 - 3) /* 510 */
#define NT       19
#define TBIT     5
#define CBIT     9
#define NPMAX    18                   /* -lh7-: dicbit 16 + 2 */
#define NPT      (NT > NPMAX ? NT : NPMAX)

typedef struct lh_t {
    const uint8_t *in;
    uint32_t       in_len;
    uint32_t       in_pos;
    unsigned       bitbuf;
    unsigned       subbitbuf;
    int            bitcount;
    int            np;
    int            pbit;
    unsigned       blocksize;
    int            error;

    uint16_t left[2 * NC - 1];
    uint16_t right[2 * NC - 1];
    uint8_t  c_len[NC];
    uint8_t  pt_len[NPT];
    uint16_t c_table[4096];
    uint16_t pt_table[256];
} lh_t;

static void
fillbuf(lh_t *s, int n)
{
    s->bitbuf = (s->bitbuf << n) & 0xffff;
    while (n > s->bitcount) {
        n -= s->bitcount;
        s->bitbuf |= (s->subbitbuf << n) & 0xffff;
        s->subbitbuf = (s->in_pos < s->in_len) ? s->in[s->in_pos++] : 0;
        s->bitcount  = 8;
    }
    s->bitcount -= n;
    s->bitbuf |= s->subbitbuf >> s->bitcount;
    s->subbitbuf &= (1u << s->bitcount) - 1;
}

static unsigned
getbits(lh_t *s, int n)
{
    unsigned x;

    if (n == 0)
        return 0;
    x = s->bitbuf >> (16 - n);
    fillbuf(s, n);
    return x;
}

static int
make_table(lh_t *s, int nchar, const uint8_t *bitlen, int tablebits, uint16_t *table)
{
    unsigned count[17], weight[17], start[18];
    unsigned avail, mask, jutbits, i, k;

    for (i = 1; i <= 16; i++)
        count[i] = 0;
    for (i = 0; i < (unsigned) nchar; i++) {
        if (bitlen[i] > 16)
            return -1;
        count[bitlen[i]]++;
    }

    start[1] = 0;
    for (i = 1; i <= 16; i++)
        start[i + 1] = start[i] + (count[i] << (16 - i));
    if (start[17] != 0x10000)
        return -1;

    jutbits = 16 - tablebits;
    for (i = 1; i <= (unsigned) tablebits; i++) {
        start[i] >>= jutbits;
        weight[i] = 1u << (tablebits - i);
    }
    for (; i <= 16; i++)
        weight[i] = 1u << (16 - i);

    i = start[tablebits + 1] >> jutbits;
    k = 1u << tablebits;
    while (i < k)
        table[i++] = 0;

    avail = nchar;
    mask  = 1u << (15 - tablebits);
    for (int ch = 0; ch < nchar; ch++) {
        unsigned len = bitlen[ch];
        unsigned nextcode;

        if (len == 0)
            continue;
        nextcode = start[len] + weight[len];
        if (len <= (unsigned) tablebits) {
            if (nextcode > (1u << tablebits))
                return -1;
            for (i = start[len]; i < nextcode; i++)
                table[i] = ch;
        } else {
            uint16_t *p;

            k = start[len];
            p = &table[k >> jutbits];
            i = len - tablebits;
            while (i != 0) {
                if (*p == 0) {
                    if (avail >= 2 * NC - 1)
                        return -1;
                    s->right[avail] = s->left[avail] = 0;
                    *p = avail++;
                }
                p = (k & mask) ? &s->right[*p] : &s->left[*p];
                k <<= 1;
                i--;
            }
            *p = ch;
        }
        start[len] = nextcode;
    }

    return 0;
}

static void
read_pt_len(lh_t *s, int nn, int nbit, int i_special)
{
    int i, c, n = getbits(s, nbit);

    if (n == 0) {
        c = getbits(s, nbit);
        for (i = 0; i < nn; i++)
            s->pt_len[i] = 0;
        for (i = 0; i < 256; i++)
            s->pt_table[i] = c;
        return;
    }

    if (n > nn) {
        s->error = 1;
        return;
    }
    i = 0;
    while (i < n) {
        c = s->bitbuf >> 13;
        if (c == 7) {
            unsigned mask = 1u << 12;
            while ((mask & s->bitbuf) && (c < 16)) {
                mask >>= 1;
                c++;
            }
        }
        fillbuf(s, (c < 7) ? 3 : c - 3);
        s->pt_len[i++] = c;
        if (i == i_special) {
            c = getbits(s, 2);
            while ((--c >= 0) && (i < nn))
                s->pt_len[i++] = 0;
        }
    }
    while (i < nn)
        s->pt_len[i++] = 0;
    if (make_table(s, nn, s->pt_len, 8, s->pt_table))
        s->error = 1;
}

static void
read_c_len(lh_t *s)
{
    int i, c, n = getbits(s, CBIT);

    if (n == 0) {
        c = getbits(s, CBIT);
        for (i = 0; i < NC; i++)
            s->c_len[i] = 0;
        for (i = 0; i < 4096; i++)
            s->c_table[i] = c;
        return;
    }

    if (n > NC) {
        s->error = 1;
        return;
    }
    i = 0;
    while (i < n) {
        c = s->pt_table[s->bitbuf >> 8];
        if (c >= NT) {
            unsigned mask = 1u << 7;
            int      guard = 0;
            do {
                c = (s->bitbuf & mask) ? s->right[c] : s->left[c];
                mask >>= 1;
            } while ((c >= NT) && (++guard < 16));
            if (c >= NT) {
                s->error = 1;
                return;
            }
        }
        fillbuf(s, s->pt_len[c]);
        if (c <= 2) {
            if (c == 0)
                c = 1;
            else if (c == 1)
                c = getbits(s, 4) + 3;
            else
                c = getbits(s, CBIT) + 20;
            while ((--c >= 0) && (i < NC))
                s->c_len[i++] = 0;
        } else
            s->c_len[i++] = c - 2;
    }
    while (i < NC)
        s->c_len[i++] = 0;
    if (make_table(s, NC, s->c_len, 12, s->c_table))
        s->error = 1;
}

static unsigned
decode_c(lh_t *s)
{
    unsigned j;

    if (s->blocksize == 0) {
        s->blocksize = getbits(s, 16);
        read_pt_len(s, NT, TBIT, 3);
        if (!s->error)
            read_c_len(s);
        if (!s->error)
            read_pt_len(s, s->np, s->pbit, -1);
        if (s->error)
            return 0;
    }
    s->blocksize--;

    j = s->c_table[s->bitbuf >> 4];
    if (j >= NC) {
        unsigned mask  = 1u << 3;
        int      guard = 0;
        do {
            j = (s->bitbuf & mask) ? s->right[j] : s->left[j];
            mask >>= 1;
        } while ((j >= NC) && (++guard < 16));
        if (j >= NC) {
            s->error = 1;
            return 0;
        }
    }
    fillbuf(s, s->c_len[j]);

    return j;
}

static unsigned
decode_p(lh_t *s)
{
    unsigned j = s->pt_table[s->bitbuf >> 8];

    if (j >= (unsigned) s->np) {
        unsigned mask  = 1u << 7;
        int      guard = 0;
        do {
            j = (s->bitbuf & mask) ? s->right[j] : s->left[j];
            mask >>= 1;
        } while ((j >= (unsigned) s->np) && (++guard < 16));
        if (j >= (unsigned) s->np) {
            s->error = 1;
            return 0;
        }
    }
    fillbuf(s, s->pt_len[j]);
    if (j != 0)
        j = (1u << (j - 1)) + getbits(s, j - 1);

    return j;
}

int
bid_lh_decode(const char *method, const uint8_t *in, uint32_t in_len, uint8_t *out, uint32_t out_len)
{
    lh_t    *s;
    int      dicbit;
    uint32_t o = 0;

    if (!strncmp(method, "-lh0-", 5) || !strncmp(method, "-lz4-", 5)) {
        if (in_len < out_len)
            return -1;
        memcpy(out, in, out_len);
        return 0;
    }

    switch (method[3]) {
        case '4': dicbit = 12; break;
        case '5': dicbit = 13; break;
        case '6': dicbit = 15; break;
        case '7': dicbit = 16; break;
        default:  return -1;
    }

    s = (lh_t *) calloc(1, sizeof(lh_t));
    if (s == NULL)
        return -1;
    s->in     = in;
    s->in_len = in_len;
    s->np     = dicbit + 1;
    s->pbit   = (dicbit <= 13) ? 4 : 5;
    fillbuf(s, 16);

    while ((o < out_len) && !s->error) {
        unsigned c = decode_c(s);

        if (s->error)
            break;
        if (c <= 255)
            out[o++] = (uint8_t) c;
        else {
            unsigned len  = c - (256 - 3);
            unsigned dist = decode_p(s) + 1;

            if (s->error || (dist > o)) {
                s->error = 1;
                break;
            }
            while (len-- && (o < out_len)) {
                out[o] = out[o - dist];
                o++;
            }
        }
        if (s->in_pos > in_len + 4)
            s->error = 1;
    }

    int ret = s->error ? -1 : 0;
    free(s);
    return ret;
}
