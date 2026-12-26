/* ddyv12: shows a planar YUV (YV12 or I420) DirectDraw overlay with a known
   pattern, for checking an emulated overlay's colours and chroma placement.
   Open Watcom C, Win32 GUI (build.sh). Runs on Windows 95/98 with DirectDraw.

   Arguments, in any order (all optional):
     fcc=YV12|I420|YUY2|UYVY   the overlay surface's FourCC (default YV12)
     x=N y=N                    top left of the overlay on the screen (default 100,100)
     scale=N                    destination size = 320x240 times N (default 1)
     secs=N                     how long it stays up (default 20)
     nokey                      no destination colour key (default: a magenta hole
                                is filled on the primary and DDOVER_KEYDESTOVERRIDE used)
     key=dest                   the magenta hole, keyed with DDOVER_KEYDEST (the key set
                                on the primary with SetColorKey(DDCKEY_DESTOVERLAY))

     key=src                    keyed on the video itself: DDOVER_KEYSRCOVERRIDE, the key the
                                green bar's YUV value as Y<<16 | U<<8 | V (4:2:2 only), over
                                a magenta fill, which shows where the green bar was
     key=range                  the same with a low and a high key, 16 either side of it

   Pattern, 320x240 source:
     rows   0-119  eight 75% colour bars, 40 pixels each: white, yellow, cyan, green,
                   magenta, red, blue, black (BT.601 YUV values)
     rows 120-179  Y = 126, chroma row c (luma rows 2c, 2c+1) cycles red, green, blue:
                   2-line horizontal colour stripes starting on an even line
     rows 180-239  Y = 126, chroma column c (luma columns 2c, 2c+1) cycles red, green,
                   blue: 2-pixel vertical colour stripes starting on an even column
   What it did (caps, FourCC codes, the surface's pitch and offset from the primary,
   UpdateOverlay's result) is written as text on the desktop at 8,400.
   Expected colours: BT.601, Y 16-235 (the R, G, B of each band follow from the YUV
   values above). Oak's GM6431 OAKDD32 (Warp 5) offers YV12 only when its overlay
   width limit is above 400 (not at 1024x768x16), and takes the destination key from
   the primary's DDCKEY_DESTOVERLAY even with DDOVER_KEYDESTOVERRIDE: use key=dest.
   It offers source keys on chips above 112h only (not the 64111). */
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <ddraw.h>

static const BYTE bars[8][3] = { { 180, 128, 128 }, { 162, 44, 142 }, { 131, 156, 44 }, { 112, 72, 58 },
                                 { 84, 184, 198 },  { 65, 100, 212 }, { 35, 212, 114 }, { 16, 128, 128 } };
static const BYTE rgbc[3][2]  = { { 90, 240 }, { 54, 34 }, { 240, 110 } }; /* U, V: red, green, blue */

static char out[4096];
static int  outn;

static void
say(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    outn += _vbprintf(out + outn, sizeof(out) - outn, fmt, ap);
    va_end(ap);
    if (outn < (int) sizeof(out) - 2) {
        out[outn++] = '\n';
        out[outn]   = 0;
    }
}

static void
show(void)
{
    HDC  dc = GetDC(NULL);
    RECT r;

    SetRect(&r, 0, 0, 1024, 768);
    r.left = 8;
    r.top  = 400;
    SetBkColor(dc, RGB(255, 255, 255));
    SetTextColor(dc, RGB(0, 0, 0));
    DrawText(dc, out, -1, &r, DT_LEFT | DT_NOCLIP);
    ReleaseDC(NULL, dc);
}

static DWORD
pcol(DDPIXELFORMAT *pf, int r, int g, int b)
{
    DWORD v = 0, m;
    int   s;

    for (m = pf->dwRBitMask, s = 0; m && !(m & 1); m >>= 1, s++)
        ;
    v |= ((DWORD) (r * m / 255)) << s;
    for (m = pf->dwGBitMask, s = 0; m && !(m & 1); m >>= 1, s++)
        ;
    v |= ((DWORD) (g * m / 255)) << s;
    for (m = pf->dwBBitMask, s = 0; m && !(m & 1); m >>= 1, s++)
        ;
    v |= ((DWORD) (b * m / 255)) << s;
    return v;
}

static void
fill_pattern(DDSURFACEDESC *d, DWORD fcc)
{
    BYTE *base = (BYTE *) d->lpSurface;
    long  p    = d->lPitch;
    int   x, y;

    if ((fcc == MAKEFOURCC('Y', 'V', '1', '2')) || (fcc == MAKEFOURCC('I', '4', '2', '0'))) {
        /* Y plane, then (YV12) V, U or (I420) U, V, each at half the pitch */
        BYTE *yp = base;
        BYTE *c1 = base + p * 240;
        BYTE *c2 = c1 + (p / 2) * 120;
        BYTE *up = (fcc == MAKEFOURCC('Y', 'V', '1', '2')) ? c2 : c1;
        BYTE *vp = (fcc == MAKEFOURCC('Y', 'V', '1', '2')) ? c1 : c2;

        for (y = 0; y < 240; y++)
            for (x = 0; x < 320; x++)
                yp[y * p + x] = (y < 120) ? bars[x / 40][0] : 126;
        for (y = 0; y < 120; y++)
            for (x = 0; x < 160; x++) {
                const BYTE *c;

                if (y < 60)
                    c = &bars[(x * 2) / 40][1];
                else if (y < 90)
                    c = rgbc[y % 3];
                else
                    c = rgbc[x % 3];
                up[y * (p / 2) + x] = c[0];
                vp[y * (p / 2) + x] = c[1];
            }
    } else {
        int uyvy = (fcc == MAKEFOURCC('U', 'Y', 'V', 'Y'));

        for (y = 0; y < 240; y++)
            for (x = 0; x < 320; x += 2) {
                BYTE        yy = (y < 120) ? bars[x / 40][0] : 126;
                const BYTE *c  = (y < 120) ? &bars[x / 40][1] : ((y < 180) ? rgbc[(y / 2) % 3] : rgbc[(x / 2) % 3]);
                BYTE       *q  = base + y * p + x * 2;

                if (uyvy) {
                    q[0] = c[0]; q[1] = yy; q[2] = c[1]; q[3] = yy;
                } else {
                    q[0] = yy; q[1] = c[0]; q[2] = yy; q[3] = c[1];
                }
            }
    }
}

int PASCAL
WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show_cmd)
{
    LPDIRECTDRAW        dd   = NULL;
    LPDIRECTDRAWSURFACE prim = NULL, ovl = NULL;
    DDSURFACEDESC       d, pd;
    DDCAPS              hal, hel;
    DDOVERLAYFX         ofx;
    DDBLTFX             bfx;
    RECT                dr;
    DWORD               fcc   = MAKEFOURCC('Y', 'V', '1', '2');
    DWORD               codes[64], n = 64, i;
    int                 ox = 100, oy = 100, scale = 1, secs = 20, key = 1;
    char               *a;
    HRESULT             hr;

    (void) hi; (void) hp; (void) show_cmd;
    for (a = strtok(cmd, " "); a; a = strtok(NULL, " ")) {
        if (!strnicmp(a, "fcc=", 4) && (strlen(a) == 8))
            fcc = MAKEFOURCC(toupper(a[4]), toupper(a[5]), a[6], a[7]);
        else if (!strnicmp(a, "x=", 2))
            ox = atoi(a + 2);
        else if (!strnicmp(a, "y=", 2))
            oy = atoi(a + 2);
        else if (!strnicmp(a, "scale=", 6))
            scale = atoi(a + 6);
        else if (!strnicmp(a, "secs=", 5))
            secs = atoi(a + 5);
        else if (!stricmp(a, "nokey"))
            key = 0;
        else if (!stricmp(a, "key=dest"))
            key = 2;
        else if (!stricmp(a, "key=src"))
            key = 3;
        else if (!stricmp(a, "key=range"))
            key = 4;
    }
    if (scale < 1)
        scale = 1;

    if (DirectDrawCreate(NULL, &dd, NULL) != DD_OK) {
        say("DirectDrawCreate failed");
        goto end;
    }
    IDirectDraw_SetCooperativeLevel(dd, NULL, DDSCL_NORMAL);
    memset(&hal, 0, sizeof(hal));
    hal.dwSize = sizeof(hal);
    memset(&hel, 0, sizeof(hel));
    hel.dwSize = sizeof(hel);
    IDirectDraw_GetCaps(dd, &hal, &hel);
    say("caps %08lx ckey %08lx fx %08lx, overlays %lu", hal.dwCaps, hal.dwCKeyCaps, hal.dwFXCaps, hal.dwMaxVisibleOverlays);
    if (IDirectDraw_GetFourCCCodes(dd, &n, codes) == DD_OK) {
        char s[300];
        int  k = 0;

        for (i = 0; (i < n) && (i < 40); i++)
            k += sprintf(s + k, "%.4s ", (char *) &codes[i]);
        s[k] = 0;
        say("FourCC: %s", n ? s : "(none)");
    }

    memset(&pd, 0, sizeof(pd));
    pd.dwSize         = sizeof(pd);
    pd.dwFlags        = DDSD_CAPS;
    pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    if (IDirectDraw_CreateSurface(dd, &pd, &prim, NULL) != DD_OK) {
        say("primary surface failed");
        goto end;
    }
    memset(&pd, 0, sizeof(pd));
    pd.dwSize = sizeof(pd);
    IDirectDrawSurface_GetSurfaceDesc(prim, &pd);

    memset(&d, 0, sizeof(d));
    d.dwSize                   = sizeof(d);
    d.dwFlags                  = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps           = DDSCAPS_OVERLAY | DDSCAPS_VIDEOMEMORY;
    d.dwWidth                  = 320;
    d.dwHeight                 = 240;
    d.ddpfPixelFormat.dwSize   = sizeof(DDPIXELFORMAT);
    d.ddpfPixelFormat.dwFlags  = DDPF_FOURCC;
    d.ddpfPixelFormat.dwFourCC = fcc;
    hr = IDirectDraw_CreateSurface(dd, &d, &ovl, NULL);
    if (hr != DD_OK) {
        say("%.4s overlay 320x240: CreateSurface failed %08lx", (char *) &fcc, hr);
        goto end;
    }
    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    hr       = IDirectDrawSurface_Lock(ovl, NULL, &d, DDLOCK_WAIT, NULL);
    if (hr != DD_OK) {
        say("Lock failed %08lx", hr);
        goto end;
    }
    {
        DDSURFACEDESC p2;

        memset(&p2, 0, sizeof(p2));
        p2.dwSize = sizeof(p2);
        if (IDirectDrawSurface_Lock(prim, NULL, &p2, DDLOCK_WAIT, NULL) == DD_OK) {
            IDirectDrawSurface_Unlock(prim, NULL);
            say("%.4s overlay 320x240: pitch %ld, at primary%+ld", (char *) &fcc, d.lPitch,
                (long) ((BYTE *) d.lpSurface - (BYTE *) p2.lpSurface));
        } else
            say("%.4s overlay 320x240: pitch %ld", (char *) &fcc, d.lPitch);
    }
    fill_pattern(&d, fcc);
    IDirectDrawSurface_Unlock(ovl, NULL);

    SetRect(&dr, ox, oy, ox + 320 * scale, oy + 240 * scale);
    memset(&ofx, 0, sizeof(ofx));
    ofx.dwSize = sizeof(ofx);
    if (key) {
        DWORD k = pcol(&pd.ddpfPixelFormat, 255, 0, 255);

        memset(&bfx, 0, sizeof(bfx));
        bfx.dwSize      = sizeof(bfx);
        bfx.dwFillColor = k;
        IDirectDrawSurface_Blt(prim, &dr, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
        ofx.dckDestColorkey.dwColorSpaceLowValue  = k;
        ofx.dckDestColorkey.dwColorSpaceHighValue = k;
        if (key >= 3) {
            DWORD w = (key == 4) ? 0x101010 : 0;
            DWORD c = ((DWORD) bars[3][0] << 16) | ((DWORD) bars[3][1] << 8) | bars[3][2];

            ofx.dckSrcColorkey.dwColorSpaceLowValue  = c - w;
            ofx.dckSrcColorkey.dwColorSpaceHighValue = c + w;
            /* Oak's driver takes it from the overlay surface */
            hr = IDirectDrawSurface_SetColorKey(ovl, DDCKEY_SRCOVERLAY | ((key == 4) ? DDCKEY_COLORSPACE : 0), &ofx.dckSrcColorkey);
            if (hr != DD_OK)
                say("SetColorKey SRCOVERLAY %08lx", hr);
        }
        /* also as the primary's overlay key, for DDOVER_KEYDEST (key=dest) */
        IDirectDrawSurface_SetColorKey(prim, DDCKEY_DESTOVERLAY, &ofx.dckDestColorkey);
    }
    hr = IDirectDrawSurface_UpdateOverlay(ovl, NULL, prim, &dr,
                                          DDOVER_SHOW | (key ? ((key >= 3) ? DDOVER_KEYSRCOVERRIDE : ((key == 2) ? DDOVER_KEYDEST : DDOVER_KEYDESTOVERRIDE)) : 0), &ofx);
    say("UpdateOverlay %d,%d %dx%d %s: %08lx", ox, oy, 320 * scale, 240 * scale, (key >= 3) ? "KEYSRCOVERRIDE green" : (key ? ((key == 2) ? "KEYDEST magenta" : "KEYDESTOVERRIDE magenta") : "no key"), hr);
    show();
    Sleep(secs * 1000);
    IDirectDrawSurface_UpdateOverlay(ovl, NULL, prim, NULL, DDOVER_HIDE, NULL);

end:
    show();
    if (ovl)
        IDirectDrawSurface_Release(ovl);
    if (prim)
        IDirectDrawSurface_Release(prim);
    if (dd)
        IDirectDraw_Release(dd);
    return 0;
}
