/* TTXTEST: drive Hauppauge's WinText.dll (SAA5246A teletext, WinTV-Prism) and show
   what it reads. Win16 (Open Watcom: build.sh); run it beside WINTEXT.DLL.
     TTXTEST [page [ms]]   page in hex digits (default 100); ms: how long to go on
                           receiving after the page is found (default 100), so the
                           rows that follow its header are in when it is read */
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef BYTE (FAR PASCAL *GETSTATUS)(void);
typedef void (FAR PASCAL *VOIDFN)(void);
typedef int  (FAR PASCAL *FOUNDFN)(void);
typedef void (FAR PASCAL *REQFN)(int);
typedef void (FAR PASCAL *READFN)(BYTE FAR *);

static BYTE page[1200];
static char msg[2600];

int PASCAL WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show)
{
    HINSTANCE lib = LoadLibrary("WINTEXT.DLL");
    GETSTATUS st; VOIDFN init, clr; FOUNDFN found; REQFN req; READFN rd;
    BYTE s1, s2; int f1, f2, i, n, r, pg, w; DWORD tf;
    DWORD t;
    MSG m;

    if ((UINT) lib < 32) { MessageBox(0, "WINTEXT.DLL not loaded", "TTXTEST", MB_OK); return 1; }
    st    = (GETSTATUS) GetProcAddress(lib, "WTXT_GETSTATUS");
    init  = (VOIDFN) GetProcAddress(lib, "WTXT_INITIALIZE");
    clr   = (VOIDFN) GetProcAddress(lib, "WTXT_CLEARMEMORY");
    found = (FOUNDFN) GetProcAddress(lib, "WTXT_FOUND");
    req   = (REQFN) GetProcAddress(lib, "WTXT_REQUESTPAGE");
    rd    = (READFN) GetProcAddress(lib, "WTXT_READPAGE");
    if (!st || !init || !clr || !found || !req || !rd) { MessageBox(0, "export missing", "TTXTEST", MB_OK); return 1; }
    s1 = st();
    init();
    clr();
    pg = 0x100;
    w  = 100;
    if (cmd && cmd[0]) {
        pg = 0;
        for (i = 0; cmd[i] && (cmd[i] != ' ') && (i < 3); i++)
            pg = (pg << 4) | ((cmd[i] >= 'a') ? (cmd[i] - 'a' + 10) : ((cmd[i] >= 'A') ? (cmd[i] - 'A' + 10) : (cmd[i] - '0')));
        while (cmd[i] && (cmd[i] != ' ')) i++;
        while (cmd[i] == ' ') i++;
        if (cmd[i]) {
            w = 0;
            for (; (cmd[i] >= '0') && (cmd[i] <= '9'); i++)
                w = w * 10 + (cmd[i] - '0');
        }
    }
    req(pg);
    f1 = found();
    t = GetTickCount();
    while ((GetTickCount() - t < 5000) && !found())
        if (PeekMessage(&m, 0, 0, 0, PM_REMOVE)) DispatchMessage(&m);
    tf = GetTickCount() - t;
    t = GetTickCount();
    while (GetTickCount() - t < (DWORD) w)
        if (PeekMessage(&m, 0, 0, 0, PM_REMOVE)) DispatchMessage(&m);
    f2 = found();
    s2 = st();
    _fmemset(page, 0, sizeof(page));
    rd(page);
    n = sprintf(msg, "page %X: status %02X then %02X (ROM %u, 525 %u, data %u, video %u)\nfound %d, then %d after %lu ms, read %d ms later\n",
                pg, s1, s2, (s2 >> 2) & 31, s2 >> 7, (s2 >> 1) & 1, s2 & 1, f1, f2, tf, w);
    for (r = 0; r < 24; r++) {
        n += sprintf(msg + n, "%02d ", r);
        for (i = 0; i < 40; i++) {
            BYTE c = page[r * 40 + i] & 0x7f;
            msg[n++] = (c >= 32 && c < 127) ? c : ' ';
        }
        msg[n++] = '\n';
    }
    n += sprintf(msg + n, "row 25:");
    for (i = 0; i < 24; i++) n += sprintf(msg + n, " %02X", page[1000 + i]);
    MessageBox(0, msg, "TTXTEST", MB_OK);
    FreeLibrary(lib);
    return 0;
}
