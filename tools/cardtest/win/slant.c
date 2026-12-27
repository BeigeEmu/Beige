/* slant -- are vertex colours, highlights, alpha and vertex fog
   interpolated with perspective? A wall that recedes from the left to
   the right of a 256x256 picture (1/w from 1 to 0.1) fades from full to
   nothing: in Direct3D 7 with ready-made (TL) vertices and through
   Direct3D's own transform, and in OpenGL, whole and cut at the near
   plane. Each case logs the middle row of the card (S), of Microsoft's
   software renderer (R), and, where DirectX has it, of the reference
   rasterizer (X), beside the exact value (E: each pixel's own place on
   the wall) and a straight line across the screen (L), and the mean and
   largest distance of the row from both, in levels of 255.

   Also logs the raster caps that Direct3D 7, 8 and 9 report: bit 22 is
   D3DPRASTERCAPS_COLORPERSPECTIVE. Nothing is graded.
   Switches: /NOGL, /NOD3D. */
#include "ct.h"
#include <ddraw.h>
#include <d3d.h>
#include <GL/gl.h>

#define N    256
#define NEARZ 1.2f
#define FARZ  12.0f

static DWORD *pix;
static HWND   win;

/* The wall: s = 0 at the screen's left edge, 1 at its right */
static float
wall_s(float x)
{
    float n = (x + 0.5f) * 2 / N - 1;

    return NEARZ * (n + 1) / (FARZ + NEARZ - n * (FARZ - NEARZ));
}

/* s0 = 0: whole; s0 < 0: it begins behind the viewer's near plane */
static void
report(const char *cas, const char *who, float s0)
{
    char  line[400];
    int   x, k, mean[2] = { 0, 0 }, big[2] = { 0, 0 };

    line[0] = 0;
    for (x = 0; x < N; x++) {
        int   got = (pix[(N / 2) * N + x] >> 8) & 0xff; /* green */
        int   want[2];
        float s = wall_s((float) x);

        want[0] = (int) (255.0f * (1 - s) / (1 - s0) + 0.5f);
        want[1] = (int) (255.0f * (1 - (x + 0.5f) / N) + 0.5f);
        for (k = 0; k < 2; k++) {
            int d = got - want[k];

            if (d < 0)
                d = -d;
            mean[k] += d;
            if (d > big[k])
                big[k] = d;
        }
        if ((x & 31) == 16)
            wsprintfA(line + lstrlenA(line), " %d/%d/%d", got, want[0], want[1]);
    }
    ct_log("ROW   %-9s %s got/E/L%s | from E mean %d.%d max %d", cas, who, line, mean[0] / N, mean[0] * 10 / N % 10, big[0]);
    if (s0 == 0)
        ct_log("ROW   %-9s %s from L mean %d.%d max %d", cas, who, mean[1] / N, mean[1] * 10 / N % 10, big[1]);
    ct_save_bmp(cas, who, pix, N, N);
}

/* ---- Direct3D --------------------------------------------------------- */

typedef struct {
    float x, y, z, rhw;
    DWORD c, s;
} TLV;
typedef struct {
    float x, y, z;
    DWORD c, s;
} XV;

static IDirectDraw7        *dd;
static IDirect3D7          *d3d;
static IDirectDrawSurface7 *prim;
static DDSURFACEDESC2       pdesc;

static HRESULT CALLBACK
dev_cb(LPSTR desc, LPSTR name, LPD3DDEVICEDESC7 d, LPVOID ctx)
{
    ct_log("INFO  \"%s\" raster=%08x shade=%08x", name, d->dpcTriCaps.dwRasterCaps, d->dpcTriCaps.dwShadeCaps);
    return D3DENUMRET_OK;
}

static HRESULT CALLBACK
z_cb(LPDDPIXELFORMAT f, LPVOID ctx)
{
    DDPIXELFORMAT *o = ctx;

    if ((f->dwFlags & DDPF_ZBUFFER) && ((o->dwSize == 0) || (f->dwZBufferBitDepth == 16)))
        *o = *f;
    return D3DENUMRET_OK;
}

/* Raster caps from Direct3D 8 and 9: the caps structures and the first
   methods of both are the same but for one slot. */
static void
caps89(const char *dll, const char *fn, int ver, int slot)
{
    HMODULE m = LoadLibraryA(dll);
    void *(WINAPI * create)(UINT);
    HRESULT(WINAPI * get)(void *, UINT, UINT, DWORD *);
    static DWORD caps[128];
    int          i;
    void        *o;
    HRESULT      hr;

    create = m ? (void *(WINAPI *) (UINT)) GetProcAddress(m, fn) : NULL;
    o      = create ? create(ver) : NULL;
    if (!o) {
        ct_log("INFO  %s not installed", dll);
        return;
    }
    get = (HRESULT(WINAPI *)(void *, UINT, UINT, DWORD *)) (*(void ***) o)[slot];
    hr  = get(o, 0, 1, caps);
    for (i = 0; !hr && (i < ((ver == 120) ? 53 : 76)); i += 8) /* all of them: a driver of an older DirectX leaves some out */
        ct_log("CAPS  %s %02d: %08x %08x %08x %08x %08x %08x %08x %08x", dll, i, caps[i], caps[i + 1], caps[i + 2], caps[i + 3],
               caps[i + 4], caps[i + 5], caps[i + 6], caps[i + 7]);
    ct_log("INFO  %s HAL hr=%08x raster=%08x (colour perspective %d) shade=%08x", dll, hr, caps[9], (caps[9] >> 22) & 1,
           caps[14]);
    memset(caps, 0, sizeof(caps));
    hr = get(o, 0, 2, caps);
    ct_log("INFO  %s REF hr=%08x raster=%08x (colour perspective %d)", dll, hr, caps[9], (caps[9] >> 22) & 1);
}

static DWORD
f2d(float f)
{
    DWORD d;

    memcpy(&d, &f, 4);
    return d;
}

static void
matrices(IDirect3DDevice7 *d)
{
    D3DMATRIX m;
    float     q = 50.0f / 49.0f;

    memset(&m, 0, sizeof(m));
    m._11 = m._22 = m._33 = m._44 = 1;
    IDirect3DDevice7_SetTransform(d, D3DTRANSFORMSTATE_WORLD, &m);
    IDirect3DDevice7_SetTransform(d, D3DTRANSFORMSTATE_VIEW, &m);
    m._33 = q;
    m._34 = 1;
    m._43 = -q;
    m._44 = 0;
    IDirect3DDevice7_SetTransform(d, D3DTRANSFORMSTATE_PROJECTION, &m);
}

static void
read_surface(IDirectDrawSurface7 *s)
{
    DDSURFACEDESC2 d;
    int            x, y;

    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    if (IDirectDrawSurface7_Lock(s, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL) != DD_OK)
        return;
    for (y = 0; y < N; y++)
        for (x = 0; x < N; x++) {
            BYTE *p = (BYTE *) d.lpSurface + y * d.lPitch;

            if (pdesc.ddpfPixelFormat.dwRGBBitCount == 32)
                pix[y * N + x] = ((DWORD *) p)[x] & 0xffffff;
            else {
                DWORD v = ((WORD *) p)[x], r, g, b;

                if (pdesc.ddpfPixelFormat.dwGBitMask == 0x7e0) {
                    r = v >> 11;
                    g = (v >> 5) & 63;
                    g = (g << 2) | (g >> 4);
                } else {
                    r = (v >> 10) & 31;
                    g = (v >> 5) & 31;
                    g = (g << 3) | (g >> 2);
                }
                b              = v & 31;
                pix[y * N + x] = (((r << 3) | (r >> 2)) << 16) | (g << 8) | (b << 3) | (b >> 2);
            }
        }
    IDirectDrawSurface7_Unlock(s, NULL);
}

static void
d3d_side(const GUID *g, const char *who, DWORD mem)
{
    static const char *const tl[4]  = { "D3COLOUR", "D3ALPHA", "D3SPEC", "D3FOG" };
    static const char *const xyz[4] = { "D3XCOL", "D3XFOG", "D3XCOLCUT", "D3XFOGCUT" };
    IDirectDrawSurface7     *rt = NULL, *zb = NULL;
    IDirect3DDevice7        *d  = NULL;
    DDSURFACEDESC2           sd;
    DDPIXELFORMAT            zf;
    HRESULT                  hr;
    int                      i, k;

    memset(&sd, 0, sizeof(sd));
    sd.dwSize          = sizeof(sd);
    sd.dwFlags         = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps  = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | mem;
    sd.dwWidth         = N;
    sd.dwHeight        = N;
    sd.ddpfPixelFormat = pdesc.ddpfPixelFormat;
    hr                 = IDirectDraw7_CreateSurface(dd, &sd, &rt, NULL);
    memset(&zf, 0, sizeof(zf));
    IDirect3D7_EnumZBufferFormats(d3d, g, z_cb, &zf);
    if (rt && zf.dwSize) {
        sd.ddsCaps.dwCaps  = DDSCAPS_ZBUFFER | mem;
        sd.ddpfPixelFormat = zf;
        if (IDirectDraw7_CreateSurface(dd, &sd, &zb, NULL) == DD_OK)
            IDirectDrawSurface7_AddAttachedSurface(rt, zb);
    }
    if (rt)
        hr = IDirect3D7_CreateDevice(d3d, g, rt, &d);
    if (!d) {
        ct_log("INFO  Direct3D device %s: not available (%08x)", who, hr);
        return;
    }
    matrices(d);
    for (i = 0; i < 8; i++) {
        float s0 = (i >= 6) ? -0.1f : 0;
        int   fog = (i == 3) || (i == 5) || (i == 7);

        IDirect3DDevice7_Clear(d, 0, NULL, D3DCLEAR_TARGET | (zb ? D3DCLEAR_ZBUFFER : 0), 0xff000000, 1.0f, 0);
        IDirect3DDevice7_BeginScene(d);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_DITHERENABLE, FALSE);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_ZENABLE, FALSE);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_LIGHTING, FALSE);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_SPECULARENABLE, i == 2);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_ALPHABLENDENABLE, i == 1);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_FOGENABLE, fog);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_FOGCOLOR, 0);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_FOGVERTEXMODE, (i > 3) ? D3DFOG_LINEAR : D3DFOG_NONE);
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_FOGSTART, f2d(NEARZ + s0 * (FARZ - NEARZ)));
        IDirect3DDevice7_SetRenderState(d, D3DRENDERSTATE_FOGEND, f2d(FARZ));
        IDirect3DDevice7_SetTextureStageState(d, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        IDirect3DDevice7_SetTextureStageState(d, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        IDirect3DDevice7_SetTextureStageState(d, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        IDirect3DDevice7_SetTextureStageState(d, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        if (i < 4) {
            TLV v[4];

            for (k = 0; k < 4; k++) {
                int right = k & 1;

                v[k].x   = right ? N : 0;
                v[k].y   = (k & 2) ? N : 0;
                v[k].z   = 0.5f;
                v[k].rhw = right ? NEARZ / FARZ : 1;
                v[k].c   = (i == 0) ? (right ? 0xff000000 : 0xffffffff) : (i == 1) ? (right ? 0x00ffffff : 0xffffffff)
                    : (i == 2) ? 0xff000000 : 0xffffffff;
                v[k].s   = (i == 2) ? (right ? 0xff000000 : 0xffffffff) : (i == 3) ? (right ? 0 : 0xff000000) : 0xff000000;
            }
            hr = IDirect3DDevice7_DrawPrimitive(d, D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR, v, 4, 0);
        } else {
            XV v[4];

            for (k = 0; k < 4; k++) {
                float s = (k & 1) ? 1 : s0, z = NEARZ + s * (FARZ - NEARZ);

                v[k].x = -NEARZ + s * (FARZ + NEARZ);
                v[k].z = z;
                /* whole: exactly the picture; cut: beyond it above and below */
                v[k].y = (k & 2) ? -z : z;
                if (s0 != 0)
                    v[k].y = (k & 2) ? -FARZ - 1 : FARZ + 1;
                v[k].c = (!fog && (k & 1)) ? 0xff000000 : 0xffffffff;
                v[k].s = 0xff000000;
            }
            hr = IDirect3DDevice7_DrawPrimitive(d, D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR, v, 4, 0);
        }
        IDirect3DDevice7_EndScene(d);
        memset(pix, 0, N * N * 4);
        read_surface(rt);
        if (hr != D3D_OK)
            ct_log("INFO  draw failed %08x", hr);
        report((i < 4) ? tl[i] : xyz[i - 4], who, s0);
        {
            RECT a;

            SetRect(&a, 0, 0, N, N);
            IDirectDrawSurface7_Blt(prim, &a, rt, &a, DDBLT_WAIT, NULL);
        }
        ct_pump(100);
    }
    IDirect3DDevice7_Release(d);
    if (zb)
        IDirectDrawSurface7_Release(zb);
    IDirectDrawSurface7_Release(rt);
}

static void
do_d3d(void)
{
    HRESULT(WINAPI * create)(GUID *, LPVOID *, REFIID, IUnknown *);
    DDSURFACEDESC2 d;

    create = (HRESULT(WINAPI *)(GUID *, LPVOID *, REFIID, IUnknown *)) GetProcAddress(LoadLibraryA("DDRAW.DLL"), "DirectDrawCreateEx");
    if (!create || create(NULL, (void **) &dd, &IID_IDirectDraw7, NULL) != DD_OK
        || IDirectDraw7_QueryInterface(dd, &IID_IDirect3D7, (void **) &d3d) != DD_OK) {
        ct_log("INFO  DirectX 7 is not installed");
        return;
    }
    IDirect3D7_EnumDevices(d3d, dev_cb, NULL);
    IDirectDraw7_SetCooperativeLevel(dd, win, DDSCL_NORMAL);
    memset(&d, 0, sizeof(d));
    d.dwSize         = sizeof(d);
    d.dwFlags        = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDraw7_CreateSurface(dd, &d, &prim, NULL);
    memset(&pdesc, 0, sizeof(pdesc));
    pdesc.dwSize = sizeof(pdesc);
    IDirectDrawSurface7_GetSurfaceDesc(prim, &pdesc);
    d3d_side(&IID_IDirect3DHALDevice, "S", DDSCAPS_VIDEOMEMORY);
    d3d_side(&IID_IDirect3DRGBDevice, "R", DDSCAPS_SYSTEMMEMORY);
    d3d_side(&IID_IDirect3DRefDevice, "X", DDSCAPS_SYSTEMMEMORY);
    IDirectDrawSurface7_Release(prim);
    IDirect3D7_Release(d3d);
    IDirectDraw7_Release(dd);
    caps89("D3D8.DLL", "Direct3DCreate8", 120, 13);
    caps89("D3D9.DLL", "Direct3DCreate9", 31, 14);
}

/* ---- OpenGL ------------------------------------------------------------ */

#define GLFUNCS                                                                                 \
    X(void, glBegin, (GLenum))                                                                  \
    X(void, glEnd, (void))                                                                      \
    X(void, glVertex3f, (GLfloat, GLfloat, GLfloat))                                            \
    X(void, glColor4ub, (GLubyte, GLubyte, GLubyte, GLubyte))                                   \
    X(void, glEnable, (GLenum))                                                                 \
    X(void, glDisable, (GLenum))                                                                \
    X(void, glClear, (GLbitfield))                                                              \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))                                       \
    X(void, glMatrixMode, (GLenum))                                                             \
    X(void, glLoadIdentity, (void))                                                             \
    X(void, glFrustum, (GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble))            \
    X(void, glBlendFunc, (GLenum, GLenum))                                                      \
    X(void, glFogi, (GLenum, GLint))                                                            \
    X(void, glFogf, (GLenum, GLfloat))                                                          \
    X(void, glFogfv, (GLenum, const GLfloat *))                                                 \
    X(void, glHint, (GLenum, GLenum))                                                           \
    X(void, glPixelStorei, (GLenum, GLint))                                                     \
    X(void, glReadBuffer, (GLenum))                                                             \
    X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, GLvoid *))           \
    X(void, glFinish, (void))                                                                   \
    X(const GLubyte *, glGetString, (GLenum))                                                   \
    X(HGLRC, wglCreateContext, (HDC))                                                           \
    X(BOOL, wglMakeCurrent, (HDC, HGLRC))                                                       \
    X(BOOL, wglDeleteContext, (HGLRC))

#define X(ret, name, args) static ret(WINAPI *p_##name) args;
GLFUNCS
#undef X

static void
gl_side(const char *who, HDC swap)
{
    static const char *const name[6] = { "GLCOLOUR", "GLALPHA", "GLFOG", "GLCOLFAST", "GLCOLCUT", "GLFOGCUT" };
    static const GLfloat     fc[4]   = { 0, 0, 0, 1 };
    static BYTE              raw[N * N * 4];
    int                      i, k, x, y;

    for (i = 0; i < 6; i++) {
        static const int order[4] = { 0, 1, 3, 2 };
        float            s0  = (i >= 4) ? -0.1f : 0;
        int              fog = (i == 2) || (i == 5);

        p_glViewport(0, 0, N, N);
        p_glDisable(GL_DITHER);
        p_glDisable(GL_BLEND);
        p_glDisable(GL_FOG);
        p_glDisable(GL_DEPTH_TEST);
        p_glClear(GL_COLOR_BUFFER_BIT);
        p_glMatrixMode(GL_PROJECTION);
        p_glLoadIdentity();
        p_glFrustum(-1, 1, -1, 1, 1, 50);
        p_glMatrixMode(GL_MODELVIEW);
        p_glLoadIdentity();
        p_glHint(GL_PERSPECTIVE_CORRECTION_HINT, (i == 3) ? GL_FASTEST : GL_NICEST);
        p_glHint(GL_FOG_HINT, GL_DONT_CARE);
        if (i == 1) {
            p_glEnable(GL_BLEND);
            p_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }
        if (fog) {
            p_glEnable(GL_FOG);
            p_glFogi(GL_FOG_MODE, GL_LINEAR);
            p_glFogf(GL_FOG_START, NEARZ + s0 * (FARZ - NEARZ));
            p_glFogf(GL_FOG_END, FARZ);
            p_glFogfv(GL_FOG_COLOR, fc);
        }
        p_glBegin(GL_QUADS);
        for (k = 0; k < 4; k++) {
            int   o = order[k];
            float s = (o & 1) ? 1 : s0, z = NEARZ + s * (FARZ - NEARZ), h = (s0 != 0) ? FARZ + 1 : z;
            BYTE  c = (!fog && (i != 1) && (o & 1)) ? 0 : 255;

            p_glColor4ub(c, c, c, ((i == 1) && (o & 1)) ? 0 : 255);
            p_glVertex3f(-NEARZ + s * (FARZ + NEARZ), (o & 2) ? -h : h, -z);
        }
        p_glEnd();
        p_glFinish();
        p_glPixelStorei(GL_PACK_ALIGNMENT, 4);
        p_glReadPixels(0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, raw);
        for (y = 0; y < N; y++)
            for (x = 0; x < N; x++) {
                BYTE *p = raw + ((N - 1 - y) * N + x) * 4;

                pix[y * N + x] = (p[0] << 16) | (p[1] << 8) | p[2];
            }
        report(name[i], who, s0);
        if (swap)
            SwapBuffers(swap);
        ct_pump(100);
    }
}

static void
do_gl(void)
{
    HMODULE               m = LoadLibraryA("OPENGL32.DLL");
    PIXELFORMATDESCRIPTOR pfd;
    BITMAPINFOHEADER      bi;
    HDC                   wdc = GetDC(win), mdc;
    HGLRC                 rc;
    void                 *bits;
    int                   i, n, pf = 0, colour = 0;

#define X(ret, name, args)                                                       \
    p_##name = m ? (ret(WINAPI *) args) GetProcAddress(m, #name) : NULL;         \
    if (!p_##name) {                                                             \
        ct_log("INFO  opengl32.dll missing or incomplete");                      \
        return;                                                                  \
    }
    GLFUNCS
#undef X
    n = DescribePixelFormat(wdc, 1, sizeof(pfd), &pfd);
    for (i = 1; i <= n; i++) {
        const DWORD want = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;

        DescribePixelFormat(wdc, i, sizeof(pfd), &pfd);
        if ((pfd.dwFlags & PFD_GENERIC_FORMAT) || ((pfd.dwFlags & want) != want) || (pfd.iPixelType != PFD_TYPE_RGBA)
            || (pfd.cDepthBits < 16) || (pfd.cColorBits <= colour))
            continue;
        colour = pfd.cColorBits;
        pf     = i;
    }
    if (pf) {
        DescribePixelFormat(wdc, pf, sizeof(pfd), &pfd);
        SetPixelFormat(wdc, pf, &pfd);
        rc = p_wglCreateContext(wdc);
        if (rc && p_wglMakeCurrent(wdc, rc)) {
            ct_log("INFO  %s / %s", (const char *) p_glGetString(GL_RENDERER), (const char *) p_glGetString(GL_VERSION));
            p_glReadBuffer(GL_BACK);
            gl_side("S", wdc);
            p_wglMakeCurrent(NULL, NULL);
            p_wglDeleteContext(rc);
        }
    } else
        ct_log("INFO  no OpenGL driver for the card at this colour depth");
    memset(&bi, 0, sizeof(bi));
    bi.biSize     = sizeof(bi);
    bi.biWidth    = N;
    bi.biHeight   = N;
    bi.biPlanes   = 1;
    bi.biBitCount = 32;
    mdc           = CreateCompatibleDC(wdc);
    SelectObject(mdc, CreateDIBSection(wdc, (BITMAPINFO *) &bi, DIB_RGB_COLORS, &bits, NULL, 0));
    memset(&pfd, 0, sizeof(pfd));
    pfd.nSize      = sizeof(pfd);
    pfd.nVersion   = 1;
    pfd.dwFlags    = PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL | PFD_SUPPORT_GDI;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 16;
    SetPixelFormat(mdc, ChoosePixelFormat(mdc, &pfd), &pfd);
    rc = p_wglCreateContext(mdc);
    if (rc && p_wglMakeCurrent(mdc, rc)) {
        gl_side("R", NULL);
        p_wglMakeCurrent(NULL, NULL);
        p_wglDeleteContext(rc);
    }
}

void __stdcall
entry(void)
{
    ct_open("SLANT");
    pix = (DWORD *) GlobalAlloc(GPTR, N * N * 4);
    win = ct_window(N, N);
    if (!ct_flag("/NOD3D"))
        do_d3d();
    if (!ct_flag("/NOGL"))
        do_gl();
    ct_close();
    ExitProcess(0);
}
