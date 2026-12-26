/*
 * w98agent -- a small remote-control agent for Windows 95/98/ME/NT4 test machines.
 *
 * It lets a host script drive a real retro PC (or a Beige guest) over the network:
 * run and kill programs, wait for them, list processes and windows, type keys,
 * move and click the mouse, take screenshots (GDI, or the DirectDraw primary
 * surface for full-screen 3D), copy files both ways, change the display mode and
 * reboot. It is built with Open Watcom (see build.sh) against the Win32 ANSI API
 * and Winsock 1.1, so it runs on a stock Windows 95 or 98 with no runtime.
 *
 * Protocol (TCP, default port 9898; one client at a time). Requests are text
 * lines ending in \n. Replies are one line, "OK [text]" or "ERR text", except
 * where a reply carries bytes: "DATA <n>" then exactly n bytes. The first request
 * must be "AUTH <token>", with the token from w98agent.ini (next to the .exe).
 * The command list is in README.md and in cmd_help() below.
 *
 * Security: anyone who has the token can run anything on the machine. Use it
 * only on a private network, set a long random token, and set allow= to the
 * controlling host's address.
 *
 * Copyright 2026 Marcos Alves. Part of the Beige distribution.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock.h>
#include <tlhelp32.h>
#include <ddraw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AGENT_VERSION "1.1"
#define LINE_MAX_LEN  4096

static char     g_token[256];
static char     g_allow[64];  /* dotted address allowed to connect; empty = any */
static int      g_port = 9898;
static SOCKET   g_cli  = INVALID_SOCKET;
static FILE    *g_log;
static int      g_quit;

/* ---------------------------------------------------------------- logging */

static void
agent_log(const char *fmt, ...)
{
    va_list    ap;
    SYSTEMTIME st;

    if (!g_log)
        return;
    GetLocalTime(&st);
    fprintf(g_log, "%02d:%02d:%02d ", st.wHour, st.wMinute, st.wSecond);
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

/* ---------------------------------------------------------------- socket I/O */

static int
send_all(const void *buf, int len)
{
    const char *p = (const char *) buf;
    while (len > 0) {
        int n = send(g_cli, p, len, 0);
        if (n <= 0)
            return -1;
        p += n;
        len -= n;
    }
    return 0;
}

static int
recv_all(void *buf, int len)
{
    char *p = (char *) buf;
    while (len > 0) {
        int n = recv(g_cli, p, len, 0);
        if (n <= 0)
            return -1;
        p += n;
        len -= n;
    }
    return 0;
}

/* One request line, without the \r\n; -1 when the client went away. */
static int
recv_line(char *buf, int max)
{
    int  n = 0;
    char c;
    for (;;) {
        if (recv(g_cli, &c, 1, 0) != 1)
            return -1;
        if (c == '\n')
            break;
        if (c != '\r' && n < max - 1)
            buf[n++] = c;
    }
    buf[n] = 0;
    return n;
}

static void
reply(const char *fmt, ...)
{
    char    buf[LINE_MAX_LEN];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 3, fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 3] = 0;
    strcat(buf, "\n");
    send_all(buf, (int) strlen(buf));
}

static void
reply_data(const void *data, long len)
{
    char hdr[32];
    sprintf(hdr, "DATA %ld\n", len);
    send_all(hdr, (int) strlen(hdr));
    if (len > 0)
        send_all(data, (int) len);
}

/* ---------------------------------------------------------------- a growable text buffer */

typedef struct {
    char *p;
    long  len, cap;
} tbuf_t;

static void
tb_add(tbuf_t *t, const char *s)
{
    long n = (long) strlen(s);
    if (t->len + n + 1 > t->cap) {
        long  cap = (t->cap ? t->cap * 2 : 4096);
        char *np;
        while (cap < t->len + n + 1)
            cap *= 2;
        np = (char *) realloc(t->p, cap);
        if (!np)
            return;
        t->p   = np;
        t->cap = cap;
    }
    memcpy(t->p + t->len, s, n + 1);
    t->len += n;
}

/* ---------------------------------------------------------------- argument helpers */

static char *
skip_ws(char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    return s;
}

/* The next space-separated word: returns it (NUL-terminated in place) and moves *s past it. */
static char *
next_word(char **s)
{
    char *w = skip_ws(*s);
    char *e = w;
    while (*e && *e != ' ' && *e != '\t')
        e++;
    if (*e)
        *e++ = 0;
    *s = e;
    return w;
}

/* ---------------------------------------------------------------- processes */

typedef HANDLE(WINAPI *pfn_snap)(DWORD, DWORD);
typedef BOOL(WINAPI *pfn_p32)(HANDLE, LPPROCESSENTRY32);

static void
cmd_ps(void)
{
    HMODULE        k32 = GetModuleHandle("KERNEL32.DLL");
    pfn_snap       snap  = (pfn_snap) GetProcAddress(k32, "CreateToolhelp32Snapshot");
    pfn_p32        first = (pfn_p32) GetProcAddress(k32, "Process32First");
    pfn_p32        next  = (pfn_p32) GetProcAddress(k32, "Process32Next");
    HANDLE         h;
    PROCESSENTRY32 pe;
    tbuf_t         t = { 0 };
    char           line[MAX_PATH + 64];

    if (!snap || !first || !next) {
        reply("ERR no toolhelp on this system (NT4?)");
        return;
    }
    h = snap(TH32CS_SNAPPROCESS, 0);
    if (h == INVALID_HANDLE_VALUE) {
        reply("ERR snapshot failed (%lu)", GetLastError());
        return;
    }
    pe.dwSize = sizeof(pe);
    if (first(h, &pe)) {
        do {
            sprintf(line, "%lu\t%lu\t%s\r\n", pe.th32ProcessID, pe.cntThreads, pe.szExeFile);
            tb_add(&t, line);
        } while (next(h, &pe));
    }
    CloseHandle(h);
    reply_data(t.p ? t.p : "", t.len);
    free(t.p);
}

static int
start_process(char *cmdline, PROCESS_INFORMATION *pi)
{
    STARTUPINFO si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(pi, 0, sizeof(*pi));
    return CreateProcess(NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, pi) ? 0 : -1;
}

static void
cmd_run(char *args)
{
    PROCESS_INFORMATION pi;
    if (!*args) {
        reply("ERR usage: RUN <command line>");
        return;
    }
    if (start_process(args, &pi) < 0) {
        reply("ERR CreateProcess failed (%lu)", GetLastError());
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    agent_log("run %lu: %s", pi.dwProcessId, args);
    reply("OK %lu", pi.dwProcessId);
}

static void
cmd_runwait(char *args)
{
    PROCESS_INFORMATION pi;
    DWORD               ms = strtoul(next_word(&args), NULL, 10);
    DWORD               code, r;
    args = skip_ws(args);
    if (!*args) {
        reply("ERR usage: RUNWAIT <ms> <command line>");
        return;
    }
    if (start_process(args, &pi) < 0) {
        reply("ERR CreateProcess failed (%lu)", GetLastError());
        return;
    }
    CloseHandle(pi.hThread);
    r = WaitForSingleObject(pi.hProcess, ms ? ms : INFINITE);
    if (r == WAIT_TIMEOUT) {
        reply("ERR timeout pid %lu still running", pi.dwProcessId);
    } else {
        GetExitCodeProcess(pi.hProcess, &code);
        reply("OK %lu", code);
    }
    CloseHandle(pi.hProcess);
}

static void
cmd_kill(char *args)
{
    DWORD  pid = strtoul(args, NULL, 10);
    HANDLE h   = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!h) {
        reply("ERR OpenProcess failed (%lu)", GetLastError());
        return;
    }
    if (TerminateProcess(h, 1))
        reply("OK");
    else
        reply("ERR TerminateProcess failed (%lu)", GetLastError());
    CloseHandle(h);
}

/* ---------------------------------------------------------------- windows */

static BOOL CALLBACK
win_enum(HWND hwnd, LPARAM lp)
{
    tbuf_t *t = (tbuf_t *) lp;
    char    title[256], cls[128], line[512];
    DWORD   pid = 0;
    if (!IsWindowVisible(hwnd))
        return TRUE;
    title[0] = cls[0] = 0;
    GetWindowText(hwnd, title, sizeof(title));
    GetClassName(hwnd, cls, sizeof(cls));
    GetWindowThreadProcessId(hwnd, &pid);
    sprintf(line, "%lu\t%lu\t%s\t%s\r\n", (unsigned long) hwnd, pid, cls, title);
    tb_add(t, line);
    return TRUE;
}

static void
cmd_win(void)
{
    tbuf_t t = { 0 };
    EnumWindows(win_enum, (LPARAM) &t);
    reply_data(t.p ? t.p : "", t.len);
    free(t.p);
}

static void
cmd_winmsg(char *args, UINT msg)
{
    HWND hwnd = (HWND) strtoul(args, NULL, 10);
    if (!IsWindow(hwnd)) {
        reply("ERR no such window");
        return;
    }
    if (msg == 0) {
        SetForegroundWindow(hwnd);
        reply("OK");
    } else {
        PostMessage(hwnd, msg, 0, 0);
        reply("OK");
    }
}

/* ---------------------------------------------------------------- keyboard and mouse */

static void
key_vk(BYTE vk, int down)
{
    BYTE sc = (BYTE) MapVirtualKey(vk, 0);
    keybd_event(vk, sc, down ? 0 : KEYEVENTF_KEYUP, 0);
}

/* KEY <vk> [down|up|press]: vk in decimal or 0x hex (VK_RETURN = 0x0D ...). */
static void
cmd_key(char *args)
{
    BYTE  vk  = (BYTE) strtoul(next_word(&args), NULL, 0);
    char *how = next_word(&args);
    if (!vk) {
        reply("ERR usage: KEY <vk> [down|up|press]");
        return;
    }
    if (!stricmp(how, "down"))
        key_vk(vk, 1);
    else if (!stricmp(how, "up"))
        key_vk(vk, 0);
    else {
        key_vk(vk, 1);
        Sleep(20);
        key_vk(vk, 0);
    }
    reply("OK");
}

/* TYPE <text>: each character through the guest's own keyboard layout (VkKeyScan). */
static void
cmd_type(char *args)
{
    int bad = 0;
    for (; *args; args++) {
        SHORT r = VkKeyScan(*args);
        BYTE  vk, sh;
        if (r == -1) {
            bad++;
            continue;
        }
        vk = LOBYTE(r);
        sh = HIBYTE(r);
        if (sh & 1)
            key_vk(VK_SHIFT, 1);
        if (sh & 2)
            key_vk(VK_CONTROL, 1);
        if (sh & 4)
            key_vk(VK_MENU, 1);
        key_vk(vk, 1);
        Sleep(10);
        key_vk(vk, 0);
        if (sh & 4)
            key_vk(VK_MENU, 0);
        if (sh & 2)
            key_vk(VK_CONTROL, 0);
        if (sh & 1)
            key_vk(VK_SHIFT, 0);
        Sleep(10);
    }
    if (bad)
        reply("OK %d characters had no key in this layout", bad);
    else
        reply("OK");
}

static void
cmd_move(char *args)
{
    int x = atoi(next_word(&args));
    int y = atoi(next_word(&args));
    SetCursorPos(x, y);
    reply("OK");
}

/* CLICK [left|right|middle] [down|up|click|double] */
static void
cmd_click(char *args)
{
    char *b   = next_word(&args);
    char *how = next_word(&args);
    DWORD dn = MOUSEEVENTF_LEFTDOWN, up = MOUSEEVENTF_LEFTUP;
    int   n  = 1;
    if (!stricmp(b, "right")) {
        dn = MOUSEEVENTF_RIGHTDOWN;
        up = MOUSEEVENTF_RIGHTUP;
    } else if (!stricmp(b, "middle")) {
        dn = MOUSEEVENTF_MIDDLEDOWN;
        up = MOUSEEVENTF_MIDDLEUP;
    }
    if (!stricmp(how, "down"))
        mouse_event(dn, 0, 0, 0, 0);
    else if (!stricmp(how, "up"))
        mouse_event(up, 0, 0, 0, 0);
    else {
        if (!stricmp(how, "double"))
            n = 2;
        while (n--) {
            mouse_event(dn, 0, 0, 0, 0);
            Sleep(30);
            mouse_event(up, 0, 0, 0, 0);
            Sleep(30);
        }
    }
    reply("OK");
}

/* ---------------------------------------------------------------- screenshots */

/* A 24-bit bottom-up BMP of w x h; *bits points at the pixel rows (stride padded to 4). */
static unsigned char *
bmp_alloc(int w, int h, long *size, unsigned char **bits, long *stride)
{
    BITMAPFILEHEADER *fh;
    BITMAPINFOHEADER *ih;
    unsigned char    *buf;
    *stride = ((long) w * 3 + 3) & ~3L;
    *size   = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + *stride * h;
    buf     = (unsigned char *) calloc(1, *size);
    if (!buf)
        return NULL;
    fh            = (BITMAPFILEHEADER *) buf;
    ih            = (BITMAPINFOHEADER *) (buf + sizeof(BITMAPFILEHEADER));
    fh->bfType    = 0x4d42;
    fh->bfSize    = *size;
    fh->bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    ih->biSize     = sizeof(BITMAPINFOHEADER);
    ih->biWidth    = w;
    ih->biHeight   = h;
    ih->biPlanes   = 1;
    ih->biBitCount = 24;
    *bits          = buf + fh->bfOffBits;
    return buf;
}

static void
cmd_shot(void)
{
    int                w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    HDC                sdc = GetDC(NULL), mdc;
    HBITMAP            bmp, old;
    BITMAPINFO         bi;
    unsigned char     *buf, *bits;
    long               size, stride;

    buf = bmp_alloc(w, h, &size, &bits, &stride);
    if (!buf) {
        ReleaseDC(NULL, sdc);
        reply("ERR out of memory");
        return;
    }
    mdc = CreateCompatibleDC(sdc);
    bmp = CreateCompatibleBitmap(sdc, w, h);
    old = (HBITMAP) SelectObject(mdc, bmp);
    BitBlt(mdc, 0, 0, w, h, sdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old);
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize     = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth    = w;
    bi.bmiHeader.biHeight   = h;
    bi.bmiHeader.biPlanes   = 1;
    bi.bmiHeader.biBitCount = 24;
    GetDIBits(mdc, bmp, 0, h, bits, &bi, DIB_RGB_COLORS);
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(NULL, sdc);
    reply_data(buf, size);
    free(buf);
}

/* The bit position and width of a colour mask. */
static void
mask_shift(DWORD m, int *shift, int *bits)
{
    *shift = *bits = 0;
    if (!m)
        return;
    while (!(m & 1)) {
        m >>= 1;
        (*shift)++;
    }
    while (m & 1) {
        m >>= 1;
        (*bits)++;
    }
}

static BYTE
mask_get(DWORD px, int shift, int bits)
{
    DWORD v;
    if (!bits)
        return 0;
    v = (px >> shift) & ((1UL << bits) - 1);
    return (BYTE) (bits >= 8 ? v >> (bits - 8) : (v << (8 - bits)) | (v >> (2 * bits - 8 > 0 ? 2 * bits - 8 : 0)));
}

/* A frame buffer (or a copy of one) as a 24-bit BMP. */
static unsigned char *
fb_to_bmp(const unsigned char *fb, int w, int h, long pitch, const DDPIXELFORMAT *pf, const PALETTEENTRY *pal, long *size)
{
    unsigned char *buf, *bits;
    long           stride;
    int            x, y, rs, rb, gs, gb, bs, bb;

    buf = bmp_alloc(w, h, size, &bits, &stride);
    if (!buf)
        return NULL;
    mask_shift(pf->dwRBitMask, &rs, &rb);
    mask_shift(pf->dwGBitMask, &gs, &gb);
    mask_shift(pf->dwBBitMask, &bs, &bb);
    for (y = 0; y < h; y++) {
        const unsigned char *src = fb + (long) y * pitch;
        unsigned char       *dst = bits + (long) (h - 1 - y) * stride;
        for (x = 0; x < w; x++) {
            DWORD px;
            switch (pf->dwRGBBitCount) {
                case 8:
                    dst[0] = pal[src[x]].peBlue;
                    dst[1] = pal[src[x]].peGreen;
                    dst[2] = pal[src[x]].peRed;
                    dst += 3;
                    continue;
                case 16:
                    px = ((const WORD *) src)[x];
                    break;
                case 24:
                    px = src[x * 3] | (src[x * 3 + 1] << 8) | ((DWORD) src[x * 3 + 2] << 16);
                    break;
                default:
                    px = ((const DWORD *) src)[x];
                    break;
            }
            dst[0] = mask_get(px, bs, bb);
            dst[1] = mask_get(px, gs, gb);
            dst[2] = mask_get(px, rs, rb);
            dst += 3;
        }
    }
    return buf;
}

/* While a program holds DirectDraw exclusive mode, Windows 9x lets nobody else open
   the primary surface.  But there its DDRAW.DLL keeps every object in memory that all
   processes share, and the frame buffer is mapped at the same address for all of them:
   the list of surfaces, reached from an object of our own, names the front buffer of
   the program in charge (a flip swaps the addresses of the surfaces in its chain).
   The offsets are those of ddrawi.h in the DirectX 5 and 6 DDKs; every pointer is checked,
   and a layout that doesn't fit gives an error, not a crash.  Windows NT keeps none of this
   in user memory. */
#define DDI(p, off) (*(DWORD *) ((char *) (p) + (off)))

#define DDI_INT_LCL          0x04  /* any interface: its local object */
#define DDI_INT_LINK         0x08  /* the next interface in the list */
#define DDI_LCL_GBL          0x04  /* any local object: its global one */
#define DDI_DD_SURFACES      0x174 /* DDRAWI_DIRECTDRAW_GBL: dsList */
#define DDI_DD_VMI_WIDTH     0x3ac /* vmiData.dwDisplayWidth, ... */
#define DDI_DD_VMI_HEIGHT    0x3b0
#define DDI_DD_VMI_PITCH     0x3b4
#define DDI_DD_VMI_FORMAT    0x3b8
#define DDI_DD_EXCLUSIVE     0x3f8 /* lpExclusiveOwner */
#define DDI_DDLCL_PID        0x14  /* DDRAWI_DIRECTDRAW_LCL: dwProcessId */
#define DDI_SURF_PID         0x18  /* DDRAWI_DDRAWSURFACE_LCL: dwProcessId */
#define DDI_SURF_FLAGS       0x1c
#define DDI_SURF_CAPS        0x20
#define DDI_SURF_PALETTE     0x24
#define DDI_SURFGBL_MEM      0x14  /* DDRAWI_DDRAWSURFACE_GBL: fpVidMem */
#define DDI_PALGBL_COLOURS   0x10  /* DDRAWI_DDRAWPALETTE_GBL: lpColorTable */
#define DDI_SURF_INVALID     0x10000000

static int
shared_ok(DWORD p, DWORD len)
{
    return (p >= 0x80000000UL) && (p + len > p) && !IsBadReadPtr((void *) p, len);
}

/* Returns the BMP, or NULL with the reason in *why. */
static unsigned char *
shot_exclusive(LPDIRECTDRAW dd, long *size, const char **why)
{
    DWORD          lcl, gbl, owner, pid, si, sl, sg = 0, pi, w, h, pitch, addr;
    DDPIXELFORMAT  pf;
    PALETTEENTRY   pal[256];
    unsigned char *copy, *bmp = NULL;
    HANDLE         proc = GetCurrentProcess(), thr = GetCurrentThread();
    DWORD          cls = GetPriorityClass(proc);
    int            prio = GetThreadPriority(thr), n = 0;

    *why = "not Windows 9x";
    if (!(GetVersion() & 0x80000000UL))
        return NULL;
    *why = "unknown DirectDraw layout";
    lcl  = DDI(dd, DDI_INT_LCL);
    if (!shared_ok(lcl, 0x20))
        return NULL;
    gbl = DDI(lcl, DDI_LCL_GBL);
    if (!shared_ok(gbl, 0x400))
        return NULL;
    w     = DDI(gbl, DDI_DD_VMI_WIDTH);
    h     = DDI(gbl, DDI_DD_VMI_HEIGHT);
    pitch = DDI(gbl, DDI_DD_VMI_PITCH);
    memcpy(&pf, (char *) gbl + DDI_DD_VMI_FORMAT, sizeof(pf));
    if ((w != (DWORD) GetSystemMetrics(SM_CXSCREEN)) || (h != (DWORD) GetSystemMetrics(SM_CYSCREEN))
        || (pf.dwSize != sizeof(pf)) || (pf.dwRGBBitCount < 8) || (pf.dwRGBBitCount > 32)
        || (pitch < w * (pf.dwRGBBitCount / 8)) || (pitch > 0x10000))
        return NULL;

    copy = (unsigned char *) malloc(pitch * h);
    if (!copy) {
        *why = "out of memory";
        return NULL;
    }
    memset(pal, 0, sizeof(pal));

    /* From here to the end of the copy no ordinary thread runs (Windows 9x uses one CPU),
       so the front buffer stays the front buffer: one whole frame. */
    SetPriorityClass(proc, REALTIME_PRIORITY_CLASS);
    SetThreadPriority(thr, THREAD_PRIORITY_TIME_CRITICAL);
    *why  = "no exclusive owner";
    owner = DDI(gbl, DDI_DD_EXCLUSIVE);
    if (shared_ok(owner, 0x20)) {
        *why = "no primary surface";
        pid  = DDI(owner, DDI_DDLCL_PID);
        for (si = DDI(gbl, DDI_DD_SURFACES); shared_ok(si, 0x10) && (n < 10000); si = DDI(si, DDI_INT_LINK), n++) {
            sl = DDI(si, DDI_INT_LCL);
            if (!shared_ok(sl, 0x28) || (DDI(sl, DDI_SURF_PID) != pid) || (DDI(sl, DDI_SURF_FLAGS) & DDI_SURF_INVALID)
                || !(DDI(sl, DDI_SURF_CAPS) & DDSCAPS_PRIMARYSURFACE))
                continue;
            sg = DDI(sl, DDI_LCL_GBL);
            if (!shared_ok(sg, 0x20))
                continue;
            addr = DDI(sg, DDI_SURFGBL_MEM);
            if (!shared_ok(addr, pitch * h)) {
                *why = "frame buffer not readable";
                continue;
            }
            memcpy(copy, (void *) addr, pitch * h);
            pi = DDI(sl, DDI_SURF_PALETTE);
            if ((pf.dwRGBBitCount == 8) && shared_ok(pi, 0x10) && shared_ok(pi = DDI(pi, DDI_INT_LCL), 8)
                && shared_ok(pi = DDI(pi, DDI_LCL_GBL), 0x14) && shared_ok(pi = DDI(pi, DDI_PALGBL_COLOURS), sizeof(pal)))
                memcpy(pal, (void *) pi, sizeof(pal));
            else if (pf.dwRGBBitCount == 8) {
                HDC dc = GetDC(NULL);
                GetSystemPaletteEntries(dc, 0, 256, pal);
                ReleaseDC(NULL, dc);
            }
            *why = NULL;
            break;
        }
    }
    SetThreadPriority(thr, prio);
    SetPriorityClass(proc, cls);

    if (!*why && !(bmp = fb_to_bmp(copy, w, h, pitch, &pf, pal, size)))
        *why = "out of memory";
    free(copy);
    return bmp;
}

typedef HRESULT(WINAPI *pfn_ddcreate)(GUID *, LPDIRECTDRAW *, IUnknown *);

/* SHOTDD: lock the DirectDraw primary surface and read the frame buffer as it is.
   This sees what a full-screen Direct3D program shows, which GDI often does not. */
static void
cmd_shotdd(void)
{
    HMODULE             dll = LoadLibrary("DDRAW.DLL");
    pfn_ddcreate        create;
    LPDIRECTDRAW        dd = NULL;
    LPDIRECTDRAWSURFACE prim = NULL;
    DDSURFACEDESC       sd;
    HRESULT             hr;
    unsigned char      *buf = NULL;
    long                size;
    const char         *why;
    PALETTEENTRY        pal[256];

    if (!dll || !(create = (pfn_ddcreate) GetProcAddress(dll, "DirectDrawCreate"))) {
        reply("ERR no DirectDraw");
        return;
    }
    if ((hr = create(NULL, &dd, NULL)) != DD_OK) {
        reply("ERR DirectDrawCreate %08lx", hr);
        goto out;
    }
    if ((hr = IDirectDraw_SetCooperativeLevel(dd, NULL, DDSCL_NORMAL)) != DD_OK) {
        reply("ERR SetCooperativeLevel %08lx", hr);
        goto out;
    }
    memset(&sd, 0, sizeof(sd));
    sd.dwSize         = sizeof(sd);
    sd.dwFlags        = DDSD_CAPS;
    sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    if ((hr = IDirectDraw_CreateSurface(dd, &sd, &prim, NULL)) != DD_OK) {
        if (hr != DDERR_NOEXCLUSIVEMODE)
            reply("ERR CreateSurface %08lx", hr);
        else if ((buf = shot_exclusive(dd, &size, &why)) != NULL)
            reply_data(buf, size);
        else
            reply("ERR CreateSurface %08lx (exclusive mode; %s)", hr, why);
        goto out;
    }
    memset(&sd, 0, sizeof(sd));
    sd.dwSize = sizeof(sd);
    hr        = IDirectDrawSurface_Lock(prim, NULL, &sd, DDLOCK_WAIT | DDLOCK_READONLY | DDLOCK_SURFACEMEMORYPTR, NULL);
    if (hr == DDERR_SURFACELOST) {
        IDirectDrawSurface_Restore(prim);
        hr = IDirectDrawSurface_Lock(prim, NULL, &sd, DDLOCK_WAIT | DDLOCK_READONLY | DDLOCK_SURFACEMEMORYPTR, NULL);
    }
    if (hr != DD_OK) {
        reply("ERR Lock %08lx", hr);
        goto out;
    }
    if (sd.ddpfPixelFormat.dwRGBBitCount == 8) {
        HDC dc = GetDC(NULL);
        GetSystemPaletteEntries(dc, 0, 256, pal);
        ReleaseDC(NULL, dc);
    }
    buf = fb_to_bmp((unsigned char *) sd.lpSurface, sd.dwWidth, sd.dwHeight, sd.lPitch, &sd.ddpfPixelFormat, pal, &size);
    IDirectDrawSurface_Unlock(prim, NULL);
    if (buf)
        reply_data(buf, size);
    else
        reply("ERR out of memory");
out:
    free(buf);
    if (prim)
        IDirectDrawSurface_Release(prim);
    if (dd)
        IDirectDraw_Release(dd);
    if (dll)
        FreeLibrary(dll);
}

/* ---------------------------------------------------------------- files */

static void
cmd_get(char *path)
{
    HANDLE         h = CreateFile(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD          size, got;
    char           hdr[32];
    static char    blk[32768];
    if (h == INVALID_HANDLE_VALUE) {
        reply("ERR cannot open (%lu)", GetLastError());
        return;
    }
    size = GetFileSize(h, NULL);
    sprintf(hdr, "DATA %lu\n", size);
    send_all(hdr, (int) strlen(hdr));
    while (size > 0) {
        DWORD want = size > sizeof(blk) ? sizeof(blk) : size;
        if (!ReadFile(h, blk, want, &got, NULL) || !got) {
            memset(blk, 0, want); /* keep the stream in step; the file shrank */
            got = want;
        }
        if (send_all(blk, (int) got) < 0)
            break;
        size -= got;
    }
    CloseHandle(h);
}

/* PUT <size> <path>: the client sends exactly <size> bytes after the line. */
static void
cmd_put(char *args)
{
    DWORD       size = strtoul(next_word(&args), NULL, 10), put;
    char       *path = skip_ws(args);
    HANDLE      h;
    static char blk[32768];
    int         ok = 1;
    h = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        ok = 0;
    while (size > 0) { /* always drain the bytes, even when the file can't be written */
        DWORD want = size > sizeof(blk) ? sizeof(blk) : size;
        if (recv_all(blk, (int) want) < 0) {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
            g_cli = INVALID_SOCKET;
            return;
        }
        if (ok && (!WriteFile(h, blk, want, &put, NULL) || put != want))
            ok = 0;
        size -= want;
    }
    if (h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
    if (ok)
        reply("OK");
    else
        reply("ERR cannot write %s (%lu)", path, GetLastError());
}

static void
cmd_dir(char *pattern)
{
    WIN32_FIND_DATA fd;
    HANDLE          h = FindFirstFile(*pattern ? pattern : "*.*", &fd);
    tbuf_t          t = { 0 };
    char            line[MAX_PATH + 64];
    if (h != INVALID_HANDLE_VALUE) {
        do {
            sprintf(line, "%s\t%lu\t%s\r\n", (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? "D" : "F",
                    fd.nFileSizeLow, fd.cFileName);
            tb_add(&t, line);
        } while (FindNextFile(h, &fd));
        FindClose(h);
    }
    reply_data(t.p ? t.p : "", t.len);
    free(t.p);
}

/* ---------------------------------------------------------------- system */

static void
cmd_info(void)
{
    OSVERSIONINFO ov;
    DEVMODE       dm;
    HKEY          k;
    char          drv[256] = "?", dx[64] = "?";
    DWORD         n, type;

    ov.dwOSVersionInfoSize = sizeof(ov);
    GetVersionEx(&ov);
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    EnumDisplaySettings(NULL, ENUM_CURRENT_SETTINGS, &dm);
    /* The active adapter: EnumDisplayDevicesA (Windows 98 / 2000 on; looked up at
       run time, Windows 95 has none).  Else the first Display class key, which
       on a machine whose card was changed may name an old one. */
    {
        struct {
            DWORD cb;
            char  DeviceName[32], DeviceString[128];
            DWORD StateFlags;
            char  DeviceID[128], DeviceKey[128];
        } dd;
        typedef BOOL(WINAPI * edd_fn)(LPCSTR, DWORD, void *, DWORD);
        edd_fn edd = (edd_fn) GetProcAddress(GetModuleHandle("USER32.DLL"), "EnumDisplayDevicesA");
        DWORD  i;
        for (i = 0; edd && (i < 16); i++) {
            memset(&dd, 0, sizeof(dd));
            dd.cb = sizeof(dd);
            if (!edd(NULL, i, &dd, 0))
                break;
            if (dd.StateFlags & 4 /* DISPLAY_DEVICE_PRIMARY_DEVICE */) {
                strncpy(drv, dd.DeviceString, sizeof(drv) - 1);
                break;
            }
        }
    }
    if (!strcmp(drv, "?") && RegOpenKeyEx(HKEY_LOCAL_MACHINE, "System\\CurrentControlSet\\Services\\Class\\Display\\0000", 0, KEY_READ, &k)
        == ERROR_SUCCESS) {
        n = sizeof(drv);
        RegQueryValueEx(k, "DriverDesc", NULL, &type, (BYTE *) drv, &n);
        RegCloseKey(k);
    }
    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\DirectX", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        n = sizeof(dx);
        RegQueryValueEx(k, "Version", NULL, &type, (BYTE *) dx, &n);
        RegCloseKey(k);
    }
    reply("OK agent=%s os=%lu.%lu.%lu platform=%lu (%s) screen=%lux%lux%lu@%lu display=\"%s\" directx=%s",
          AGENT_VERSION, ov.dwMajorVersion, ov.dwMinorVersion, ov.dwBuildNumber & 0xffff, ov.dwPlatformId,
          ov.szCSDVersion, dm.dmPelsWidth, dm.dmPelsHeight, dm.dmBitsPerPel, dm.dmDisplayFrequency, drv, dx);
}

/* SETMODE <w> <h> <bpp> [hz] */
static void
cmd_setmode(char *args)
{
    DEVMODE dm;
    LONG    r;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize       = sizeof(dm);
    dm.dmPelsWidth  = strtoul(next_word(&args), NULL, 10);
    dm.dmPelsHeight = strtoul(next_word(&args), NULL, 10);
    dm.dmBitsPerPel = strtoul(next_word(&args), NULL, 10);
    dm.dmFields     = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    dm.dmDisplayFrequency = strtoul(next_word(&args), NULL, 10);
    if (dm.dmDisplayFrequency)
        dm.dmFields |= DM_DISPLAYFREQUENCY;
    r = ChangeDisplaySettings(&dm, CDS_UPDATEREGISTRY);
    if (r == DISP_CHANGE_SUCCESSFUL)
        reply("OK");
    else
        reply("ERR ChangeDisplaySettings %ld", r);
}

static void
cmd_exitwin(UINT how)
{
    reply("OK");
    agent_log("exitwindows %u", how);
    closesocket(g_cli);
    g_cli = INVALID_SOCKET;
    ExitWindowsEx(how | EWX_FORCE, 0);
}

static void
cmd_help(void)
{
    static const char help[] =
        "AUTH <token>                 first request on every connection\r\n"
        "PING | INFO | HELP | BYE | QUIT (stop the agent)\r\n"
        "RUN <cmdline>                start, reply OK <pid>\r\n"
        "RUNWAIT <ms> <cmdline>       start and wait (0 = forever), reply OK <exit code>\r\n"
        "KILL <pid> | PS\r\n"
        "WIN                          visible top-level windows: hwnd pid class title\r\n"
        "FOCUS <hwnd> | CLOSE <hwnd>\r\n"
        "KEY <vk> [down|up|press]     virtual-key code, decimal or 0x..\r\n"
        "TYPE <text>                  through the guest's keyboard layout\r\n"
        "MOVE <x> <y> | CLICK [left|right|middle] [click|double|down|up]\r\n"
        "SHOT                         screen through GDI, as a 24-bit BMP\r\n"
        "SHOTDD                       DirectDraw primary surface (full-screen 3D), BMP\r\n"
        "GET <path> | PUT <size> <path> | DIR <pattern> | DEL <path> | MKDIR <path>\r\n"
        "SETMODE <w> <h> <bpp> [hz] | REBOOT | SHUTDOWN | LOGOFF\r\n";
    reply_data(help, (long) sizeof(help) - 1);
}

/* ---------------------------------------------------------------- the loop */

static void
serve_client(void)
{
    char line[LINE_MAX_LEN];
    int  authed = 0;

    while (g_cli != INVALID_SOCKET && recv_line(line, sizeof(line)) >= 0) {
        char *args = line;
        char *cmd  = next_word(&args);
        args       = skip_ws(args);

        if (!*cmd)
            continue;
        if (!authed) {
            if (!stricmp(cmd, "AUTH") && g_token[0] && !strcmp(args, g_token)) {
                authed = 1;
                reply("OK w98agent %s", AGENT_VERSION);
            } else {
                agent_log("bad auth");
                reply("ERR auth");
                break;
            }
            continue;
        }
        if (!stricmp(cmd, "PING"))
            reply("OK pong");
        else if (!stricmp(cmd, "INFO"))
            cmd_info();
        else if (!stricmp(cmd, "HELP"))
            cmd_help();
        else if (!stricmp(cmd, "RUN"))
            cmd_run(args);
        else if (!stricmp(cmd, "RUNWAIT"))
            cmd_runwait(args);
        else if (!stricmp(cmd, "KILL"))
            cmd_kill(args);
        else if (!stricmp(cmd, "PS"))
            cmd_ps();
        else if (!stricmp(cmd, "WIN"))
            cmd_win();
        else if (!stricmp(cmd, "FOCUS"))
            cmd_winmsg(args, 0);
        else if (!stricmp(cmd, "CLOSE"))
            cmd_winmsg(args, WM_CLOSE);
        else if (!stricmp(cmd, "KEY"))
            cmd_key(args);
        else if (!stricmp(cmd, "TYPE"))
            cmd_type(args);
        else if (!stricmp(cmd, "MOVE"))
            cmd_move(args);
        else if (!stricmp(cmd, "CLICK"))
            cmd_click(args);
        else if (!stricmp(cmd, "SHOT"))
            cmd_shot();
        else if (!stricmp(cmd, "SHOTDD"))
            cmd_shotdd();
        else if (!stricmp(cmd, "GET"))
            cmd_get(args);
        else if (!stricmp(cmd, "PUT"))
            cmd_put(args);
        else if (!stricmp(cmd, "DIR"))
            cmd_dir(args);
        else if (!stricmp(cmd, "DEL"))
            reply(DeleteFile(args) ? "OK" : "ERR DeleteFile failed");
        else if (!stricmp(cmd, "MKDIR"))
            reply(CreateDirectory(args, NULL) ? "OK" : "ERR CreateDirectory failed");
        else if (!stricmp(cmd, "SETMODE"))
            cmd_setmode(args);
        else if (!stricmp(cmd, "REBOOT"))
            cmd_exitwin(EWX_REBOOT);
        else if (!stricmp(cmd, "SHUTDOWN"))
            cmd_exitwin(EWX_SHUTDOWN | EWX_POWEROFF);
        else if (!stricmp(cmd, "LOGOFF"))
            cmd_exitwin(EWX_LOGOFF);
        else if (!stricmp(cmd, "BYE")) {
            reply("OK bye");
            break;
        } else if (!stricmp(cmd, "QUIT")) {
            reply("OK quitting");
            g_quit = 1;
            break;
        } else
            reply("ERR unknown command %s", cmd);
    }
}

static void
load_config(const char *exedir)
{
    char  path[MAX_PATH], buf[64];
    sprintf(path, "%s\\w98agent.ini", exedir);
    GetPrivateProfileString("agent", "token", "", g_token, sizeof(g_token), path);
    GetPrivateProfileString("agent", "allow", "", g_allow, sizeof(g_allow), path);
    GetPrivateProfileString("agent", "port", "9898", buf, sizeof(buf), path);
    g_port = atoi(buf);
}

int WINAPI
WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    WSADATA            wsa;
    SOCKET             srv;
    struct sockaddr_in a;
    char               exedir[MAX_PATH], logpath[MAX_PATH], *p;
    int                one = 1;

    (void) inst;
    (void) prev;
    (void) cmdline;
    (void) show;
    GetModuleFileName(NULL, exedir, sizeof(exedir));
    if ((p = strrchr(exedir, '\\')) != NULL)
        *p = 0;
    sprintf(logpath, "%s\\w98agent.log", exedir);
    g_log = fopen(logpath, "a");
    load_config(exedir);
    if (!g_token[0]) {
        agent_log("no token in w98agent.ini; refusing to start");
        MessageBox(NULL, "w98agent: set token= in w98agent.ini first.", "w98agent", MB_OK | MB_ICONSTOP);
        return 1;
    }
    /* A second copy would only fail to bind; leave the first one running. */
    CreateMutex(NULL, FALSE, "w98agent-single");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;
    if (WSAStartup(MAKEWORD(1, 1), &wsa)) {
        agent_log("WSAStartup failed");
        return 1;
    }
    srv = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (char *) &one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family      = AF_INET;
    a.sin_port        = htons((u_short) g_port);
    a.sin_addr.s_addr = INADDR_ANY;
    if (bind(srv, (struct sockaddr *) &a, sizeof(a)) || listen(srv, 1)) {
        agent_log("bind/listen on %d failed (%d)", g_port, WSAGetLastError());
        return 1;
    }
    agent_log("w98agent %s listening on %d", AGENT_VERSION, g_port);
    while (!g_quit) {
        struct sockaddr_in from;
        int                flen = sizeof(from);
        g_cli = accept(srv, (struct sockaddr *) &from, &flen);
        if (g_cli == INVALID_SOCKET)
            continue;
        if (g_allow[0] && strcmp(inet_ntoa(from.sin_addr), g_allow)) {
            agent_log("refused %s", inet_ntoa(from.sin_addr));
            closesocket(g_cli);
            continue;
        }
        agent_log("client %s", inet_ntoa(from.sin_addr));
        serve_client();
        if (g_cli != INVALID_SOCKET)
            closesocket(g_cli);
        g_cli = INVALID_SOCKET;
    }
    closesocket(srv);
    WSACleanup();
    agent_log("stopped");
    return 0;
}
