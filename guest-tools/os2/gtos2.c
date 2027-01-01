/*
 * Beige Guest Tools -- OS/2 agent (GTOS2.EXE), OS/2 Warp 3 and later,
 * eComStation and ArcaOS.
 *
 * Moves the Presentation Manager pointer to where the host pointer is, so
 * the emulator needs no mouse capture, and shares clipboard text both ways,
 * like the Windows agents. It sits minimized; its window turns the
 * features on and off. The channel is described in guest_tools_proto.h; the
 * emulator opens its ports to programs, so there is no driver.
 *
 * PM's pointer is not the one of a full-screen Win-OS/2 session: the Windows
 * 3.x agent runs in there, installed along with this one, and this one leaves
 * it the channel while such a session is in front (GT_PORT_TURN).
 *
 *   GTOS2 /install     copy to \OS2 on the boot drive, start with the desktop
 *   GTOS2 /uninstall   stop it and remove it
 *   GTOS2 /quiet       no messages
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#define INCL_DOS
#define INCL_DOSERRORS
#define INCL_WIN
#include <os2.h>
#include <uconv.h>
#include <conio.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "guest_tools_proto.h"
#include "guest_tools_version.h"

#define AGENT_TITLE  "Beige Guest Tools"
#define AGENT_CLASS  "GTBeige"
#define AGENT_EXE    "GTOS2.EXE"
#define AGENT_OBJECT "<BEIGE_GUEST_TOOLS>"
#define AGENT_SHARED "\\SHAREMEM\\BEIGEGT"

#define IDR_AGENT    1

/* Window menu commands (below 0x8000, where PM's SC_* start). */
#define ID_POINTER   0x0100
#define ID_CLIPBOARD 0x0101
#define ID_ABOUT     0x0102
#define ID_VERSION   0x103

#define WM_GT_POLL   (WM_USER + 1)

#define TIMER_CLIP   1

#define CLIP_MAX     (GT_CLIP_MAX_BYTES / 2) /* characters */

#define POLL_FAST_MS 10 /* the host pointer is over the display */
#define POLL_SLOW_MS 50
#define DRAG_DROP_MS 2000 /* the arrow may stay hidden this long after a drag's button */

#define ASIDE_NO     0
#define ASIDE_YES    1 /* a full-screen DOS or Win-OS/2 session's agent has the channel */
#define ASIDE_BACK   2 /* ours again; from here up, waiting for that one to stop */
#define ASIDE_END    6

static HAB            hab;
static HMQ            hmq;
static HWND           hwnd;
static HWND           hframe;
static HWND          *shared_hwnd;
static int            opt_pointer   = 1;
static int            opt_clipboard = 1;
static ULONG          host_features;
static USHORT         last_x        = 0xffff;
static USHORT         last_y        = 0xffff;
static ULONG          last_seq;
static int            have_seq;
static int            moved;
static int            turns;      /* the emulator has GT_PORT_TURN */
static int            aside;      /* ASIDE_* */
static int            clip_dirty; /* the clipboard changed while aside */
static volatile int   poll_fast;
static volatile int   poll_pending;
static volatile int   stopping;

/* The clipboard text last exchanged with the host (Unicode). */
static USHORT        *last_text;
static ULONG          last_chars;

/* ---- Text conversion (OS/2's Unicode services, loaded when there) ------ */

typedef int (APIENTRY *map_cp_t)(ULONG, UniChar *, size_t);
typedef int (APIENTRY *create_t)(UniChar *, UconvObject *);
typedef int (APIENTRY *to_ucs_t)(UconvObject, void **, size_t *, UniChar **, size_t *, size_t *);
typedef int (APIENTRY *from_ucs_t)(UconvObject, UniChar **, size_t *, void **, size_t *, size_t *);

static UconvObject uconv;
static to_ucs_t    uni_to_ucs;
static from_ucs_t  uni_from_ucs;

static void
conv_init(void)
{
    static const char modifiers[] = "@map=cdra,path=no";
    HMODULE           mod;
    map_cp_t          map_cp;
    create_t          create;
    UniChar           name[64];
    int               n = 0;
    int               i;

    if (DosLoadModule(NULL, 0, "UCONV", &mod) != NO_ERROR)
        return;
    if ((DosQueryProcAddr(mod, 0, "UniMapCpToUcsCp", (PFN *) &map_cp) != NO_ERROR) ||
        (DosQueryProcAddr(mod, 0, "UniCreateUconvObject", (PFN *) &create) != NO_ERROR) ||
        (DosQueryProcAddr(mod, 0, "UniUconvToUcs", (PFN *) &uni_to_ucs) != NO_ERROR) ||
        (DosQueryProcAddr(mod, 0, "UniUconvFromUcs", (PFN *) &uni_from_ucs) != NO_ERROR))
        return;
    memset(name, 0, sizeof(name));
    /* CF_TEXT is in the code page of the queue that reads or writes it. */
    if (map_cp(WinQueryCp(hmq), name, 32) != ULS_SUCCESS)
        return;
    while (name[n])
        n++;
    for (i = 0; modifiers[i]; i++)
        name[n + i] = modifiers[i];
    if (create(name, &uconv) != ULS_SUCCESS)
        uconv = NULL;
}

/* Both stop at the end of either buffer and return what they wrote. */
static ULONG
text_to_ucs(const char *src, ULONG bytes, USHORT *dst, ULONG room)
{
    void    *in       = (void *) src;
    UniChar *out      = (UniChar *) dst;
    size_t   in_left  = bytes;
    size_t   out_left = room;

    while (in_left && out_left) {
        size_t subst  = 0;
        size_t before = in_left;

        if ((uconv != NULL) &&
            (uni_to_ucs(uconv, &in, &in_left, &out, &out_left, &subst) == ULS_SUCCESS) &&
            (in_left != before))
            continue;
        if (!in_left || !out_left)
            break;
        *out++ = (*(UCHAR *) in < 0x80) ? *(UCHAR *) in : '?';
        in = (char *) in + 1;
        in_left--;
        out_left--;
    }
    return room - out_left;
}

static ULONG
ucs_to_text(const USHORT *src, ULONG chars, char *dst, ULONG room)
{
    UniChar *in       = (UniChar *) src;
    void    *out      = dst;
    size_t   in_left  = chars;
    size_t   out_left = room;

    while (in_left && out_left) {
        size_t subst  = 0;
        size_t before = in_left;

        if ((uconv != NULL) &&
            (uni_from_ucs(uconv, &in, &in_left, &out, &out_left, &subst) == ULS_SUCCESS) &&
            (in_left != before))
            continue;
        if (!in_left || !out_left)
            break;
        *(char *) out = (*in < 0x80) ? (char) *in : '?';
        out           = (char *) out + 1;
        in++;
        in_left--;
        out_left--;
    }
    return room - out_left;
}

/* ---- The channel ------------------------------------------------------- */

static void
put_word(USHORT w)
{
    outpw(GT_PORT_DATA, w);
}

static void
put_dword(ULONG d)
{
    outpd(GT_PORT_DATA, d);
}

static USHORT
get_word(void)
{
    return (USHORT) inpw(GT_PORT_DATA);
}

static ULONG
get_dword(void)
{
    return inpd(GT_PORT_DATA);
}

static ULONG
command(UCHAR cmd)
{
    outp(GT_PORT_CMD, cmd);
    return get_dword();
}

static void
host_log(const char *text)
{
    while (*text)
        outp(GT_PORT_DATA, *text++);
    command(GT_CMD_LOG);
}

/* Without the tools the ports are closed: reading them traps. */
static jmp_buf probe_jmp;

static ULONG APIENTRY
probe_handler(PEXCEPTIONREPORTRECORD rep, PEXCEPTIONREGISTRATIONRECORD reg,
              PCONTEXTRECORD ctx, PVOID disp)
{
    (void) reg;
    (void) ctx;
    (void) disp;
    if ((rep->ExceptionNum == XCPT_PRIVILEGED_INSTRUCTION) ||
        (rep->ExceptionNum == XCPT_ACCESS_VIOLATION))
        longjmp(probe_jmp, 1);
    return XCPT_CONTINUE_SEARCH;
}

static int
gt_present(void)
{
    EXCEPTIONREGISTRATIONRECORD reg;
    volatile int                found = 0;

    memset(&reg, 0, sizeof(reg));
    reg.ExceptionHandler = probe_handler;
    DosSetExceptionHandler(&reg);
    if (setjmp(probe_jmp) == 0)
        found = (inpd(GT_PORT_CMD) == GT_MAGIC);
    DosUnsetExceptionHandler(&reg);
    return found;
}

static int
gt_hello(void)
{
    put_word(GT_PROTO_VERSION);
    put_word(GT_OS_OS2);
    put_dword(GT_CAP_POINTER | GT_CAP_CLIPBOARD);
    put_dword(GT_TOOLS_VERSION);
    if (command(GT_CMD_HELLO) != GT_OK)
        return 0;
    get_dword();
    host_features = get_dword();
    return 1;
}

/* ---- Clipboard --------------------------------------------------------- */

static int
same_as_last(const USHORT *text, ULONG chars)
{
    return (last_text != NULL) && (chars == last_chars) &&
           (memcmp(text, last_text, chars * 2) == 0);
}

static void
remember(USHORT *text, ULONG chars)
{
    free(last_text);
    last_text  = text;
    last_chars = chars;
}

static void
guest_clipboard_changed(void)
{
    char   *clip;
    char   *copy = NULL;
    USHORT *text;
    ULONG   bytes = 0;
    ULONG   n;
    ULONG   i;
    ULONG   o = 0;

    if (aside) {
        clip_dirty = 1;
        return;
    }
    if (!opt_clipboard || !(host_features & GT_FEAT_CLIP_OUT))
        return;
    if (!WinOpenClipbrd(hab))
        return;
    clip = (char *) WinQueryClipbrdData(hab, CF_TEXT);
    if (clip != NULL) {
        while ((bytes < CLIP_MAX) && clip[bytes])
            bytes++;
        copy = malloc(bytes + 1);
        if (copy != NULL)
            memcpy(copy, clip, bytes);
    }
    WinCloseClipbrd(hab);
    if (copy == NULL)
        return;

    text = malloc((bytes + 1) * 2);
    if (text == NULL) {
        free(copy);
        return;
    }
    n = text_to_ucs(copy, bytes, text, bytes);
    free(copy);
    for (i = 0; i < n; i++) { /* CR LF -> LF */
        if ((text[i] == '\r') && (i + 1 < n) && (text[i + 1] == '\n'))
            continue;
        text[o++] = text[i];
    }
    if (!o || same_as_last(text, o)) {
        free(text);
        return;
    }

    put_dword(GT_CLIP_TEXT);
    put_dword(o * 2);
    for (i = 0; i < o; i++)
        put_word(text[i]);
    command(GT_CMD_CLIP_SET);
    remember(text, o);
}

static void
host_clipboard_changed(void)
{
    ULONG   format;
    ULONG   bytes;
    ULONG   chars;
    ULONG   lines = 0;
    ULONG   i;
    ULONG   o;
    USHORT *text;
    USHORT *crlf;
    char   *clip;

    if (!opt_clipboard || !(host_features & GT_FEAT_CLIP_IN))
        return;
    if (command(GT_CMD_CLIP_GET) != GT_OK)
        return;
    format = get_dword();
    bytes  = get_dword();
    if ((format != GT_CLIP_TEXT) || (bytes < 2))
        return;
    chars = bytes / 2;
    if (chars > CLIP_MAX)
        chars = CLIP_MAX;

    text = malloc(chars * 2);
    if (text == NULL)
        return;
    for (i = 0; i < chars; i++) {
        text[i] = get_word();
        lines += (text[i] == '\n');
    }
    if (same_as_last(text, chars)) {
        free(text);
        return;
    }

    /* LF -> CR LF, Unicode -> the code page (up to 4 bytes a character). */
    crlf = malloc((chars + lines) * 2);
    if (crlf == NULL) {
        free(text);
        return;
    }
    for (i = 0, o = 0; i < chars; i++) {
        if (text[i] == '\n')
            crlf[o++] = '\r';
        crlf[o++] = text[i];
    }
    if (DosAllocSharedMem((PPVOID) &clip, NULL, o * 4 + 1,
                          PAG_COMMIT | PAG_READ | PAG_WRITE | OBJ_GIVEABLE) == NO_ERROR) {
        clip[ucs_to_text(crlf, o, clip, o * 4)] = 0;
        remember(text, chars); /* before the viewer message comes back */
        if (WinOpenClipbrd(hab)) {
            WinEmptyClipbrd(hab);
            if (!WinSetClipbrdData(hab, (ULONG) clip, CF_TEXT, CFI_POINTER))
                DosFreeMem(clip);
            WinCloseClipbrd(hab);
        } else
            DosFreeMem(clip);
    } else
        free(text);
    free(crlf);
}

/* ---- Pointer ----------------------------------------------------------- */

#define FULL_OTHER 1
#define FULL_DOS   2 /* DOS, Win-OS/2 perhaps: both may be listed as PROG_VDM */

/* Whether a session has the whole screen, by its entry in the switch list. Its
   type changes when Alt+Home puts a DOS window on the whole screen or back,
   and the session's number doesn't: so the list is read again now and then. */
#define LIST_MS 200

static int
session_full_screen(ULONG session)
{
    static ULONG last      = 0xffffffff;
    static int   last_full = 0;
    static ULONG last_time = 0;
    ULONG        now       = 0;
    ULONG        count;
    ULONG        bytes;
    ULONG        i;
    SWBLOCK     *list;

    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &now, sizeof(now));
    if ((session == last) && ((now - last_time) < LIST_MS))
        return last_full;
    last_time = now;

    /* Remembered only once it is found: a new session comes to the front
       before it is in the list. */
    last      = 0xffffffff;
    last_full = 0;
    count     = WinQuerySwitchList(hab, NULL, 0) + 4;
    bytes     = sizeof(ULONG) + count * sizeof(SWENTRY);
    list      = malloc(bytes);
    if (list == NULL)
        return 0;
    count = WinQuerySwitchList(hab, list, bytes);
    for (i = 0; i < count; i++) {
        if (list->aswentry[i].swctl.idSession != session)
            continue;
        last = session;
        switch (list->aswentry[i].swctl.bProgType) {
            case PROG_FULLSCREEN:
                last_full = FULL_OTHER;
                break;
            case PROG_VDM:
            case PROG_31_ENH:
            case PROG_31_STD:
                last_full = FULL_DOS;
                break;
        }
    }
    free(list);
    return last_full;
}

/* WinGetPhysKeyState() knows nothing of the mouse's buttons. */
static int
button_down(void)
{
    return ((WinGetKeyState(HWND_DESKTOP, VK_BUTTON1) | WinGetKeyState(HWND_DESKTOP, VK_BUTTON2) |
             WinGetKeyState(HWND_DESKTOP, VK_BUTTON3)) & 0x8000) != 0;
}

/* A full-screen session (DOS, Win-OS/2, OS/2) has the mouse to itself, and
   so has a program that hides the pointer (a DOS window that took it). The
   foreground session is 1 for all of PM by the book, but newer kernels give
   the windowed session's own number. */
static int
front_full_screen(ULONG *number)
{
    ULONG session = 1;

    if (DosQuerySysInfo(QSV_FOREGROUND_FS_SESSION, QSV_FOREGROUND_FS_SESSION,
                        &session, sizeof(session)) == NO_ERROR) {
        session &= 0xff; /* ArcaOS sets a bit above the number for full screen */
        *number = session;
        if (session != 1)
            return session_full_screen(session);
    }
    return 0;
}

static int
pointer_free(int following, int full)
{
    static int   dragging;
    static ULONG drag_time;
    ULONG        now = 0;

    if (full)
        return 0;
    if (WinQuerySysValue(HWND_DESKTOP, SV_POINTERLEVEL) == 0) {
        dragging = 0;
        return 1;
    }
    /* PM's own drag and drop hides the arrow and draws it with the icon: hidden
       since a button went down while it followed, it still does, and for a
       moment after the button, for the drop. */
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &now, sizeof(now));
    if (following && button_down()) {
        drag_time = now;
        dragging  = 1;
    }
    return following && dragging && ((now - drag_time) < DRAG_DROP_MS);
}

/* Whether the channel is the session's agent's now (in a plain DOS session
   nobody takes it, and the emulator captures the mouse). Its last POLL may be half
   done when the session leaves the front: it gets a few ticks to end it. */
static int
stand_aside(int full, ULONG session)
{
    static USHORT turn;

    if (full == FULL_DOS) {
        if (aside == ASIDE_NO) {
            put_dword(0);
            command(GT_CMD_POLL);
        }
        if ((aside != ASIDE_YES) || (turn != (GT_TURN_SESSION | session))) {
            turn = (USHORT) (GT_TURN_SESSION | session);
            outpw(GT_PORT_TURN, turn);
        }
        aside = ASIDE_YES;
        return 1;
    }
    if (aside == ASIDE_NO)
        return 0;
    if (aside == ASIDE_YES)
        outpw(GT_PORT_TURN, GT_TURN_OS2);
    if (++aside < ASIDE_END)
        return 1;
    aside = ASIDE_NO;
    gt_hello();
    last_x = last_y = 0xffff;
    have_seq        = 0;
    if (clip_dirty) {
        clip_dirty = 0;
        guest_clipboard_changed();
    }
    return 0;
}

static void
poll(void)
{
    static int following;
    ULONG      session = 1;
    int        full    = front_full_screen(&session);
    int        follow  = opt_pointer && pointer_free(following, full);
    ULONG  status;
    ULONG  flags;
    ULONG  seq;
    USHORT x;
    USHORT y;

    following = follow;
    if (turns && stand_aside(full, session)) {
        poll_fast = 0;
        return;
    }
    put_dword(follow ? (GT_STATE_POINTER | (moved ? GT_STATE_NUDGE : 0)) : 0);
    moved  = 0;
    status = command(GT_CMD_POLL);
    if (status != GT_OK) {
        if (status == GT_ERR_NO_AGENT) {
            gt_hello();
            last_x = last_y = 0xffff;
            have_seq        = 0;
        }
        poll_fast = 0;
        return;
    }
    flags = get_dword();
    x     = get_word();
    y     = get_word();
    seq   = get_dword();

    if (follow && (flags & GT_POLL_POINTER) && (flags & GT_POLL_INSIDE)) {
        if ((x != last_x) || (y != last_y)) {
            LONG cx = WinQuerySysValue(HWND_DESKTOP, SV_CXSCREEN);
            LONG cy = WinQuerySysValue(HWND_DESKTOP, SV_CYSCREEN);

            /* PM counts lines from the bottom. The arrow itself is only drawn
               when the mouse interrupts: the next POLL asks for that. */
            WinSetPointerPos(HWND_DESKTOP,
                             (LONG) (((ULONG) x * (cx - 1) + GT_POINTER_MAX / 2) / GT_POINTER_MAX),
                             cy - 1 - (LONG) (((ULONG) y * (cy - 1) + GT_POINTER_MAX / 2) / GT_POINTER_MAX));
            last_x = x;
            last_y = y;
            moved  = 1;
        }
        poll_fast = 1;
    } else
        poll_fast = 0;

    if (opt_clipboard && (flags & GT_POLL_CLIP) && (!have_seq || (seq != last_seq))) {
        last_seq = seq;
        have_seq = 1;
        host_clipboard_changed();
    }
}

/* PM timers tick every 31 ms at best, so a thread sets the pace; the work,
   and all that touches the ports, stays on the window's thread. */
static void APIENTRY
pace_thread(ULONG arg)
{
    (void) arg;
    DosSetPriority(PRTYS_THREAD, PRTYC_FOREGROUNDSERVER, 0, 0);
    while (!stopping) {
        DosSleep(poll_fast ? POLL_FAST_MS : POLL_SLOW_MS);
        if (!poll_pending) {
            poll_pending = 1;
            if (!WinPostMsg(hwnd, WM_GT_POLL, 0, 0))
                poll_pending = 0;
        }
    }
}

/* ---- Install ----------------------------------------------------------- */

static ULONG
message(HWND owner, const char *text, ULONG style)
{
    return WinMessageBox(HWND_DESKTOP, owner, (PSZ) text, AGENT_TITLE, 0, style | MB_MOVEABLE);
}

static void
installed_path(char *path)
{
    ULONG drive = 3;

    DosQuerySysInfo(QSV_BOOT_DRIVE, QSV_BOOT_DRIVE, &drive, sizeof(drive));
    sprintf(path, "%c:\\OS2\\" AGENT_EXE, (char) ('A' + drive - 1));
}

static void
own_path(char *path)
{
    PTIB tib;
    PPIB pib;

    DosGetInfoBlocks(&tib, &pib);
    path[0] = 0;
    DosQueryModuleName(pib->pib_hmte, CCHMAXPATH, path);
}

/* Ask a running agent to close, and give it a moment. */
static void
stop_other(void)
{
    HWND *other;
    HWND  target;
    int   i;

    if (DosGetNamedSharedMem((PPVOID) &other, AGENT_SHARED, PAG_READ) != NO_ERROR)
        return;
    target = *other;
    DosFreeMem(other);
    if (target != NULLHANDLE)
        WinPostMsg(target, WM_CLOSE, 0, 0);
    for (i = 0; i < 40; i++) {
        if (DosGetNamedSharedMem((PPVOID) &other, AGENT_SHARED, PAG_READ) != NO_ERROR)
            break;
        DosFreeMem(other);
        DosSleep(50);
    }
}

/* A closing agent keeps its file in use a moment longer than its window:
   both try for up to three seconds. */
static APIRET
copy_agent(const char *from, const char *to)
{
    APIRET rc;
    int    i;

    for (i = 0; i < 30; i++) {
        rc = DosCopy((PSZ) from, (PSZ) to, DCPY_EXISTING);
        if ((rc != ERROR_SHARING_VIOLATION) && (rc != ERROR_ACCESS_DENIED))
            break;
        DosSleep(100);
    }
    return rc;
}

static void
delete_agent(const char *path)
{
    APIRET rc;
    int    i;

    for (i = 0; i < 30; i++) {
        rc = DosForceDelete((PSZ) path);
        if ((rc != ERROR_SHARING_VIOLATION) && (rc != ERROR_ACCESS_DENIED))
            break;
        DosSleep(100);
    }
}

/* ---- Win-OS/2's agent -------------------------------------------------- */

#define WIN_EXE "GTWIN.EXE"

/* load= in WIN.INI's [windows] gets (or loses) our name. */
static void
winos2_load(const char *ini, int add)
{
    FILE *f = fopen(ini, "rb");
    char *old;
    char *out;
    char *p;
    char *o;
    long  size;
    int   in_windows = 0;
    int   done       = 0;

    if (f == NULL)
        return;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    old = malloc(size + 1);
    out = malloc(size + 64);
    if ((old == NULL) || (out == NULL) || (fread(old, 1, size, f) != (size_t) size)) {
        fclose(f);
        free(old);
        free(out);
        return;
    }
    fclose(f);
    old[size] = 0;

    for (p = old, o = out; *p;) {
        char *end = strchr(p, '\n');
        int   len = (end != NULL) ? (int) (end + 1 - p) : (int) strlen(p);

        if (*p == '[') {
            in_windows = (strnicmp(p, "[windows]", 9) == 0);
            memcpy(o, p, len);
            o += len;
            /* Without a load= line of its own it gets one here. */
            if (in_windows && add && !done) {
                char *q = end;

                while ((q != NULL) && (q[1] != '[') && strnicmp(q + 1, "load=", 5))
                    q = strchr(q + 1, '\n');
                if (((q == NULL) || (q[1] == '[')) && (end != NULL)) {
                    o += sprintf(o, "load=" WIN_EXE "\r\n");
                    done = 1;
                }
            }
        } else if (in_windows && !done && (strnicmp(p, "load=", 5) == 0)) {
            char *q     = p + 5;
            char *stop  = p + len;
            int   first = 1;

            memcpy(o, p, 5);
            o += 5;
            while ((stop > q) && ((stop[-1] == '\n') || (stop[-1] == '\r')))
                stop--;
            while (q < stop) {
                char *word = q;
                int   n;

                while ((q < stop) && (*q != ' '))
                    q++;
                n = (int) (q - word);
                while ((q < stop) && (*q == ' '))
                    q++;
                if (!n || ((n >= 9) && (strnicmp(word + n - 9, WIN_EXE, 9) == 0) &&
                           ((n == 9) || (word[n - 10] == '\\'))))
                    continue;
                if (!first)
                    *o++ = ' ';
                memcpy(o, word, n);
                o += n;
                first = 0;
            }
            if (add)
                o += sprintf(o, first ? WIN_EXE : " " WIN_EXE);
            memcpy(o, stop, p + len - stop);
            o += p + len - stop;
            done = 1;
        } else {
            memcpy(o, p, len);
            o += len;
        }
        p += len;
    }

    if (done && (((o - out) != size) || memcmp(old, out, size))) {
        f = fopen(ini, "wb");
        if (f != NULL) {
            fwrite(out, 1, o - out, f);
            fclose(f);
        }
    }
    free(old);
    free(out);
}

/* The Windows agent goes in and out with this one, where there is Win-OS/2. */
static void
winos2_agent(const char *self)
{
    char        from[CCHMAXPATH];
    char        dest[CCHMAXPATH];
    char        ini[CCHMAXPATH];
    char       *name;
    FILESTATUS3 fs;

    installed_path(dest);
    sprintf(ini, "%c:\\OS2\\MDOS\\WINOS2\\WIN.INI", dest[0]);
    sprintf(dest + 3, "OS2\\MDOS\\WINOS2\\" WIN_EXE);
    if (DosQueryPathInfo((PSZ) ini, FIL_STANDARD, &fs, sizeof(fs)) != NO_ERROR)
        return;
    if (self == NULL) {
        winos2_load(ini, 0);
        if (DosQueryPathInfo((PSZ) dest, FIL_STANDARD, &fs, sizeof(fs)) == NO_ERROR)
            delete_agent(dest);
        return;
    }
    strcpy(from, self);
    name = strrchr(from, '\\');
    if (name == NULL)
        return;
    strcpy(name + 1, WIN_EXE);
    if (copy_agent(from, dest) != NO_ERROR)
        return;
    if (DosQueryPathInfo((PSZ) dest, FIL_STANDARD, &fs, sizeof(fs)) == NO_ERROR) {
        fs.attrFile &= ~FILE_READONLY;
        DosSetPathInfo((PSZ) dest, FIL_STANDARD, &fs, sizeof(fs), 0);
    }
    winos2_load(ini, 1);
}

static int
install(int quiet, const char *self, const char *dest)
{
    char        setup[CCHMAXPATH + 128];
    FILESTATUS3 fs;

    stop_other();
    if (copy_agent(self, dest) != NO_ERROR) {
        if (!quiet)
            message(HWND_DESKTOP, "Could not copy the agent into the OS2 directory.",
                    MB_OK | MB_ERROR);
        return 0;
    }
    /* From a CD it comes read-only. */
    if (DosQueryPathInfo((PSZ) dest, FIL_STANDARD, &fs, sizeof(fs)) == NO_ERROR) {
        fs.attrFile &= ~FILE_READONLY;
        DosSetPathInfo((PSZ) dest, FIL_STANDARD, &fs, sizeof(fs), 0);
    }
    winos2_agent(self);
    sprintf(setup, "EXENAME=%s;PARAMETERS=/quiet;PROGTYPE=PM;MINIMIZED=YES;OBJECTID=" AGENT_OBJECT, dest);
    if (WinCreateObject("WPProgram", AGENT_TITLE, setup, "<WP_START>", CO_REPLACEIFEXISTS) == NULLHANDLE) {
        if (!quiet)
            message(HWND_DESKTOP, "Could not add the agent to the Startup folder.", MB_OK | MB_ERROR);
        return 0;
    }
    if (!quiet)
        message(HWND_DESKTOP, AGENT_TITLE " is installed and will start with the desktop.",
                MB_OK | MB_INFORMATION);
    return 1;
}

/* A running program cannot delete itself: the command processor does it, in
   the background, once this one has ended (it tries a few times). */
static void
delete_after_exit(const char *path)
{
    PSZ         shell = NULL;
    char        args[2 * CCHMAXPATH + 160];
    char        fail[CCHMAXPATH];
    RESULTCODES result;
    int         n;

    if ((DosScanEnv("COMSPEC", &shell) != NO_ERROR) || (shell == NULL))
        return;
    /* Program name, NUL, its arguments, NUL, NUL. */
    n = sprintf(args, "%s", (char *) shell) + 1;
    n += sprintf(args + n, "/C for %%i in (1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20) do if exist %s del %s",
                 path, path) + 1;
    args[n] = 0;
    DosExecPgm(fail, sizeof(fail), EXEC_BACKGROUND, args, NULL, &result, shell);
}

static void
uninstall(int quiet, const char *self)
{
    char    path[CCHMAXPATH];
    HOBJECT object;

    stop_other();
    object = WinQueryObject(AGENT_OBJECT);
    if (object != NULLHANDLE)
        WinDestroyObject(object);
    PrfWriteProfileData(HINI_USERPROFILE, AGENT_TITLE, NULL, NULL, 0);
    winos2_agent(NULL);
    installed_path(path);
    if (stricmp(self, path) != 0)
        delete_agent(path);
    if (!quiet)
        message(HWND_DESKTOP, AGENT_TITLE " is removed.", MB_OK | MB_INFORMATION);
    if (stricmp(self, path) == 0)
        delete_after_exit(path);
}

static int
start_installed(const char *path)
{
    STARTDATA sd;
    ULONG     session;
    PID       pid;
    APIRET    rc;

    memset(&sd, 0, sizeof(sd));
    sd.Length      = sizeof(sd);
    sd.Related     = SSF_RELATED_INDEPENDENT;
    sd.FgBg        = SSF_FGBG_BACK;
    sd.PgmTitle    = AGENT_TITLE;
    sd.PgmName     = (PSZ) path;
    sd.PgmInputs   = "/quiet";
    sd.InheritOpt  = SSF_INHERTOPT_SHELL;
    sd.SessionType = SSF_TYPE_PM;
    rc             = DosStartSession(&sd, &session, &pid);
    return (rc == NO_ERROR) || (rc == ERROR_SMG_START_IN_BACKGROUND);
}

/* ---- Window ------------------------------------------------------------ */

static int
setting(const char *key)
{
    return PrfQueryProfileInt(HINI_USERPROFILE, AGENT_TITLE, (PSZ) key, 1) != 0;
}

static void
save_setting(const char *key, int on)
{
    PrfWriteProfileString(HINI_USERPROFILE, AGENT_TITLE, (PSZ) key, on ? "1" : "0");
}

static void
check_menu(void)
{
    HWND menu = WinWindowFromID(hframe, FID_SYSMENU);

    WinCheckMenuItem(menu, ID_POINTER, opt_pointer);
    WinCheckMenuItem(menu, ID_CLIPBOARD, opt_clipboard);
    WinSendDlgItemMsg(hwnd, ID_POINTER, BM_SETCHECK, MPFROMSHORT(opt_pointer != 0), 0);
    WinSendDlgItemMsg(hwnd, ID_CLIPBOARD, BM_SETCHECK, MPFROMSHORT(opt_clipboard != 0), 0);
}

static void
add_item(HWND sub, USHORT id, USHORT style, const char *text)
{
    MENUITEM item;

    memset(&item, 0, sizeof(item));
    item.iPosition = MIT_END;
    item.afStyle   = style;
    item.id        = id;
    WinSendMsg(sub, MM_INSERTITEM, MPFROMP(&item), MPFROMP(text));
}

static void
add_menu(void)
{
    HWND     menu = WinWindowFromID(hframe, FID_SYSMENU);
    MENUITEM item;
    USHORT   id = SHORT1FROMMR(WinSendMsg(menu, MM_ITEMIDFROMPOSITION, 0, 0));

    /* The system menu is one item with the real menu below it. */
    if (!WinSendMsg(menu, MM_QUERYITEM, MPFROM2SHORT(id, FALSE), MPFROMP(&item)))
        return;
    add_item(item.hwndSubMenu, 0, MIS_SEPARATOR, NULL);
    add_item(item.hwndSubMenu, ID_POINTER, MIS_TEXT, "Mouse ~integration");
    add_item(item.hwndSubMenu, ID_CLIPBOARD, MIS_TEXT, "S~hared clipboard");
    add_item(item.hwndSubMenu, ID_ABOUT, MIS_TEXT, "~About...");
    check_menu();
}

/* What the window shows once restored: the same switches as its menu. */
static void
add_controls(void)
{
    static const struct {
        const char *cls;
        const char *text;
        ULONG       style;
        USHORT      id;
    } controls[] = {
        { (const char *) WC_STATIC, "Version " GT_TOOLS_VERSION_STR " for OS/2", SS_TEXT | DT_LEFT | DT_VCENTER,   ID_VERSION },
        { (const char *) WC_BUTTON, "Mouse ~integration",                        BS_CHECKBOX | WS_TABSTOP,         ID_POINTER },
        { (const char *) WC_BUTTON, "S~hared clipboard",                         BS_CHECKBOX | WS_TABSTOP,         ID_CLIPBOARD }
    };
    LONG colour = SYSCLR_DIALOGBACKGROUND;
    int  i;

    WinSetPresParam(hwnd, PP_BACKGROUNDCOLORINDEX, sizeof(colour), &colour);
    for (i = 0; i < sizeof(controls) / sizeof(controls[0]); i++)
        WinCreateWindow(hwnd, (PSZ) controls[i].cls, (PSZ) controls[i].text, controls[i].style | WS_VISIBLE,
                        0, 0, 260, 22, hwnd, HWND_TOP, controls[i].id, NULL, NULL);
}

/* A window that changes height takes its children along with its top edge,
   and this one starts with none: put them in place each time. */
static void
place_controls(HWND wnd)
{
    WinSetWindowPos(WinWindowFromID(wnd, ID_VERSION), NULLHANDLE, 16, 84, 0, 0, SWP_MOVE);
    WinSetWindowPos(WinWindowFromID(wnd, ID_POINTER), NULLHANDLE, 16, 56, 0, 0, SWP_MOVE);
    WinSetWindowPos(WinWindowFromID(wnd, ID_CLIPBOARD), NULLHANDLE, 16, 28, 0, 0, SWP_MOVE);
}

static void
paint(HWND wnd)
{
    RECTL area;
    HPS   hps = WinBeginPaint(wnd, NULLHANDLE, &area);

    WinFillRect(hps, &area, SYSCLR_DIALOGBACKGROUND);
    WinEndPaint(hps);
}

static void
about(void)
{
    char text[400];

    sprintf(text,
            AGENT_TITLE " " GT_TOOLS_VERSION_STR " for OS/2\n\n"
            "Mouse integration: %s\n"
            "Clipboard, host to guest: %s\n"
            "Clipboard, guest to host: %s\n\n"
            "Set these in the machine's Settings > Other peripherals > Beige Guest Tools.",
            (host_features & GT_FEAT_POINTER) ? "on" : "off",
            (host_features & GT_FEAT_CLIP_IN) ? "on" : "off",
            (host_features & GT_FEAT_CLIP_OUT) ? "on" : "off");
    message(HWND_DESKTOP, text, MB_OK | MB_INFORMATION);
}

static MRESULT EXPENTRY
wnd_proc(HWND wnd, ULONG msg, MPARAM mp1, MPARAM mp2)
{
    switch (msg) {
        case WM_GT_POLL:
            poll();
            poll_pending = 0;
            return 0;

        case WM_DRAWCLIPBOARD:
            guest_clipboard_changed();
            return 0;

        case WM_TIMER: /* another program is the (only) clipboard viewer: look now and then */
            if (SHORT1FROMMP(mp1) == TIMER_CLIP) {
                if (WinQueryClipbrdViewer(hab) == NULLHANDLE)
                    WinSetClipbrdViewer(hab, wnd);
                else if (WinQueryClipbrdViewer(hab) != wnd)
                    guest_clipboard_changed();
                return 0;
            }
            break;

        case WM_COMMAND:
        case WM_SYSCOMMAND:
            switch (SHORT1FROMMP(mp1)) {
                case ID_POINTER:
                    opt_pointer = !opt_pointer;
                    save_setting("Pointer", opt_pointer);
                    check_menu();
                    return 0;
                case ID_CLIPBOARD:
                    opt_clipboard = !opt_clipboard;
                    save_setting("Clipboard", opt_clipboard);
                    check_menu();
                    return 0;
                case ID_ABOUT:
                    about();
                    return 0;
            }
            return 0;

        case WM_CONTROL:
            if (SHORT2FROMMP(mp1) == BN_CLICKED)
                WinPostMsg(wnd, WM_COMMAND, MPFROMSHORT(SHORT1FROMMP(mp1)), 0);
            return 0;

        case WM_SIZE:
            place_controls(wnd);
            return 0;

        case WM_PAINT:
            paint(wnd);
            return 0;
    }
    return WinDefWindowProc(wnd, msg, mp1, mp2);
}

static PFNWP frame_proc;

/* The system menu's own items reach the frame, not the client. */
static MRESULT EXPENTRY
sub_frame_proc(HWND wnd, ULONG msg, MPARAM mp1, MPARAM mp2)
{
    if (msg == WM_SYSCOMMAND) {
        USHORT id = SHORT1FROMMP(mp1);

        if ((id == ID_POINTER) || (id == ID_CLIPBOARD) || (id == ID_ABOUT)) {
            WinPostMsg(hwnd, WM_COMMAND, mp1, mp2);
            return 0;
        }
    }
    return frame_proc(wnd, msg, mp1, mp2);
}

static int
has_switch(int argc, char **argv, const char *name)
{
    int i;

    for (i = 1; i < argc; i++) {
        if (((argv[i][0] == '/') || (argv[i][0] == '-')) && !stricmp(argv[i] + 1, name))
            return 1;
    }
    return 0;
}

static int
failed(const char *what)
{
    char text[80];

    sprintf(text, "%s failed, error %08lX", what, (ULONG) WinGetLastError(hab));
    host_log(text);
    command(GT_CMD_BYE);
    outpw(GT_PORT_TURN, GT_TURN_NONE);
    return 1;
}

static int
agent(void)
{
    ULONG flags = FCF_TITLEBAR | FCF_SYSMENU | FCF_MINBUTTON | FCF_TASKLIST | FCF_ICON;
    TID   tid;
    QMSG  msg;

    if (DosAllocSharedMem((PPVOID) &shared_hwnd, AGENT_SHARED, 4096,
                          PAG_COMMIT | PAG_READ | PAG_WRITE) != NO_ERROR)
        return 0; /* it runs already */

    opt_pointer   = setting("Pointer");
    opt_clipboard = setting("Clipboard");
    conv_init();

    if (!gt_hello())
        return 1;
    outpw(GT_PORT_TURN, GT_TURN_OS2);
    turns = (inpw(GT_PORT_TURN) == GT_TURN_OS2); /* not in Beige 0.4.0 and before */
    host_log("OS/2 agent " GT_TOOLS_VERSION_STR " running");

    if (!WinRegisterClass(hab, AGENT_CLASS, wnd_proc, CS_CLIPCHILDREN, 0))
        return failed("WinRegisterClass");
    hframe = WinCreateStdWindow(HWND_DESKTOP, 0, &flags, AGENT_CLASS, AGENT_TITLE, 0,
                                NULLHANDLE, IDR_AGENT, &hwnd);
    if (hframe == NULLHANDLE)
        return failed("WinCreateStdWindow");
    *shared_hwnd = hwnd;
    frame_proc   = WinSubclassWindow(hframe, sub_frame_proc);
    add_controls();
    add_menu();
    WinSetWindowPos(hframe, HWND_BOTTOM, 40, 60, 300, 150,
                    SWP_SIZE | SWP_MOVE | SWP_ZORDER | SWP_SHOW | SWP_MINIMIZE);

    if (WinQueryClipbrdViewer(hab) == NULLHANDLE)
        WinSetClipbrdViewer(hab, hwnd);
    WinStartTimer(hab, hwnd, TIMER_CLIP, 1000);
    DosCreateThread(&tid, pace_thread, 0, CREATE_READY | STACK_SPARSE, 16384);

    while (WinGetMsg(hab, &msg, NULLHANDLE, 0, 0))
        WinDispatchMsg(hab, &msg);

    stopping = 1;
    DosWaitThread(&tid, DCWW_WAIT);
    WinStopTimer(hab, hwnd, TIMER_CLIP);
    if (WinQueryClipbrdViewer(hab) == hwnd)
        WinSetClipbrdViewer(hab, NULLHANDLE);
    if (!aside)
        command(GT_CMD_BYE);
    outpw(GT_PORT_TURN, GT_TURN_NONE);
    WinDestroyWindow(hframe);
    DosFreeMem(shared_hwnd);
    return 0;
}

int
main(int argc, char **argv)
{
    int  quiet = has_switch(argc, argv, "quiet");
    int  ret   = 0;
    char self[CCHMAXPATH];
    char dest[CCHMAXPATH];

    hab = WinInitialize(0);
    hmq = WinCreateMsgQueue(hab, 0);
    own_path(self);
    installed_path(dest);

    if (has_switch(argc, argv, "uninstall"))
        uninstall(quiet, self);
    else if (!gt_present()) {
        if (!quiet)
            message(HWND_DESKTOP, "This is not a Beige machine with Beige Guest Tools turned on\n"
                                  "(Settings > Other peripherals).", MB_OK | MB_INFORMATION);
        ret = 1;
    } else if (stricmp(self, dest) != 0) {
        /* Started from the disk: install (or offer to) and run that copy, so
           the disk can be ejected. */
        int do_install = has_switch(argc, argv, "install");

        if (!do_install && !quiet &&
            (message(HWND_DESKTOP, "Install " AGENT_TITLE " so it starts with the desktop?\n\n"
                                   "Clicking \"No\" runs it this time only", MB_YESNO | MB_QUERY) == MBID_YES))
            do_install = 1;
        if (!do_install)
            ret = agent();
        else if (!install(quiet, self, dest) || !start_installed(dest))
            ret = 1;
    } else
        ret = agent();

    WinDestroyMsgQueue(hmq);
    WinTerminate(hab);
    return ret;
}
