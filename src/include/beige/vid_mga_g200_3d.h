/*
 * Beige    The Matrox G200's 3D pixels, and a stand-in for its WARP triangle setup.
 *
 *          The G200's WARP engine runs a program the driver loads, which turns three vertices
 *          into trapezoids for the drawing engine. No program is run here: every one seen
 *          takes the same vertex (X, Y, Z, 1/W, ARGB, specular with fog on top, U, V) and does
 *          the same work, so g200_3d_triangle() does that work itself. g200_3d_span() draws
 *          the pixels, both of those triangles and of the trapezoids programmed by register.
 */
#ifndef VIDEO_MGA_G200_3D_H
#define VIDEO_MGA_G200_3D_H

#define G200_3D_LINE       64   /* bytes in a line of the system memory texture cache */
#define G200_3D_LINES      1024 /* lines in it */

/* One vertex as the WARP programs take it. */
typedef struct {
    float    x, y, z, rhw;
    uint32_t color;    /* A:R:G:B */
    uint32_t specular; /* fog:R:G:B */
    float    u, v;
} g200_3d_vertex_t;

/* A row of pixels: values at x0, and their steps for each pixel to the right. */
typedef struct {
    int      x0, x1; /* first pixel, and the one after the last */
    int      y;      /* for the patterns (dithering, screen door) */
    uint32_t lin;    /* pixel address of the row's x = 0 */
    int64_t  z, dz;  /* 24 bits of fraction */
    /* red, green, blue, alpha, fog, specular red, green and blue: 15 bits of fraction */
    int32_t  c[8], dc[8];
    /* U and V over W in texels, 1/W; their steps for x and for y */
    double   st[3], dx[3], dy[3];
} g200_3d_span_t;

typedef struct {
    /* the frame buffer */
    uint8_t *vram, *changed;
    uint32_t vram_mask;
    uint8_t  changed_val;

    /* the registers a 3D primitive uses, as written */
    uint32_t dwgctl, maccess, plnwt, fcol, fogcol, alphactrl;
    uint32_t texorg[5], texctl, texctl2, textrans, textranshigh, texfilter, texbordercol;
    int      dither; /* DITHER_* of vid_mga.c */

    /* the surface: pixel address of (0, 0), pixels a row, bytes from pixel address 0 to its Z */
    uint32_t org, pitch, zorg;
    uint32_t ytop, ybot; /* pixel addresses */
    int      cxleft, cxright;

    /* the texture's size: log2, and the last texel */
    int log2_w, log2_h, mask_w, mask_h;

    /* triangle setup: a pixel is drawn when its sample is inside, or on a left or top edge */
    double zscale; /* what a Z of 1.0 is */
    float  sample; /* where in a pixel its sample is, from its whole coordinate: 0 to below 1 */
    int    cull;   /* 0: none, 1: triangles that turn clockwise on the screen, -1: the others */

    const int8_t (*dither5)[2][2];
    const int8_t (*dither6)[2][2];
    const uint8_t *trans;       /* the screen door's 4 x 4 */
    const uint8_t *lut;         /* 256 x R, G, B */
    void (*read)(uint32_t addr, uint8_t *data, uint32_t len); /* system memory */

    /* made by g200_3d_begin() */
    int      ready, bpp, zbytes, tex, fmt, tex_pitch, maps;
    int      bilinear_mag, need_lod, key_color, key_alpha, color_ops;
    float    fthres;

    uint32_t line_tag[G200_3D_LINES]; /* address + 1; 0: empty */
    uint8_t  line[G200_3D_LINES][G200_3D_LINE];
} g200_3d_t;

/* The registers are filled in: works out what the pixels need. 0: nothing can be drawn. */
extern int g200_3d_begin(g200_3d_t *g);

/* Forget the textures read from system memory: the guest may have changed them. */
extern void g200_3d_flush(g200_3d_t *g);

extern void g200_3d_span(g200_3d_t *g, const g200_3d_span_t *s);

/* Returns how many rows it drew. */
extern int g200_3d_triangle(g200_3d_t *g, const g200_3d_vertex_t v[3]);

#endif /*VIDEO_MGA_G200_3D_H*/
