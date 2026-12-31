/*
 * Beige    S3 Savage2000: motion compensation for MPEG-2 video.
 *
 *          The processor decodes the bit stream and does the inverse DCT; the chip fetches the blocks
 *          that moved from earlier pictures, averages them and adds what is left. Included by
 *          vid_s3_savage.c. Worked out from S3's drivers and from what a DVD player sent; the pictures
 *          were compared with another decoder's.
 *
 *          A picture has three planes, each of 16x16-pixel tiles of 256 bytes, a row of tiles after
 *          the other: Y, Cr, Cb. The registers, by the BCI's numbers, addresses in 4 KB pages:
 *            2240h        forward reference: Y 15:0, Cr 31:16
 *            2241h        its Cb 15:0; backward reference: Y 31:16
 *            2242h        its Cr 15:0, Cb 31:16
 *            2243h        the picture made: Y 15:0, Cr 31:16
 *            2244h        its Cb 11:0; 19:14 macroblocks a row; 28:27 1 I, 2 P, 3 B; 30:29 3 a frame,
 *                         1 its top field, 2 its bottom field; 31 the frame's second field
 *            2245h        the blocks (5:0 as in 224Ah) whose data are halved
 *            2246h-2249h  vectors, two forward and two backward: x 12:0, y 25:16 in half pixels,
 *                         28 the reference's bottom field
 *            224Ah        a macroblock, which starts it: 5:0 the blocks with data (Y0 first, Cb, Cr);
 *                         6 field DCT; 7 forward, 8 backward, neither intra; 10:9 MPEG-2's motion type;
 *                         16:11 y, 22:17 x; 27-24 vectors 2246h-2249h and 28 2245h are used
 *            1281h        address of the data, bit 0: in system memory
 *            1280h        bit 1 without bit 0: a new run of data, 64 bytes a block: pixels in an intra
 *                         macroblock, signed differences in the others
 */

/* A plane of a picture. */
typedef struct {
    uint32_t base;
    uint32_t row; /* bytes of a row of tiles */
    int      w;
    int      h; /* 0: not known */
} savage2000_plane_t;

static inline uint32_t
savage2000_mc_addr(uint32_t base, uint32_t row, uint32_t x, uint32_t y)
{
    return base + (y >> 4) * row + ((x >> 4) << 8) + ((y & 15) << 4) + (x & 15);
}

/* The planes at pages y, cr and cb. How the chip stops at the bottom of a picture is not known: here the
   last line repeats, and the height comes from the Cr plane, which S3's drivers put right after Y. */
static void
savage2000_mc_planes(savage_t *dev, savage2000_plane_t *p, uint32_t y, uint32_t cr, uint32_t cb)
{
    int      mbs  = (S2K3D(0x2244) >> 14) & 0x3f;
    uint32_t size = (cr > y) ? ((cr - y) << 12) : 0;

    p[0].base = y << 12;
    p[0].row  = (uint32_t) mbs << 8;
    p[0].w    = mbs << 4;
    p[0].h    = mbs ? (int) (size / p[0].row) << 4 : 0;
    p[1].base = cb << 12;
    p[2].base = cr << 12;
    for (int i = 1; i < 3; i++) {
        p[i].row = (uint32_t) ((mbs + 1) >> 1) << 8;
        p[i].w   = mbs << 3;
        p[i].h   = p[0].h >> 1;
    }
}

/* w x h pixels of a plane at x, y, moved by a vector; lines of field <field>, or (-1) of the frame. */
static void
savage2000_mc_fetch(savage_t *dev, const savage2000_plane_t *p, int x, int y, int w, int h, int mx, int my, int field, uint8_t *out,
                    int pitch)
{
    const uint8_t *vram = dev->svga.vram;
    uint8_t        b[17][17];
    int            hx    = mx & 1;
    int            hy    = my & 1;
    int            lines = (field >= 0) ? (p->h >> 1) : p->h;

    x += mx >> 1;
    y += my >> 1;
    for (int j = 0; j < h + hy; j++) {
        int l = y + j;

        if (lines && (l >= lines))
            l = lines - 1;
        l = MAX(l, 0);
        if (field >= 0)
            l = (l << 1) + field;
        if ((x >= 0) && ((x + w + hx) <= p->w)) {
            int n = MIN(w + hx, 16 - (x & 15)); /* up to the next tile */

            memcpy(b[j], &vram[savage2000_mc_addr(p->base, p->row, x, l) & dev->svga.vram_mask], n);
            if (n < (w + hx))
                memcpy(&b[j][n], &vram[savage2000_mc_addr(p->base, p->row, x + n, l) & dev->svga.vram_mask], w + hx - n);
        } else {
            for (int i = 0; i < w + hx; i++) {
                int c = MAX(MIN(x + i, p->w - 1), 0);

                b[j][i] = vram[savage2000_mc_addr(p->base, p->row, c, l) & dev->svga.vram_mask];
            }
        }
    }

    for (int j = 0; j < h; j++) {
        uint8_t       *o  = out + j * pitch;
        const uint8_t *r0 = b[j];
        const uint8_t *r1 = b[j + hy];

        if (hx && hy) {
            for (int i = 0; i < w; i++)
                o[i] = (r0[i] + r0[i + 1] + r1[i] + r1[i + 1] + 2) >> 2;
        } else if (hx || hy) {
            for (int i = 0; i < w; i++)
                o[i] = (r0[i] + r1[i + hx] + 1) >> 1;
        } else
            memcpy(o, r0, w);
    }
}

/*
 * Dual prime: each field of the macroblock is the average of two predictions, from the reference's field of the same
 * parity with the first vector and from the other field with a vector of its own: the second one, or in a frame the
 * second for the top field and the third for the bottom one.
 */
static void
savage2000_mc_dual(savage_t *dev, const savage2000_plane_t *ref, const savage2000_plane_t *first, const uint32_t *v, int k, int s, int mbx,
                   int mby, int field, int second, uint8_t *pred)
{
    int frame = (field < 0);

    for (int f = frame ? 0 : field; f <= (frame ? 1 : field); f++) {
        uint8_t two[2][256];

        for (int i = 0; i < 2; i++) {
            uint32_t w  = v[i ? (frame ? (1 + f) : 1) : 0];
            int      mx = (int32_t) (w << 19) >> 19;
            int      my = (int32_t) (w << 6) >> 22;

            savage2000_mc_fetch(dev, (i && second) ? first : ref, mbx * s, frame ? (mby * (s >> 1)) : (mby * s), s, s >> frame,
                                k ? (mx / 2) : mx, k ? (my / 2) : my, f ^ i, two[i], 16);
        }
        for (int j = 0; j < (s >> frame); j++) {
            uint8_t *o = pred + (frame ? ((j * 2 + f) * 16) : (j * 16));

            for (int i = 0; i < s; i++)
                o[i] = (two[0][j * 16 + i] + two[1][j * 16 + i] + 1) >> 1;
        }
    }
}

/* A new run of data. */
static void
savage2000_mc_data(savage_t *dev)
{
    dev->s2k_mc_data = S2K3D(0x1281) & ~0xf;
    dev->s2k_mc_sys  = S2K3D(0x1281) & 1;
}

static void
savage2000_mc_macroblock(savage_t *dev, uint32_t cmd)
{
    uint32_t           hdr    = S2K3D(0x2244);
    int                type   = (cmd >> 9) & 3;
    int                fields = ((hdr >> 29) & 3) ^ 3; /* 0 a frame, else a field picture */
    int                field  = (fields == 1);         /* its field: 1 the bottom one */
    int                mbx    = (cmd >> 17) & 0x3f;
    int                mby    = (cmd >> 11) & 0x3f;
    int                intra  = !(cmd & 0x180);
    uint32_t           half   = (cmd & 0x10000000) ? S2K3D(0x2245) : 0;
    int                second = fields && (hdr & 0x80000000) && (((hdr >> 27) & 3) == 2); /* a P picture's second field */
    int                dirs   = 0;
    savage2000_plane_t dst[3];
    uint8_t            mb[3][256]; /* 16 bytes a line */
    uint8_t            data[6 * 64];
    int                size = 0;

    if (fields == 3)
        fields = 0;
    if ((dev->gpu && savage_gpu_pending(dev->gpu)) || savage4_rt_pending(dev))
        savage_gpu_sync(dev);

    savage2000_mc_planes(dev, dst, S2K3D(0x2243) & 0xffff, S2K3D(0x2243) >> 16, hdr & 0xfff);
    if (mbx >= (int) ((hdr >> 14) & 0x3f))
        return;

    if (intra)
        memset(mb, 0, sizeof(mb));
    for (int d = 0; d < 2; d++) {
        savage2000_plane_t ref[3];
        uint8_t            pred[256];
        uint32_t           v[3];

        if (!(cmd & (0x80 << d)))
            continue;
        if (d)
            savage2000_mc_planes(dev, ref, S2K3D(0x2241) >> 16, S2K3D(0x2242) & 0xffff, S2K3D(0x2242) >> 16);
        else
            savage2000_mc_planes(dev, ref, S2K3D(0x2240) & 0xffff, S2K3D(0x2240) >> 16, S2K3D(0x2241) & 0xffff);
        for (int i = 0; i < 2; i++)
            v[i] = (cmd & (0x08000000 >> (d * 2 + i))) ? S2K3D(0x2246 + d * 2 + i) : 0;
        v[2] = (cmd & 0x02000000) ? S2K3D(0x2248) : 0;

        for (int k = 0; k < 3; k++) {
            int s     = k ? 8 : 16;
            int parts = fields ? (type == 2) : (type == 1); /* 16x8 pixels, or a frame's two fields */

            if (type == 3) {
                savage2000_mc_dual(dev, &ref[k], &dst[k], v, k, s, mbx, mby, fields ? field : -1, second, pred);
                parts = -1;
            }
            for (int i = 0; i <= parts; i++) {
                const savage2000_plane_t *r  = &ref[k];
                int                       mx = (int32_t) (v[i] << 19) >> 19;
                int                       my = (int32_t) (v[i] << 6) >> 22;
                int                       f  = (v[i] >> 28) & 1;

                if (k) {
                    mx /= 2;
                    my /= 2;
                }
                /* A frame's second field moves from its first one, when that is the field asked for. */
                if (second && (f != field))
                    r = &dst[k];
                if (fields)
                    savage2000_mc_fetch(dev, r, mbx * s, mby * s + i * (s >> 1), s, s >> parts, mx, my, f, pred + i * (s >> 1) * 16,
                                        16);
                else if (parts)
                    savage2000_mc_fetch(dev, r, mbx * s, mby * (s >> 1), s, s >> 1, mx, my, f, pred + i * 16, 32);
                else
                    savage2000_mc_fetch(dev, r, mbx * s, mby * s, s, s, mx, my, -1, pred, 16);
            }
            for (int j = 0; j < s; j++) {
                for (int i = j * 16; i < j * 16 + s; i++)
                    mb[k][i] = dirs ? ((mb[k][i] + pred[i] + 1) >> 1) : pred[i];
            }
        }
        dirs++;
    }

    for (int b = 0; b < 6; b++)
        size += (cmd & (0x20 >> b)) ? 64 : 0;
    if (size) {
        if (dev->s2k_mc_sys)
            savage2000_pool_bus(dev->s2k_mc_data, size, data, NULL);
        else {
            for (int i = 0; i < size; i++)
                data[i] = dev->svga.vram[(dev->s2k_mc_data + i) & dev->svga.vram_mask];
        }
        dev->s2k_mc_data += size;
    }
    size = 0;
    for (int b = 0; b < 6; b++) {
        int      k    = (b < 4) ? 0 : (b - 3);
        int      step = 16;
        int      at   = 0;
        uint32_t bit  = 0x20 >> b;

        if (!(cmd & bit))
            continue;
        if (b < 4) {
            at = (b & 1) << 3;
            if (cmd & 0x40) { /* field DCT: every other line */
                step = 32;
                at += (b >> 1) << 4;
            } else
                at += (b >> 1) << 7;
        }
        for (int j = 0; j < 8; j++) {
            uint8_t *o = &mb[k][at + j * step];

            for (int i = 0; i < 8; i++) {
                int e = intra ? data[size] : (int8_t) data[size];

                o[i] = savage_clamp255(o[i] + ((half & bit) ? (e * 2) : e));
                size++;
            }
        }
    }

    for (int k = 0; k < 3; k++) {
        int s = k ? 8 : 16;

        for (int j = 0; j < s; j++) {
            int      l = fields ? (((mby * s + j) << 1) + field) : (mby * s + j);
            uint32_t a = savage2000_mc_addr(dst[k].base, dst[k].row, mbx * s, l) & dev->svga.vram_mask;

            memcpy(&dev->svga.vram[a], &mb[k][j * 16], s);
            dev->svga.changedvram[a >> 12] = dev->svga.monitor->mon_changeframecount;
        }
    }
}
