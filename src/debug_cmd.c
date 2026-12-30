/*
 * Beige    Debug command file, for driving a guest in automated tests
 *               without touching the host's keyboard focus.
 *
 *               Off unless BEIGE_DEBUG_CMD names a file. The emulation
 *               thread looks for that file about ten times a second; when it
 *               exists, its lines are run and the file is deleted:
 *
 *                 key 1c,9c        scancodes (hex; 9c = release), one every 20 ms;
 *                                  1xx is the E0-prefixed key (148 Up, 1c8 its release)
 *                 type text        printable US-keyboard characters (pressed and released)
 *                 shot path.bmp    the emulated screen as a 32-bit BMP
 *                 log text         a line in the Beige log
 *                 dev args         passed to the device that registered a hook
 *                 cpu              CS:EIP, registers and the code bytes there
 *                 profile reset    forget BEIGE_PROFILE's samples so far (profile what follows)
 *                 peek addr        the physical address and 16 bytes at a linear address
 *                 peekp addr [n]   n (16) bytes at a physical address, 16 a line
 *                 peekr addr [n]   as peekp, straight from system RAM: past the memory
 *                                  mappings, so SMRAM (A0000h under the VGA window) too
 *                 findp hexbytes   the physical addresses (first 32) where RAM holds the bytes
 *                 sel selector     the base and limit of a protected-mode selector (GDT/LDT)
 *                 bpp addr [n]     as bp, at a physical address (code whose linear address
 *                                  is not known, e.g. a Windows 9x 16-bit driver segment)
 *                 bp addr [n]      log registers and stack the next n (default 8) times the
 *                                  CPU executes linear addr; "bp clear" drops them all; in
 *                                  16-bit protected-mode code also the callers (BP chain)
 *                 bps sel:off [n]  as bp, where CS is sel (0: any protected-mode code above
 *                                  64 KB) and the offset off; "m=<hex>" after n fires only
 *                                  where the code bytes there are those (one module's
 *                                  function, whatever its selector); "str" after n also
 *                                  logs the text at the first stack argument ([ESP+4], e.g.
 *                                  OutputDebugStringA's), which keeps a bp quiet otherwise
 *                 wp addr          log each instruction that changes the dword at linear addr
 *                                  (its physical page as mapped now); "wp clear" drops it
 *                 wpp addr         as wp, for the RAM at a physical address (wherever the
 *                                  guest maps it, e.g. a Windows 9x 16-bit data segment)
 *                 map addr         the memory mappings that read and write physical addr,
 *                                  and where the AGP aperture sends it
 *                 cdrom n path     put an image in CD-ROM drive n (0 = the first); no path
 *                                  empties the drive
 *                 pccard s name    a PC Card (pcmcia.c's internal name) into socket s (a-d),
 *                                  "none" out of it: hot plugging, as the status bar's menu
 *                 pci bus dev fn   the device's 256-byte configuration space (hex), read
 *                                  through configuration mechanism #1
 *                 pciw bus dev fn reg byte   a configuration write of one byte
 *                 in port          an I/O read of one byte, as the processor makes it
 *                 out port byte    an I/O write of one byte
 *                 rdb addr         a byte read at a physical address through the
 *                                  processor's memory map (memory traps included)
 *                 jitstats [reset] the instructions compiled blocks handed to the
 *                                  interpreter, by opcode (BEIGE_JIT_INTERP_STATS=1)
 *                                  and, with BEIGE_JIT_STATS=1, the dispatcher's counts:
 *                                  blocks run from C and linked, why links missed,
 *                                  compiles, SMC recompiles and flushes
 *                 gt args          Beige Guest Tools: "pointer x y" (0-1, x < 0 = left the
 *                                  display), "clip text" (a stand-in host clipboard; the
 *                                  guest's text is logged), "buttons mask" (1 left, 2 right),
 *                                  "files a|b" / "drag a|b" / "drop" / "dragleave"
 *                                  (stand-in host files), "state"
 *                 cstate           the ACPI clock control: C2/C3 entries, cycles spent
 *                                  stopped and throttled, the throttling now
 *                 acpi args        the ACPI power button and sleep: "press", "hold" (until
 *                                  the 4 s override), "wake" (a sleeping machine, by the
 *                                  power button), "resume" (also a paused machine),
 *                                  "gpe ring|usb|lid|thermal|gpi" (an event on that
 *                                  input), "state"; read about ten times a second even
 *                                  while the machine is paused
 *                 ac97 args        an AD198x codec's jack sense pins: "jacks <0-3> [codec]"
 *                                  (bit 0 JS0 line out, bit 1 JS1 headphones), "state [codec]"
 *
 *               Each command is logged ("debug_cmd: ..."), so a test can wait
 *               for the file to vanish and then read the log.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <beige/beige.h>
#include <beige/keyboard.h>
#include <beige/mouse.h>
#include <beige/video.h>
#include <beige/debug_cmd.h>
#include <beige/guest_tools.h>
#include <beige/mem.h>
#include <beige/cdrom.h>
#include <beige/agpgart.h>
#include <beige/pci.h>
#include <beige/plat.h>
#include <beige/runctl.h>
#include <beige/media.h>
#include "cpu.h"
#include "cpu_profile.h"
#ifdef USE_DYNAREC
extern void codegen_interp_stats_dump(int reset); /* codegen.c */
extern int  codegen_jit_stats;                     /* codegen_block.c */
extern void codegen_jit_stats_dump(int reset);      /* codegen_block.c */
#endif
#include <beige/timer.h>
#include <beige/nvr.h>
#include <beige/acpi.h>
#include <beige/snd_ac97.h>
#include <beige/io.h>
#include <beige/pcmcia.h>

#define DEBUG_CMD_QUEUE 512

static char     debug_cmd_path[1024];
static int      debug_cmd_state = -1; /* -1 unknown, 0 off, 1 on */
static uint32_t debug_cmd_ticks;
static uint16_t debug_cmd_keys[DEBUG_CMD_QUEUE];
static int      debug_cmd_key_head;
static int      debug_cmd_key_tail;
static int      debug_cmd_key_wait;
int            debug_cmd_mouse = 0;
static void   (*debug_cmd_device_hook)(const char *args);

void
debug_cmd_set_device_hook(void (*hook)(const char *args))
{
    debug_cmd_device_hook = hook;
}

static void
debug_cmd_queue_key(uint16_t code)
{
    int next = (debug_cmd_key_tail + 1) % DEBUG_CMD_QUEUE;

    if (next == debug_cmd_key_head)
        return;
    debug_cmd_keys[debug_cmd_key_tail] = code;
    debug_cmd_key_tail                 = next;
}

/* Set 1 make codes for what "type" accepts. */
static uint16_t
debug_cmd_scancode(char c)
{
    /* US layout: set 1 make codes for 0x02-0x35 and 0x39, unshifted and shifted;
       0x100 in the result = hold shift */
    static const char plain[]   = "\0\0" "1234567890-=\0\0" "qwertyuiop[]\0\0" "asdfghjkl;'`\0\\" "zxcvbnm,./";
    static const char shifted[] = "\0\0" "!@#$%^&*()_+\0\0" "QWERTYUIOP{}\0\0" "ASDFGHJKL:\"~\0|" "ZXCVBNM<>?";

    if (c == ' ')
        return 0x39;
    for (uint16_t code = 2; code < sizeof(plain) - 1; code++) {
        if (plain[code] && (plain[code] == c))
            return code;
        if (shifted[code] && (shifted[code] == c))
            return code | 0x100;
    }
    return 0;
}

static void
debug_cmd_shot(const char *path)
{
    monitor_t       *mon = video_primary_monitor;
    const bitmap_t  *bmp = mon ? mon->target_buffer : NULL;
    int              x, y, w, h;
    FILE            *f;
    uint8_t          hdr[54] = { 0 };

    if (bmp == NULL) {
        always_log("debug_cmd: shot %s: no screen\n", path);
        return;
    }
    /* What the last blit showed: the overscan only when it is displayed
       (the buffer's border rows are not kept up to date otherwise). */
    video_get_blit_rect_monitor(mon, &x, &y, &w, &h);

    if ((w <= 0) || (h <= 0)) {
        x = y = 0;
        w = mon->mon_xsize + mon->mon_overscan_x;
        h = mon->mon_ysize + mon->mon_overscan_y;
    }
    if ((x + w) > bmp->w)
        w = bmp->w - x;
    if ((y + h) > bmp->h)
        h = bmp->h - y;
    if ((w <= 0) || (h <= 0) || ((f = fopen(path, "wb")) == NULL)) {
        always_log("debug_cmd: shot %s: cannot write (%dx%d)\n", path, w, h);
        return;
    }

    uint32_t size = 54 + (uint32_t) (w * h * 4);
    hdr[0]        = 'B';
    hdr[1]        = 'M';
    memcpy(&hdr[2], &size, 4);
    hdr[10] = 54;
    hdr[14] = 40;
    memcpy(&hdr[18], &w, 4);
    int32_t neg_h = -h; /* top-down rows */
    memcpy(&hdr[22], &neg_h, 4);
    hdr[26] = 1;
    hdr[28] = 32;
    fwrite(hdr, 1, sizeof(hdr), f);
    for (int row = 0; row < h; row++)
        fwrite(&bmp->line[y + row][x], 4, w, f);
    fclose(f);
    always_log("debug_cmd: shot %s (%dx%d, mode %dx%d)\n", path, w, h, mon->mon_xsize, mon->mon_ysize);
}

/* Where the guest is: registers, and the code at CS:EIP (paging-translated
   without faulting; "--" for an unmapped byte). */
static void
debug_cmd_cpu(void)
{
    char     code[3 * 32 + 1];
    uint32_t lin = cs + cpu_state.pc;

    for (int i = 0; i < 32; i++) {
        uint64_t phys = (cr0 >> 31) ? mmutranslate_noabrt(lin + i, 0) : (uint64_t) (lin + i);

        if (phys == 0xffffffffffffffffULL)
            snprintf(code + 3 * i, 4, " --");
        else
            snprintf(code + 3 * i, 4, " %02x", mem_readb_phys((uint32_t) phys));
    }
    always_log("debug_cmd: cpu %04x:%08x (lin %08x) flags %04x eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x esp %08x ss %04x ds %04x es %04x cr0 %08x\n",
               CS, cpu_state.pc, lin, cpu_state.flags, EAX, EBX, ECX, EDX, ESI, EDI, EBP, ESP, SS, DS, ES, cr0);
    always_log("debug_cmd: code%s\n", code);
}

static uint8_t
debug_cmd_lin_readb(uint32_t lin)
{
    uint64_t phys = (cr0 >> 31) ? mmutranslate_noabrt(lin, 0) : (uint64_t) lin;

    return (phys == 0xffffffffffffffffULL) ? 0xff : mem_readb_phys((uint32_t) phys);
}

/* segbase <selector>: the selector's descriptor base, from the GDT or the LDT
   (to turn a protected mode sel:offset into a "bp" address). */
static void
debug_cmd_segbase(const char *arg)
{
    uint32_t sel  = strtoul(arg, NULL, 16);
    uint32_t desc = ((sel & 4) ? ldt.base : gdt.base) + (sel & ~7);
    uint8_t  d[8];

    for (int i = 0; i < 8; i++)
        d[i] = debug_cmd_lin_readb(desc + i);
    always_log("debug_cmd: segbase %04x = %08x (limit %05x, access %02x)\n", sel,
               d[2] | (d[3] << 8) | (d[4] << 16) | ((uint32_t) d[7] << 24),
               d[0] | (d[1] << 8) | ((d[6] & 0x0f) << 16), d[5]);
}

/* For devices: log where the guest is (as "cpu" does) and its stack frame at
   SS:BP -- a 16-bit far return address shows the caller's selector. */
void
debug_cmd_log_cpu(void)
{
    char     bytes[3 * 16 + 1];
    uint32_t lin = ss + ((cpu_state.op32 & CPU_STATUS_STACK32) ? EBP : BP);

    debug_cmd_cpu();
    for (int i = 0; i < 16; i++)
        snprintf(bytes + 3 * i, 4, " %02x", debug_cmd_lin_readb(lin + i));
    always_log("debug_cmd: [ss:bp] %08x:%s\n", lin, bytes);
}

#define DEBUG_CMD_BPS 64
int             debug_cmd_bp_count;
static uint32_t debug_cmd_bp_addr[DEBUG_CMD_BPS];
static uint32_t debug_cmd_bp_left[DEBUG_CMD_BPS];
static uint8_t  debug_cmd_bp_phys[DEBUG_CMD_BPS]; /* 1: physical address, 2: selector:offset */
static uint16_t debug_cmd_bp_sel[DEBUG_CMD_BPS];
static uint8_t  debug_cmd_bp_spin[DEBUG_CMD_BPS]; /* park the processor there (jmp $) when hit */
static uint8_t  debug_cmd_bp_str[DEBUG_CMD_BPS];  /* log the string at [ESP+4] instead of the registers */
static uint8_t  debug_cmd_bp_match[DEBUG_CMD_BPS][16]; /* m=<hex>: the code bytes the address must hold */
static uint8_t  debug_cmd_bp_match_len[DEBUG_CMD_BPS];
static uint32_t debug_cmd_spin_phys = 0xffffffff;
static uint8_t  debug_cmd_spin_save[2];

static uint32_t
debug_cmd_lin_read32(uint32_t lin)
{
    uint64_t phys = (cr0 >> 31) ? mmutranslate_noabrt(lin, 0) : (uint64_t) lin;

    return (phys == 0xffffffffffffffffULL) ? 0xdeadbeef : mem_readl_phys((uint32_t) phys);
}

static uint32_t debug_cmd_wp_phys;
static uint32_t debug_cmd_wp_val;
static int      debug_cmd_wp_raw; /* "wpr": the RAM itself, not what the CPU sees there */

static uint32_t
debug_cmd_wp_read(void)
{
    return debug_cmd_wp_raw ? *(uint32_t *) &ram[debug_cmd_wp_phys] : mem_readl_phys(debug_cmd_wp_phys);
}

static uint32_t debug_cmd_wp_left;
static uint32_t debug_cmd_wp_lastpc;

/* Called by the interpreter before each instruction while breakpoints are set. */
void
debug_cmd_bp_check(uint32_t lin)
{
    if (debug_cmd_wp_left) {
        uint32_t v = debug_cmd_wp_read();
        if (v != debug_cmd_wp_val) {
            debug_cmd_wp_left--;
            always_log("debug_cmd: wp %08x: %08x -> %08x by the instruction at %08x (now at %08x, esp %08x, [esp] %08x %08x %08x)\n",
                       debug_cmd_wp_phys, debug_cmd_wp_val, v, debug_cmd_wp_lastpc, lin, ESP,
                       debug_cmd_lin_read32(ss + ESP), debug_cmd_lin_read32(ss + ESP + 4), debug_cmd_lin_read32(ss + ESP + 8));
            debug_cmd_wp_val = v;
        }
        debug_cmd_wp_lastpc = lin;
    }
    for (int i = 0; i < debug_cmd_bp_count; i++) {
        if (!debug_cmd_bp_left[i])
            continue;
        if (debug_cmd_bp_phys[i] == 2) {
            if ((debug_cmd_bp_sel[i] && (CS != debug_cmd_bp_sel[i])) || ((lin - cs) != debug_cmd_bp_addr[i]) || (cpu_state.seg_cs.base < 0x10000))
                continue;
            int k;
            for (k = 0; k < debug_cmd_bp_match_len[i]; k++) {
                uint64_t p = (cr0 >> 31) ? mmutranslate_noabrt(lin + k, 0) : (uint64_t) (lin + k);
                if ((p == 0xffffffffffffffffULL) || (mem_readb_phys((uint32_t) p) != debug_cmd_bp_match[i][k]))
                    break;
            }
            if (k < debug_cmd_bp_match_len[i])
                continue;
        } else if (debug_cmd_bp_phys[i]) {
            /* Translate only when the page offset already matches. */
            if ((debug_cmd_bp_addr[i] ^ lin) & 0xfff)
                continue;
            if (((cr0 >> 31) ? mmutranslate_noabrt(lin, 0) : (uint64_t) lin) != debug_cmd_bp_addr[i])
                continue;
        } else if (debug_cmd_bp_addr[i] != lin)
            continue;
        debug_cmd_bp_left[i]--;
        if (debug_cmd_bp_spin[i] && (debug_cmd_spin_phys == 0xffffffff)) {
            uint64_t p = (cr0 >> 31) ? mmutranslate_noabrt(lin, 0) : (uint64_t) lin;
            if (p != 0xffffffffffffffffULL) {
                debug_cmd_spin_phys    = (uint32_t) p;
                debug_cmd_spin_save[0] = mem_readb_phys(debug_cmd_spin_phys);
                debug_cmd_spin_save[1] = mem_readb_phys(debug_cmd_spin_phys + 1);
                mem_writeb_phys(debug_cmd_spin_phys, 0xeb);
                mem_writeb_phys(debug_cmd_spin_phys + 1, 0xfe);
                always_log("debug_cmd: bp %08x parked (phys %08x, jmp $); \"unspin\" puts it back\n", lin, debug_cmd_spin_phys);
            }
        }
        uint32_t sp = ss + ESP;
        if (debug_cmd_bp_str[i]) {
            char     txt[256];
            uint32_t sa = debug_cmd_lin_read32(sp + 4);
            int      k;

            for (k = 0; k < 255; k++) {
                uint32_t w = debug_cmd_lin_read32(sa + k);
                uint8_t  c = (uint8_t) w;

                if (!c || (w == 0xdeadbeef))
                    break;
                txt[k] = ((c == 13) || (c == 10)) ? ' ' : (char) c;
            }
            txt[k] = 0;
            always_log("debug_cmd: str %08x [%08x] (ret %08x) %s\n", lin, sa, debug_cmd_lin_read32(sp), txt);
            continue;
        }
        always_log("debug_cmd: bp %08x cs %04x eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x esp %08x | "
                   "ds %08x es %08x fs %04x:%08x-%08x | stack %08x %08x %08x %08x %08x %08x %08x %08x\n",
                   lin, CS, EAX, EBX, ECX, EDX, ESI, EDI, EBP, ESP, ds, es, FS, fs_seg, cpu_state.seg_fs.limit,
                   debug_cmd_lin_read32(sp), debug_cmd_lin_read32(sp + 4),
                   debug_cmd_lin_read32(sp + 8), debug_cmd_lin_read32(sp + 12), debug_cmd_lin_read32(sp + 16),
                   debug_cmd_lin_read32(sp + 20), debug_cmd_lin_read32(sp + 24), debug_cmd_lin_read32(sp + 28));
        if (!stack32 && !(cpu_state.eflags & VM_FLAG) && (cr0 & 1)) {
            /* 16-bit code: the BP chain, as Windows' far frames leave it (odd BP = a far
               frame, the caller's CS above its IP; a near one returns into the segment of
               the frame before). At a function's first instruction BP is still its
               caller's, so the first return address is the caller's caller's. */
            char     calls[256];
            int      len = 0;
            uint16_t fp  = BP;
            uint32_t cs_ = CS;
            for (int f = 0; (f < 8) && (fp > SP) && (len < 200); f++) {
                uint32_t w = debug_cmd_lin_read32(ss + (fp & ~1));
                if (fp & 1)
                    cs_ = debug_cmd_lin_read32(ss + (fp & ~1) + 4) & 0xffff;
                len += snprintf(calls + len, sizeof(calls) - len, " %04x:%04x", cs_, w >> 16);
                if ((w & 0xffff) <= fp)
                    break;
                fp = w & 0xffff;
            }
            calls[len] = 0;
            always_log("debug_cmd: bp %08x callers%s\n", lin, calls);
        }
    }
}

static void
debug_cmd_wp(char *arg, int phys_arg)
{
    if (!strncmp(arg, "clear", 5)) {
        debug_cmd_wp_left = 0;
        if (debug_cmd_bp_count == 1)
            debug_cmd_bp_count = 0;
        return;
    }
    uint32_t lin  = strtoul(arg, NULL, 16);
    uint64_t phys = (phys_arg || !(cr0 >> 31)) ? (uint64_t) lin : mmutranslate_noabrt(lin, 0);

    if (phys == 0xffffffffffffffffULL) {
        always_log("debug_cmd: wp %08x: not mapped\n", lin);
        return;
    }
    debug_cmd_wp_phys = (uint32_t) phys;
    debug_cmd_wp_val  = debug_cmd_wp_read();
    debug_cmd_wp_left = 64;
    /* the check runs from the breakpoint hook: keep it called */
    if (debug_cmd_bp_count == 0) {
        debug_cmd_bp_addr[0] = 0xffffffff;
        debug_cmd_bp_left[0] = 0;
        debug_cmd_bp_phys[0] = 0;
        debug_cmd_bp_count   = 1;
    }
    cpu_force_interpreter = 1;
    always_log("debug_cmd: wp %08x (phys %08x) = %08x\n", lin, debug_cmd_wp_phys, debug_cmd_wp_val);
}

static void
debug_cmd_bp(char *arg, int phys)
{
    if (!strncmp(arg, "clear", 5)) {
        debug_cmd_bp_count    = 0;
        cpu_force_interpreter = 0;
        always_log("debug_cmd: bp cleared\n");
        return;
    }
    if (debug_cmd_bp_count >= DEBUG_CMD_BPS)
        return;
    char    *end;
    uint32_t addr = strtoul(arg, &end, 16);
    uint32_t n;

    if ((phys == 2) && (*end == ':')) {
        debug_cmd_bp_sel[debug_cmd_bp_count] = (uint16_t) addr;
        addr = strtoul(end + 1, &end, 16);
    }
    n = strtoul(end, &end, 0);
    debug_cmd_bp_spin[debug_cmd_bp_count] = strstr(end, "spin") != NULL;
    debug_cmd_bp_str[debug_cmd_bp_count]  = strstr(end, "str") != NULL;
    debug_cmd_bp_match_len[debug_cmd_bp_count] = 0;
    const char *m = strstr(end, "m=");
    if (m) {
        for (m += 2; isxdigit((unsigned char) m[0]) && isxdigit((unsigned char) m[1]) && (debug_cmd_bp_match_len[debug_cmd_bp_count] < 16); m += 2) {
            char hx[3] = { m[0], m[1], 0 };
            debug_cmd_bp_match[debug_cmd_bp_count][debug_cmd_bp_match_len[debug_cmd_bp_count]++] = (uint8_t) strtoul(hx, NULL, 16);
        }
    }

    debug_cmd_bp_addr[debug_cmd_bp_count] = addr;
    debug_cmd_bp_left[debug_cmd_bp_count] = n ? n : 8;
    debug_cmd_bp_phys[debug_cmd_bp_count] = phys;
    debug_cmd_bp_count++;
    cpu_force_interpreter = 1;
    always_log("debug_cmd: bp%s %08x x%u\n", phys ? "p" : "", addr, n ? n : 8);
}

/* A linear address (paging-translated without faulting) and the 16 bytes there. */
static void
debug_cmd_peek(const char *arg)
{
    char     bytes[3 * 16 + 1];
    uint32_t lin  = strtoul(arg, NULL, 16);
    uint64_t phys = (cr0 >> 31) ? mmutranslate_noabrt(lin, 0) : (uint64_t) lin;

    if (phys == 0xffffffffffffffffULL) {
        always_log("debug_cmd: peek %08x: not mapped\n", lin);
        return;
    }
    for (int i = 0; i < 16; i++)
        snprintf(bytes + 3 * i, 4, " %02x", mem_readb_phys((uint32_t) phys + i));
    always_log("debug_cmd: peek %08x (phys %08x):%s\n", lin, (uint32_t) phys, bytes);
}

/* System RAM itself, whatever is mapped there now (SMRAM, shadowed ROM). */
static void
debug_cmd_peekr(const char *arg)
{
    char    *end;
    uint32_t phys = strtoul(arg, &end, 16);
    uint32_t n    = strtoul(end, NULL, 0);
    uint32_t size = mem_size << 10;
    char     bytes[3 * 16 + 1];

    if ((n == 0) || (n > 4096))
        n = 16;
    for (uint32_t o = 0; (o < n) && ram && (phys + o + 16 <= size); o += 16) {
        for (int i = 0; i < 16; i++)
            snprintf(bytes + 3 * i, 4, " %02x", ram[phys + o + i]);
        always_log("debug_cmd: peekr %08x:%s\n", phys + o, bytes);
    }
}

static void
debug_cmd_peekp(const char *arg)
{
    char    *end;
    uint32_t phys = strtoul(arg, &end, 16);
    uint32_t n    = strtoul(end, NULL, 0);
    char     bytes[3 * 16 + 1];

    if ((n == 0) || (n > 4096))
        n = 16;
    for (uint32_t o = 0; o < n; o += 16) {
        for (int i = 0; i < 16; i++)
            snprintf(bytes + 3 * i, 4, " %02x", mem_readb_phys(phys + o + i));
        always_log("debug_cmd: peekp %08x:%s\n", phys + o, bytes);
    }
}

/* Search system RAM for a byte string ("findp 8cd890455589e5"). */
static void
debug_cmd_findp(const char *arg)
{
    uint8_t  pat[64];
    int      n     = 0;
    int      found = 0;
    uint32_t size  = mem_size << 10;

    while (arg[0] && arg[1] && (n < (int) sizeof(pat))) {
        char hex[3] = { arg[0], arg[1], 0 };

        pat[n++] = (uint8_t) strtoul(hex, NULL, 16);
        arg += 2;
        while (*arg == ' ')
            arg++;
    }
    if (!n || !ram)
        return;
    for (uint32_t a = 0; (a + n <= size) && (found < 32); a++) {
        if ((ram[a] == pat[0]) && !memcmp(ram + a, pat, n)) {
            always_log("debug_cmd: findp %08x\n", a);
            found++;
        }
    }
    always_log("debug_cmd: findp done, %d found\n", found);
}

/* A selector's descriptor, from the GDT or the current LDT. */
static void
debug_cmd_sel(const char *arg)
{
    const uint16_t sel   = (uint16_t) strtoul(arg, NULL, 16);
    const x86seg  *table = (sel & 4) ? &ldt : &gdt;
    uint32_t       lo;
    uint32_t       hi;
    uint32_t       limit;

    if ((sel & ~7) > table->limit) {
        always_log("debug_cmd: sel %04x: beyond the %s limit\n", sel, (sel & 4) ? "LDT" : "GDT");
        return;
    }
    lo    = debug_cmd_lin_read32(table->base + (sel & ~7));
    hi    = debug_cmd_lin_read32(table->base + (sel & ~7) + 4);
    limit = (lo & 0xffff) | (hi & 0xf0000);
    if (hi & 0x800000)
        limit = (limit << 12) | 0xfff;
    always_log("debug_cmd: sel %04x: base %08x limit %08x access %02x\n", sel,
               (lo >> 16) | ((hi & 0xff) << 16) | (hi & 0xff000000), limit, (hi >> 8) & 0xff);
}

int debug_cmd_speed_log;

void
debug_cmd_log_speed(int speed_percent)
{
    always_log("debug_cmd: speed %d%% at %04x:%08x\n", speed_percent, CS, cpu_state.pc);
}

static void
debug_cmd_map(const char *arg)
{
    uint32_t             phys = strtoul(arg, NULL, 16);
    const mem_mapping_t *r    = mem_trap_cpu_mapping(phys, 0);
    const mem_mapping_t *w    = mem_trap_cpu_mapping(phys, 1);
    uint32_t             ram;

    always_log("debug_cmd: map %08x: read %s %08x+%08x exec %d, write %s %08x+%08x exec %d\n", phys,
               r ? (r->enable ? "on" : "off") : "none", r ? r->base : 0, r ? r->size : 0, r ? !!r->exec : 0,
               w ? (w->enable ? "on" : "off") : "none", w ? w->base : 0, w ? w->size : 0, w ? !!w->exec : 0);
    if (agpgart_resolve(phys, &ram))
        always_log("debug_cmd: map %08x: AGP aperture -> %08x\n", phys, ram);
}

/* find <text>: physical RAM addresses holding the text (the first 16) */
static void
debug_cmd_find(const char *arg)
{
    size_t   n     = strlen(arg);
    uint32_t top   = mem_size << 10;
    int      found = 0;

    if (!n)
        return;
    for (uint32_t a = 0; (a + n <= top) && (found < 16); a++) {
        if (ram[a] != (uint8_t) arg[0] || memcmp(&ram[a], arg, n))
            continue;
        always_log("debug_cmd: find \"%s\" at phys %08x\n", arg, a);
        found++;
    }
    if (!found)
        always_log("debug_cmd: find \"%s\": not found\n", arg);
}

/* pci <bus> <dev> <fn>: configuration space through mechanism #1, with the
   guest's CF8h index put back afterwards */
static void
debug_cmd_pci(const char *arg)
{
    unsigned bus = 0;
    unsigned dev = 0;
    unsigned fn  = 0;
    uint32_t saved;
    uint32_t regs[64];
    char     line[80];

    if (sscanf(arg, "%x %x %x", &bus, &dev, &fn) != 3) {
        always_log("debug_cmd: pci needs bus dev fn\n");
        return;
    }
    saved = pci_readl(0x0cf8, NULL);
    for (int i = 0; i < 64; i++) {
        pci_writel(0x0cf8, 0x80000000 | ((bus & 0xff) << 16) | ((dev & 0x1f) << 11) | ((fn & 7) << 8) | (i << 2), NULL);
        regs[i] = pci_readl(0x0cfc, NULL);
    }
    pci_writel(0x0cf8, saved, NULL);
    for (int i = 0; i < 64; i += 4) {
        snprintf(line, sizeof(line), "%08x %08x %08x %08x", regs[i], regs[i + 1], regs[i + 2], regs[i + 3]);
        always_log("debug_cmd: pci %02x:%02x.%x %02x: %s\n", bus, dev, fn, i << 2, line);
    }
}

/* pciw <bus> <dev> <fn> <reg> <byte>: a configuration write, as the guest
   would make it */
static void
debug_cmd_pciw(const char *arg)
{
    unsigned bus = 0;
    unsigned dev = 0;
    unsigned fn  = 0;
    unsigned reg = 0;
    unsigned val = 0;
    uint32_t saved;

    if (sscanf(arg, "%x %x %x %x %x", &bus, &dev, &fn, &reg, &val) != 5) {
        always_log("debug_cmd: pciw needs bus dev fn reg byte\n");
        return;
    }
    saved = pci_readl(0x0cf8, NULL);
    pci_writel(0x0cf8, 0x80000000 | ((bus & 0xff) << 16) | ((dev & 0x1f) << 11) | ((fn & 7) << 8) | (reg & 0xfc), NULL);
    pci_write(0x0cfc + (reg & 3), val & 0xff, NULL);
    pci_writel(0x0cf8, saved, NULL);
    always_log("debug_cmd: pciw %02x:%02x.%x %02x = %02x\n", bus, dev, fn, reg & 0xff, val & 0xff);
}

/* in <port>, out <port> <byte>, rdb <addr>: I/O and memory cycles as the
   processor makes them (a device monitor or trap sees them). */
static void
debug_cmd_io(const char *cmd, const char *arg)
{
    unsigned addr = 0;
    unsigned val  = 0;

    if (!strcmp(cmd, "out")) {
        if (sscanf(arg, "%x %x", &addr, &val) != 2) {
            always_log("debug_cmd: out needs port byte\n");
            return;
        }
        outb(addr & 0xffff, val & 0xff);
        always_log("debug_cmd: out %04x = %02x\n", addr & 0xffff, val & 0xff);
    } else if (sscanf(arg, "%x", &addr) != 1)
        always_log("debug_cmd: %s needs an address\n", cmd);
    else if (!strcmp(cmd, "in"))
        always_log("debug_cmd: in %04x = %02x\n", addr & 0xffff, inb(addr & 0xffff));
    else
        always_log("debug_cmd: rdb %08x = %02x\n", addr, read_mem_b(addr));
}

static void
debug_cmd_run(char *line)
{
    char *arg;

    line[strcspn(line, "\r\n")] = '\0';
    arg = strchr(line, ' ');
    if (arg != NULL)
        *arg++ = '\0';
    else
        arg = line + strlen(line);

    if (!strcmp(line, "key")) {
        for (char *tok = strtok(arg, ", "); tok != NULL; tok = strtok(NULL, ", "))
            debug_cmd_queue_key((uint16_t) strtoul(tok, NULL, 16));
        always_log("debug_cmd: key %s\n", arg);
    } else if (!strcmp(line, "type")) {
        for (const char *p = arg; *p; p++) {
            uint16_t code = debug_cmd_scancode(*p);
            if (code & 0x100)
                debug_cmd_queue_key(0x2a);
            if (code & 0xff) {
                debug_cmd_queue_key(code & 0xff);
                debug_cmd_queue_key((code & 0xff) | 0x80);
            }
            if (code & 0x100)
                debug_cmd_queue_key(0xaa);
        }
        always_log("debug_cmd: type %s\n", arg);
    } else if (!strcmp(line, "mouse")) {
        /* mouse DX DY [BUTTONS]: relative motion, then the buttons
           (bit 0 left, 1 right, 2 middle) until the next mouse line */
        int dx = 0, dy = 0, b = -1;

        debug_cmd_mouse = 1;

        if (sscanf(arg, "%d %d %d", &dx, &dy, &b) >= 2) {
            if (dx || dy)
                mouse_scale(dx, dy);
            if (b >= 0)
                mouse_set_buttons_ex(b);
        }
        always_log("debug_cmd: mouse %s\n", arg);
    } else if (!strcmp(line, "shot"))
        debug_cmd_shot(arg);
    else if (!strcmp(line, "dev")) {
        if (debug_cmd_device_hook != NULL)
            debug_cmd_device_hook(arg);
        else
            always_log("debug_cmd: dev: no device hook\n");
    } else if (!strcmp(line, "cpu"))
        debug_cmd_cpu();
#ifdef USE_DYNAREC
    else if (!strcmp(line, "jitstats")) {
        /* Beige: the dispatcher's counts (BEIGE_JIT_STATS) only when on, so
           a run with the interpreted counts alone logs what it did before */
        if (codegen_jit_stats)
            codegen_jit_stats_dump(!strcmp(arg, "reset"));
        codegen_interp_stats_dump(!strcmp(arg, "reset"));
    }
#endif
    else if (!strcmp(line, "profile") && !strcmp(arg, "reset")) {
        cpu_profile_reset();
        always_log("debug_cmd: profile reset\n");
    }
    else if (!strcmp(line, "profile") && !strcmp(arg, "write")) {
        cpu_profile_write_now();
        always_log("debug_cmd: profile written\n");
    }
    else if (!strcmp(line, "wpr")) {
        debug_cmd_wp_raw = 1;
        debug_cmd_wp(arg, 0);
    } else if (!strcmp(line, "wpp")) {
        debug_cmd_wp_raw = 1;
        debug_cmd_wp(arg, 1);
    } else if (!strcmp(line, "wp")) {
        debug_cmd_wp_raw = 0;
        debug_cmd_wp(arg, 0);
    } else if (!strcmp(line, "bp"))
        debug_cmd_bp(arg, 0);
    else if (!strcmp(line, "bpp"))
        debug_cmd_bp(arg, 1);
    else if (!strcmp(line, "bps"))
        debug_cmd_bp(arg, 2);
    else if (!strcmp(line, "unspin")) {
        if (debug_cmd_spin_phys != 0xffffffff) {
            mem_writeb_phys(debug_cmd_spin_phys, debug_cmd_spin_save[0]);
            mem_writeb_phys(debug_cmd_spin_phys + 1, debug_cmd_spin_save[1]);
            always_log("debug_cmd: unspin %08x\n", debug_cmd_spin_phys);
            debug_cmd_spin_phys = 0xffffffff;
        }
    } else if (!strcmp(line, "peek"))
        debug_cmd_peek(arg);
    else if (!strcmp(line, "peekp"))
        debug_cmd_peekp(arg);
    else if (!strcmp(line, "peekr"))
        debug_cmd_peekr(arg);
    else if (!strcmp(line, "sel"))
        debug_cmd_sel(arg);
    else if (!strcmp(line, "findp"))
        debug_cmd_findp(arg);
    else if (!strcmp(line, "map"))
        debug_cmd_map(arg);
    else if (!strcmp(line, "speedlog")) {
        debug_cmd_speed_log = atoi(arg) != 0;
        always_log("debug_cmd: speedlog %s\n", debug_cmd_speed_log ? "on" : "off");
    } else if (!strcmp(line, "segbase"))
        debug_cmd_segbase(arg);
    else if (!strcmp(line, "find"))
        debug_cmd_find(arg);
    else if (!strcmp(line, "interp")) {
        /* interp 1|0: run every block through the interpreter (to tell dynarec bugs apart) */
        cpu_force_interpreter = atoi(arg) != 0;
        always_log("debug_cmd: interpreter %s\n", cpu_force_interpreter ? "forced" : "off");
    } else if (!strcmp(line, "reset")) {
        /* reset: hard reset, as the Action menu's (devices closed and made again) */
        always_log("debug_cmd: hard reset\n");
        pc_reset_hard();
    } else if (!strcmp(line, "cdrom")) {
        char *path = arg;
        long  id   = strtol(arg, &path, 10);

        while (*path == ' ')
            path++;
        if ((path == arg) || (id < 0) || (id >= CDROM_NUM))
            always_log("debug_cmd: cdrom: no drive \"%s\"\n", arg);
        else {
            always_log("debug_cmd: cdrom %ld \"%s\"\n", id, path);
            /* On the CPU thread (debug_cmd_poll()); an empty name ejects.
               The media layer tells the UI (UI_NOTIFY_MEDIA). */
            media_mount(MEDIA_CDROM, (int) id, path, 0, NULL);
        }
    } else if (!strcmp(line, "pccard")) {
        /* pccard a|b|c|d name: a card from pcmcia.c's list into the socket,
           or "none" out of it, as the PC Card status bar menu does */
        char sock = 0;
        char name[64];
        int  type;

        if ((sscanf(arg, " %c %63s", &sock, name) != 2) || (tolower(sock) < 'a') ||
            (tolower(sock) >= ('a' + pcmcia_sockets())))
            always_log("debug_cmd: pccard: no socket \"%s\"\n", arg);
        else if (((type = pcmcia_card_get_from_internal_name(name)) == 0) && strcmp(name, "none"))
            always_log("debug_cmd: pccard: no card \"%s\"\n", name);
        else {
            always_log("debug_cmd: pccard %c %s\n", tolower(sock), name);
            pcmcia_request_card(tolower(sock) - 'a', type);
        }
    } else if (!strcmp(line, "pci"))
        debug_cmd_pci(arg);
    else if (!strcmp(line, "pciw"))
        debug_cmd_pciw(arg);
    else if (!strcmp(line, "in") || !strcmp(line, "out") || !strcmp(line, "rdb"))
        debug_cmd_io(line, arg);
    else if (!strcmp(line, "gt"))
        guest_tools_debug(arg);
    else if (!strcmp(line, "acpi")) {
        /* acpi resume: out of a pause or, by the power button, a sleeping state */
        char out[256];

        if (!strncmp(arg, "resume", 6)) {
            if (dopause) {
                runctl_toggle_pause(); /* the user's Resume */
                always_log("debug_cmd: acpi resume: unpaused\n");
            } else if (acpi_wake())
                always_log("debug_cmd: acpi resume: waking\n");
            else
                always_log("debug_cmd: acpi resume: neither paused nor sleeping\n");
        } else {
            acpi_command(arg, out, sizeof(out));
            always_log("debug_cmd: acpi %s: %s\n", arg, out);
        }
    } else if (!strcmp(line, "ac97")) {
        char out[320];

        ac97_codec_command(arg, out, sizeof(out));
        always_log("debug_cmd: ac97 %s: %s\n", arg, out);
    } else if (!strcmp(line, "log"))
        always_log("debug_cmd: %s\n", arg);
    else if (!strcmp(line, "cstate"))
        always_log("debug_cmd: cstate C2 %u C3 %u stopped %llu cycles, throttled %llu cycles, "
                   "%s, throttle %i/%i%s, tsc %llu\n",
                   cpu_stpclk_count[0], cpu_stpclk_count[1],
                   (unsigned long long) cpu_stpclk_cycles, (unsigned long long) cpu_throttle_cycles,
                   cpu_stpclk ? "stopped" : "running", cpu_throttle_run ? cpu_throttle_run : cpu_throttle_period,
                   cpu_throttle_period, cpu_throttle_break ? " until a break event" : "",
                   (unsigned long long) tsc);
    else if (line[0])
        always_log("debug_cmd: unknown command \"%s\"\n", line);
}

void
debug_cmd_poll(void)
{
    if (debug_cmd_state == 0)
        return;
    if (debug_cmd_state < 0) {
        const char *env = getenv("BEIGE_DEBUG_CMD");

        debug_cmd_state = (env != NULL) && env[0];
        if (!debug_cmd_state)
            return;
        snprintf(debug_cmd_path, sizeof(debug_cmd_path), "%s", env);
        always_log("debug_cmd: watching %s\n", debug_cmd_path);
    }

    /* Queued keys go out one every 20 polls (pc_run runs per 1 ms of guest time). */
    if (debug_cmd_key_head != debug_cmd_key_tail) {
        if (++debug_cmd_key_wait >= 20) {
            uint16_t code      = debug_cmd_keys[debug_cmd_key_head];
            debug_cmd_key_head = (debug_cmd_key_head + 1) % DEBUG_CMD_QUEUE;
            debug_cmd_key_wait = 0;
            keyboard_input(!(code & 0x80), code & 0x17f);
        }
    }

    if (++debug_cmd_ticks < 100)
        return;
    debug_cmd_ticks = 0;

    FILE *f = fopen(debug_cmd_path, "r");
    if (f == NULL)
        return;
    char line[1024];
    while (fgets(line, sizeof(line), f) != NULL)
        debug_cmd_run(line);
    fclose(f);
    remove(debug_cmd_path);
}
