/* v2kwin -- the Windows part of the V2100/V2200 kit, for the owner of a real card.

   Runs GDICHK, DDCHK, D3DCHK and GLCHK (tools/cardtest/win) from its own folder in three
   modes, puts the desktop back and packs RESULTS into V2KWIN.ZIP. It writes nothing outside
   its own folder and changes no setting for good. Every step is noted on disk before it starts:
   after a hang and a restart the program goes on behind the step that hung.

     V2KWIN          with its questions
     V2KWIN /AUTO    none (goes on by itself after a hang)                            */
#include "../cardtest/win/ct.h"

#define TITLE     "V2KWIN - Verite V2100 and V2200 test"
#define TOOL_MS   (15 * 60 * 1000) /* a tool that takes longer is stopped */
#define ANSWER_MS 15000

static char home[MAX_PATH]; /* the folder of this program, short name, no \ at the end */
static char res[MAX_PATH];
static char shown[MAX_PATH]; /* the folder as the person knows it */
static int  automatic;

static const char *const tools[4]    = { "GDICHK", "DDCHK", "D3DCHK", "GLCHK" };
static const int         depths[3]   = { 16, 8, 32 };
static const int         sizes[3][2] = { { 1024, 768 }, { 800, 600 }, { 640, 480 } };
static int               mode_w[3], mode_h[3]; /* 0: this depth is left out */

/* ---- asking ---- */
static int
ask(const char *text, UINT kind, int dflt)
{
    return automatic ? dflt : MessageBoxA(NULL, text, TITLE, kind | MB_TOPMOST | MB_SETFOREGROUND);
}
/* No answer (a picture nobody can see) counts as No. */
static void CALLBACK
no_answer(HWND w, UINT m, UINT_PTR id, DWORD t)
{
    HWND d = FindWindowA("#32770", TITLE);
    (void) w;
    (void) m;
    (void) id;
    (void) t;
    if (d)
        PostMessageA(d, WM_COMMAND, IDNO, 0);
}
static int
ask_seen(const char *text)
{
    UINT_PTR t;
    int      a;
    if (automatic)
        return 1;
    t = SetTimer(NULL, 0, ANSWER_MS, no_answer);
    a = ask(text, MB_YESNO | MB_ICONQUESTION, IDYES);
    KillTimer(NULL, t);
    return a == IDYES;
}

/* ---- the card and its driver ---- */
/* Windows 9x: what is there now. Enum\\PCI also remembers cards that were taken out. */
static int
card_live(void)
{
    char  name[64], v[256];
    HKEY  k, d;
    DWORD i, n, t;
    int   found = 0;
    if (RegOpenKeyExA(HKEY_DYN_DATA, "Config Manager\\Enum", 0, KEY_READ, &k) != ERROR_SUCCESS)
        return -1;
    for (i = 0; n = sizeof(name), RegEnumKeyExA(k, i, name, &n, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; i++) {
        if (RegOpenKeyExA(k, name, 0, KEY_READ, &d) != ERROR_SUCCESS)
            continue;
        memset(v, 0, sizeof(v));
        n = sizeof(v) - 1;
        if (RegQueryValueExA(d, "HardWareKey", NULL, &t, (BYTE *) v, &n) == ERROR_SUCCESS) {
            v[21] = 0; /* PCI\VEN_xxxx&DEV_xxxx */
            if (!lstrcmpiA(v, "PCI\\VEN_1163&DEV_2000"))
                found = 1;
        }
        RegCloseKey(d);
    }
    RegCloseKey(k);
    return found;
}
static int
card_present(void)
{
    static const char *const at[2] = { "Enum\\PCI", "SYSTEM\\CurrentControlSet\\Enum\\PCI" };
    char  name[256];
    HKEY  k;
    DWORD i, n;
    int   j, found = card_live();
    if (found >= 0)
        return found;
    for (j = found = 0; j < 2; j++) {
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, at[j], 0, KEY_READ, &k) != ERROR_SUCCESS)
            continue;
        for (i = 0; n = sizeof(name), RegEnumKeyExA(k, i, name, &n, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; i++) {
            name[17] = 0; /* VEN_xxxx&DEV_xxxx */
            if (!lstrcmpiA(name, "VEN_1163&DEV_2000"))
                found = 1;
        }
        RegCloseKey(k);
    }
    return found;
}
static void
log_value(HKEY k, const char *sub, const char *name)
{
    char  v[256];
    DWORD n = sizeof(v) - 1, t;
    HKEY  s = k;
    if (sub && RegOpenKeyExA(k, sub, 0, KEY_READ, &s) != ERROR_SUCCESS)
        return;
    memset(v, 0, sizeof(v));
    if (RegQueryValueExA(s, name, NULL, &t, (BYTE *) v, &n) == ERROR_SUCCESS && t == REG_SZ)
        ct_log("DRIVER   %s = %s", name, v);
    if (sub)
        RegCloseKey(s);
}
static int
is_verite(HKEY k)
{
    char  v[256];
    DWORD n = sizeof(v) - 1, t;
    int   i;
    memset(v, 0, sizeof(v));
    if (RegQueryValueExA(k, "MatchingDeviceId", NULL, &t, (BYTE *) v, &n) != ERROR_SUCCESS)
        return 0;
    CharUpperA(v);
    for (i = 0; v[i]; i++)
        if ((v[i] == 'V') && (v[i + 1] == 'E') && (v[i + 2] == 'N') && (v[i + 4] == '1') && (v[i + 5] == '1') && (v[i + 6] == '6')
            && (v[i + 7] == '3'))
            return 1;
    return 0;
}
static void
log_driver_keys(void)
{
    static const char *const at[2] = { "System\\CurrentControlSet\\Services\\Class\\Display",
                                       "SYSTEM\\CurrentControlSet\\Control\\Class\\{4D36E968-E325-11CE-BFC1-08002BE10318}" };
    char  name[64];
    HKEY  k, e;
    DWORD i, n;
    int   j;
    for (j = 0; j < 2; j++) {
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, at[j], 0, KEY_READ, &k) != ERROR_SUCCESS)
            continue;
        for (i = 0; n = sizeof(name), RegEnumKeyExA(k, i, name, &n, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; i++)
            if (RegOpenKeyExA(k, name, 0, KEY_READ, &e) == ERROR_SUCCESS) {
                if (!is_verite(e)) { /* a card that was in this computer before: none of our business */
                    RegCloseKey(e);
                    continue;
                }
                ct_log("DRIVER entry %s", name);
                log_value(e, NULL, "DriverDesc");
                log_value(e, NULL, "ProviderName");
                log_value(e, NULL, "DriverVersion");
                log_value(e, NULL, "DriverDate");
                log_value(e, NULL, "InfPath");
                log_value(e, "DEFAULT", "drv");
                log_value(e, "DEFAULT", "vdd");
                log_value(e, "DEFAULT", "Mode");
                log_value(e, "DEFAULT", "RefreshRate");
                RegCloseKey(e);
            }
        RegCloseKey(k);
    }
}
static void
log_files(const char *pattern)
{
    char             dir[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAA d;
    SYSTEMTIME       t;
    HANDLE           f;
    HMODULE          v = LoadLibraryA("VERSION.DLL");
    DWORD(WINAPI * size)(LPCSTR, LPDWORD)             = v ? (void *) GetProcAddress(v, "GetFileVersionInfoSizeA") : NULL;
    BOOL(WINAPI * info)(LPCSTR, DWORD, DWORD, LPVOID) = v ? (void *) GetProcAddress(v, "GetFileVersionInfoA") : NULL;
    BOOL(WINAPI * query)(LPCVOID, LPCSTR, LPVOID *, PUINT) = v ? (void *) GetProcAddress(v, "VerQueryValueA") : NULL;

    GetSystemDirectoryA(dir, sizeof(dir));
    wsprintfA(path, "%s\\%s", dir, pattern);
    f = FindFirstFileA(path, &d);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            char              ver[40];
            DWORD             n, z;
            UINT              l;
            void             *b;
            VS_FIXEDFILEINFO *x;
            ver[0] = 0;
            wsprintfA(path, "%s\\%s", dir, d.cFileName);
            if (size && info && query && (n = size(path, &z)) != 0 && (b = GlobalAlloc(GPTR, n)) != NULL) {
                if (info(path, 0, n, b) && query(b, "\\", (void **) &x, &l))
                    wsprintfA(ver, " version %d.%d.%d.%d", HIWORD(x->dwFileVersionMS), LOWORD(x->dwFileVersionMS),
                              HIWORD(x->dwFileVersionLS), LOWORD(x->dwFileVersionLS));
                GlobalFree(b);
            }
            FileTimeToSystemTime(&d.ftLastWriteTime, &t);
            ct_log("FILE  %s %d bytes %04d-%02d-%02d%s", d.cFileName, d.nFileSizeLow, t.wYear, t.wMonth, t.wDay, ver);
        } while (FindNextFileA(f, &d));
        FindClose(f);
    }
    if (v)
        FreeLibrary(v);
}
static void
log_machine(void)
{
    OSVERSIONINFOA ov;
    MEMORYSTATUS   ms;
    SYSTEM_INFO    si;
    DEVMODEA       dm;
    int            i;
    ov.dwOSVersionInfoSize = sizeof(ov);
    GetVersionExA(&ov);
    ct_log("INFO  Windows %d.%d build %d %s platform %d", ov.dwMajorVersion, ov.dwMinorVersion, ov.dwBuildNumber & 0xffff,
           ov.szCSDVersion, ov.dwPlatformId);
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatus(&ms);
    GetSystemInfo(&si);
    ct_log("INFO  memory %d KB, processor type %d level %d", ms.dwTotalPhys / 1024, si.dwProcessorType, si.wProcessorLevel);
    log_driver_keys();
    log_files("V2*.*");
    log_files("V1*.*");
    log_files("REND*.*");
    log_files("*VERITE*.*");
    log_files("RRED*.*");
    log_files("SPD3D*.*");
    log_files("DDRAW.DLL");
    log_files("D3DIM*.DLL");
    log_files("OPENGL32.DLL");
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    for (i = 0; EnumDisplaySettingsA(NULL, i, &dm); i++)
        ct_log("MODE  %dx%dx%d %d Hz", dm.dmPelsWidth, dm.dmPelsHeight, dm.dmBitsPerPel, dm.dmDisplayFrequency);
}

/* ---- modes: only for this session, nothing is written to the registry ---- */
static int
bpp_now(void)
{
    HDC dc = GetDC(NULL);
    int b  = GetDeviceCaps(dc, BITSPIXEL) * GetDeviceCaps(dc, PLANES);
    ReleaseDC(NULL, dc);
    return b;
}
static int
set_mode(int w, int h, int bpp)
{
    DEVMODEA dm;
    if ((GetSystemMetrics(SM_CXSCREEN) == w) && (GetSystemMetrics(SM_CYSCREEN) == h) && (bpp_now() == bpp))
        return 1;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize       = sizeof(dm);
    dm.dmFields     = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT;
    dm.dmPelsWidth  = w;
    dm.dmPelsHeight = h;
    dm.dmBitsPerPel = bpp;
    if (ChangeDisplaySettingsA(&dm, CDS_TEST) != DISP_CHANGE_SUCCESSFUL)
        return 0;
    if (ChangeDisplaySettingsA(&dm, 0) != DISP_CHANGE_SUCCESSFUL)
        return 0;
    Sleep(3000);
    return (GetSystemMetrics(SM_CXSCREEN) == w) && (bpp_now() == bpp);
}
static int
offered(int w, int h, int bpp)
{
    DEVMODEA dm;
    int      i;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    for (i = 0; EnumDisplaySettingsA(NULL, i, &dm); i++)
        if (((int) dm.dmPelsWidth == w) && ((int) dm.dmPelsHeight == h) && ((int) dm.dmBitsPerPel == bpp))
            return 1;
    return 0;
}

/* ---- what was begun and finished: "<begun> <finished>" and the three modes ---- */
static void
state_write(int begun, int finished)
{
    char   path[MAX_PATH], b[128];
    DWORD  n;
    HANDLE f;
    wsprintfA(path, "%s\\STATE.TXT", res);
    f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    n = wsprintfA(b, "%d %d %d %d %d %d %d %d \r\n", begun, finished, mode_w[0], mode_h[0], mode_w[1], mode_h[1], mode_w[2],
                  mode_h[2]);
    WriteFile(f, b, n, &n, NULL);
    FlushFileBuffers(f);
    CloseHandle(f);
    FlushFileBuffers(ct_logf);
}
static int
state_read(int *v)
{
    char   path[MAX_PATH], b[128];
    DWORD  n = 0;
    int    i = 0, got = 0;
    char  *p;
    HANDLE f;
    wsprintfA(path, "%s\\STATE.TXT", res);
    f = CreateFileA(path, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    ReadFile(f, b, sizeof(b) - 1, &n, NULL);
    CloseHandle(f);
    b[n] = 0;
    for (i = 0; i < 8; i++)
        v[i] = 0;
    for (i = 0, p = b; *p && (i < 8); p++) {
        if ((*p >= '0') && (*p <= '9')) {
            v[i] = v[i] * 10 + *p - '0';
            got  = 1;
        } else if (got) {
            i++;
            got = 0;
        }
    }
    return i == 8;
}

/* ---- V2KWIN.ZIP: deflate with the fixed codes, enough for flat test pictures ---- */
#define WIN   32768
#define HASHN 16384
static HANDLE         zf;
static DWORD          zpos;
static BYTE           zbuf[8192];
static int            zn;
static DWORD          bits, nbits, crctab[256];
static int           *head, *prev;

static void
zflush(void)
{
    DWORD n;
    if (zn)
        WriteFile(zf, zbuf, zn, &n, NULL);
    zn = 0;
}
static void
zbyte(BYTE b)
{
    if (zn == sizeof(zbuf))
        zflush();
    zbuf[zn++] = b;
    zpos++;
}
static void
z2(DWORD v)
{
    zbyte((BYTE) v);
    zbyte((BYTE) (v >> 8));
}
static void
z4(DWORD v)
{
    z2(v);
    z2(v >> 16);
}
static void
zbits(DWORD v, int n)
{
    bits |= v << nbits;
    nbits += n;
    while (nbits >= 8) {
        zbyte((BYTE) bits);
        bits >>= 8;
        nbits -= 8;
    }
}
static void
zcode(DWORD v, int n) /* Huffman codes go in from their top bit */
{
    DWORD r = 0;
    int   i;
    for (i = 0; i < n; i++)
        r |= ((v >> i) & 1) << (n - 1 - i);
    zbits(r, n);
}
static void
zsym(int s)
{
    if (s < 144)
        zcode(0x30 + s, 8);
    else if (s < 256)
        zcode(0x190 + s - 144, 9);
    else if (s < 280)
        zcode(s - 256, 7);
    else
        zcode(0xc0 + s - 280, 8);
}
static void
zmatch(int len, int dist)
{
    static const WORD lb[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163,
                                 195, 227, 258 };
    static const BYTE le[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    int               i, base, e;
    for (i = 28; lb[i] > len; i--)
        ;
    zsym(257 + i);
    zbits(len - lb[i], le[i]);
    for (i = 0, base = 1;; i++) {
        e = (i < 4) ? 0 : i / 2 - 1;
        if (dist < base + (1 << e))
            break;
        base += 1 << e;
    }
    zcode(i, 5);
    zbits(dist - base, e);
}
static void
zdeflate(const BYTE *p, int n)
{
    int i, j, k, h, tries, best, at;
    for (i = 0; i < HASHN; i++)
        head[i] = -1;
    bits = nbits = 0;
    zbits(3, 3); /* the last block, fixed codes */
    for (i = 0; i < n;) {
        best = at = 0;
        if (i + 3 <= n) {
            h = ((p[i] << 6) ^ (p[i + 1] << 3) ^ (p[i + 2] * 37)) & (HASHN - 1);
            for (j = head[h], tries = 32; (j >= 0) && (i - j < WIN) && tries; j = prev[j & (WIN - 1)], tries--) {
                for (k = 0; (k < 258) && (i + k < n) && (p[j + k] == p[i + k]); k++)
                    ;
                if (k > best) {
                    best = k;
                    at   = i - j;
                    if (k == 258)
                        break;
                }
            }
        }
        if (best < 3) {
            zsym(p[i]);
            best = 1;
        } else
            zmatch(best, at);
        for (; best; best--, i++)
            if (i + 3 <= n) {
                h                   = ((p[i] << 6) ^ (p[i + 1] << 3) ^ (p[i + 2] * 37)) & (HASHN - 1);
                prev[i & (WIN - 1)] = head[h];
                head[h]             = i;
            }
    }
    zsym(256);
    if (nbits)
        zbits(0, 8 - nbits);
}

typedef struct {
    char  name[64];
    DWORD crc, size, packed, at;
} zfile_t;
static zfile_t *zfiles;
static int      nzf;
#define MAXZ 600

static int
zadd(const char *path, const char *name)
{
    HANDLE   f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    zfile_t *z = &zfiles[nzf];
    BYTE    *b;
    DWORD    n, i, l, at, m;
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    if ((nzf == MAXZ) || (lstrlenA(name) >= (int) sizeof(z->name))) {
        CloseHandle(f);
        return 0;
    }
    n = GetFileSize(f, NULL);
    b = (BYTE *) GlobalAlloc(GPTR, n + 1);
    if (!b || !ReadFile(f, b, n, &l, NULL) || (l != n)) {
        if (b)
            GlobalFree(b);
        CloseHandle(f);
        return 0;
    }
    CloseHandle(f);
    lstrcpyA(z->name, name);
    z->size = n;
    z->crc  = 0xffffffff;
    for (i = 0; i < n; i++)
        z->crc = crctab[(z->crc ^ b[i]) & 0xff] ^ (z->crc >> 8);
    z->crc = ~z->crc;
    z->at  = zpos;
    l      = lstrlenA(name);
    z4(0x04034b50);
    z2(20);
    z2(0);
    z2(8);
    z2(0);
    z2(0x21);
    z4(z->crc);
    z4(0); /* the packed size, filled in below */
    z4(n);
    z2(l);
    z2(0);
    for (i = 0; i < l; i++)
        zbyte(name[i]);
    at = zpos;
    zdeflate(b, n);
    z->packed = zpos - at;
    GlobalFree(b);
    zflush();
    SetFilePointer(zf, z->at + 18, NULL, FILE_BEGIN);
    WriteFile(zf, &z->packed, 4, &m, NULL);
    SetFilePointer(zf, 0, NULL, FILE_END);
    nzf++;
    return 1;
}
static void
zdir(const char *dir, const char *prefix, int *missed)
{
    char             path[MAX_PATH], name[128];
    WIN32_FIND_DATAA d;
    HANDLE           f;
    wsprintfA(path, "%s\\*.*", dir);
    f = FindFirstFileA(path, &d);
    if (f == INVALID_HANDLE_VALUE)
        return;
    do {
        if (d.cFileName[0] == '.')
            continue;
        if (lstrlenA(prefix) + lstrlenA(d.cFileName) > 100) {
            ++*missed;
            continue;
        }
        wsprintfA(path, "%s\\%s", dir, d.cFileName);
        wsprintfA(name, "%s%s", prefix, d.cFileName);
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            lstrcatA(name, "/");
            zdir(path, name, missed);
        } else if (!zadd(path, name))
            ++*missed;
    } while (FindNextFileA(f, &d));
    FindClose(f);
}
static int
zip(int *missed)
{
    char  path[MAX_PATH];
    DWORD i, j, c, at, n;
    int   ok = 0;
    wsprintfA(path, "%s\\V2KWIN.ZIP", home);
    zf     = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    head   = (int *) GlobalAlloc(GPTR, HASHN * sizeof(int));
    prev   = (int *) GlobalAlloc(GPTR, WIN * sizeof(int));
    zfiles = (zfile_t *) GlobalAlloc(GPTR, MAXZ * sizeof(zfile_t));
    if ((zf == INVALID_HANDLE_VALUE) || !head || !prev || !zfiles)
        return 0;
    for (i = 0; i < 256; i++) {
        for (c = i, j = 0; j < 8; j++)
            c = (c & 1) ? (0xedb88320 ^ (c >> 1)) : (c >> 1);
        crctab[i] = c;
    }
    zdir(res, "", missed);
    at = zpos;
    for (i = 0; (int) i < nzf; i++) {
        zfile_t *z = &zfiles[i];
        z4(0x02014b50);
        z2(20);
        z2(20);
        z2(0);
        z2(8);
        z2(0);
        z2(0x21);
        z4(z->crc);
        z4(z->packed);
        z4(z->size);
        n = lstrlenA(z->name);
        z2(n);
        z2(0);
        z2(0);
        z2(0);
        z2(0);
        z4(0x20);
        z4(z->at);
        for (j = 0; j < n; j++)
            zbyte(z->name[j]);
    }
    n = zpos - at;
    z4(0x06054b50);
    z4(0);
    z2(nzf);
    z2(nzf);
    z4(n);
    z4(at);
    z2(0);
    zflush();
    ok = (GetFileSize(zf, NULL) == zpos) && nzf;
    CloseHandle(zf);
    return ok;
}

/* ---- the run ---- */
static void
run_step(int step)
{
    int                 d = step / 4, t = step % 4;
    char                cmd[2 * MAX_PATH], out[MAX_PATH];
    STARTUPINFOA        si;
    PROCESS_INFORMATION pi;
    DWORD               code = 0, t0;
    if (!mode_w[d]) {
        ct_log("STEP  %d %s at %d bpp: left out, no such mode", step, tools[t], depths[d]);
        return;
    }
    if (!set_mode(mode_w[d], mode_h[d], depths[d])) {
        ct_log("STEP  %d %s: the mode %dx%dx%d was refused", step, tools[t], mode_w[d], mode_h[d], depths[d]);
        return;
    }
    wsprintfA(out, "%s\\%dBPP", res, depths[d]);
    CreateDirectoryA(out, NULL);
    wsprintfA(cmd, "%s\\%s.EXE /Q /OUT=%s", home, tools[t], out);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    t0    = GetTickCount();
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, home, &si, &pi)) {
        ct_log("STEP  %d %s did not start (error %d)", step, tools[t], GetLastError());
        return;
    }
    if (WaitForSingleObject(pi.hProcess, TOOL_MS) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 99);
        WaitForSingleObject(pi.hProcess, 5000);
        ct_log("STEP  %d %s %dx%dx%d stopped: it took too long", step, tools[t], mode_w[d], mode_h[d], depths[d]);
    } else {
        GetExitCodeProcess(pi.hProcess, &code);
        ct_log("STEP  %d %s %dx%dx%d done, exit %d, %d s", step, tools[t], mode_w[d], mode_h[d], depths[d], code,
               (GetTickCount() - t0) / 1000);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}
/* Goes through the modes with the person before anything else, so that the rest needs nobody. */
static void
choose_modes(void)
{
    int  d, s;
    char q[200];
    for (d = 0; d < 3; d++) {
        mode_w[d] = mode_h[d] = 0;
        for (s = 0; s < 3; s++) {
            if (!offered(sizes[s][0], sizes[s][1], depths[d]))
                continue;
            if (!set_mode(sizes[s][0], sizes[s][1], depths[d])) {
                ct_log("INFO  %dx%dx%d refused", sizes[s][0], sizes[s][1], depths[d]);
                continue;
            }
            wsprintfA(q, "This is %d x %d in %d-bit colour.\n\nCan you see a steady picture?\n\n(No answer in 15 seconds counts as No.)",
                      sizes[s][0], sizes[s][1], depths[d]);
            if (ask_seen(q)) {
                mode_w[d] = sizes[s][0];
                mode_h[d] = sizes[s][1];
                break;
            }
            ct_log("INFO  %dx%dx%d: not seen by the person", sizes[s][0], sizes[s][1], depths[d]);
        }
        ct_log("INFO  %d bpp is tested at %dx%d", depths[d], mode_w[d], mode_h[d]);
    }
}

void WINAPI
entry(void)
{
    char  path[MAX_PATH], text[700];
    int   w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN), b = bpp_now();
    int   st[8], i, first = 0, missed = 0, ok;
    DWORD n;
    HWND  wait;

    automatic = ct_flag("/AUTO");
    GetModuleFileNameA(NULL, path, sizeof(path));
    for (i = lstrlenA(path); i && (path[i] != '\\'); i--)
        ;
    path[i] = 0;
    lstrcpyA(shown, path);
    if (!GetShortPathNameA(path, home, sizeof(home)))
        lstrcpyA(home, path);
    if (lstrlenA(home) && (home[lstrlenA(home) - 1] == '\\'))
        home[lstrlenA(home) - 1] = 0;
    wsprintfA(res, "%s\\RESULTS", home);

    if (!card_present()) {
        ask("There is no Verite V2100 or V2200 in this computer, so there is nothing for this program to do.\n\nNothing was "
            "changed. Thank you for trying!", MB_OK | MB_ICONINFORMATION, IDOK);
        ExitProcess(1);
    }
    if (!offered(640, 480, 16)) {
        ask("There is a Verite card here, but Windows does not use its own driver yet. Please install the card's driver, restart and "
            "try again.\n\nNothing was changed.", MB_OK | MB_ICONINFORMATION, IDOK);
        ExitProcess(4);
    }
    for (i = 0; i < 4; i++) {
        wsprintfA(path, "%s\\%s.EXE", home, tools[i]);
        if (GetFileAttributesA(path) == 0xffffffff) {
            wsprintfA(text, "%s.EXE is missing. Please unpack the whole kit into one folder and start V2KWIN there.", tools[i]);
            ask(text, MB_OK | MB_ICONSTOP, IDOK);
            ExitProcess(2);
        }
    }
    CreateDirectoryA(res, NULL);
    ok = state_read(st) && (st[0] <= 12) && (st[1] < 12);
    if (ok && (st[0] > st[1])) { /* begun, never finished */
        wsprintfA(text, "The last run stopped in %s, in %d-bit colour.\n\nGo on after it?  (No starts again from the beginning.)",
                  tools[(st[0] - 1) % 4], depths[(st[0] - 1) / 4]);
        i = ask(text, MB_YESNOCANCEL | MB_ICONQUESTION, IDYES);
        if (i == IDCANCEL)
            ExitProcess(0);
        if (i == IDYES) {
            first = st[0];
            for (i = 0; i < 3; i++) {
                mode_w[i] = st[2 + 2 * i];
                mode_h[i] = st[3 + 2 * i];
            }
        }
    }
    if (!first && (ask("Thank you for helping!\n\nThis program tests how your card draws, in three colour depths. It takes about 5 "
                       "minutes. The screen changes size and shows many test pictures.\n\nPlease close your other programs first, and "
                       "leave the mouse and keyboard alone while it runs, after three short questions at the start.\n\nYour desktop's "
                       "settings are put back at the end. Start?", MB_OKCANCEL | MB_ICONINFORMATION, IDOK) != IDOK))
        ExitProcess(0);

    wsprintfA(path, "%s\\V2KWIN.LOG", res);
    ct_logf = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, first ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (ct_logf == INVALID_HANDLE_VALUE) {
        ask("The results can't be written here. Please copy the kit's folder to the hard disk and start V2KWIN from there.",
            MB_OK | MB_ICONSTOP, IDOK);
        ExitProcess(3);
    }
    SetFilePointer(ct_logf, 0, NULL, FILE_END);
    if (first)
        ct_log("STEP  %d %s HUNG: the computer was restarted, going on after it", first - 1, tools[(first - 1) % 4]);
    else {
        ct_log("V2KWIN 1.0");
        log_machine();
        ct_log("INFO  desktop %dx%dx%d", w, h, b);
        FlushFileBuffers(ct_logf);
        choose_modes();
    }
    for (i = first; i < 12; i++) {
        state_write(i + 1, i);
        run_step(i);
        state_write(i + 1, i + 1);
    }
    ok = set_mode(w, h, b);
    ChangeDisplaySettingsA(NULL, 0); /* what the registry says, as it was */
    ct_log("INFO  desktop put back: %s", ok ? "yes" : "from the registry");
    ct_log("END");
    CloseHandle(ct_logf);
    ct_logf = INVALID_HANDLE_VALUE;
    wait    = CreateWindowExA(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, "STATIC", "\r\n  Packing the results, please wait. This can take some minutes.",
                              WS_POPUP | WS_VISIBLE | WS_BORDER, (w - 420) / 2, (h - 60) / 2, 420, 60, NULL, NULL,
                              GetModuleHandleA(NULL), NULL);
    UpdateWindow(wait);
    ok = zip(&missed);
    DestroyWindow(wait);
    n       = zpos / 1024;
    if (ok && !missed)
        wsprintfA(text, "Done, thank you!\n\nPlease send this file (%d KB):\n%s\\V2KWIN.ZIP\n\nand the name printed on the card, if you "
                        "know it.", n, shown);
    else
        wsprintfA(text, "Done, thank you!\n\nThe results could not all be packed (is the disk full?). Please send this whole folder:\n%s\\RESULTS",
                  shown);
    ask(text, MB_OK | MB_ICONINFORMATION, IDOK);
    ExitProcess(0);
}
