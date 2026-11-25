/*
 * Beige - IBM PC and compatibles emulator.
 *
 * NV1/STG2000 PRM: the ISA sound ports for real-mode DOS.
 *
 * The chip has no Sound Blaster or MPU-401 of its own. PRM decodes their
 * ports, logs the accesses and raises an interrupt; software then does the
 * device's work (envytools rnndb bus/prm.xml names the registers; their use
 * is read from Diamond's DOS support, RM.EXE "NV DOS Support Software" FCS
 * 2.00 on the Edge 3D CDs, which the README says "allows general MIDI
 * MPU-401 to work"):
 *
 * - ALOG (PRM 1F00h): bit 0 logs I/O writes, bit 1 reads; bits 4/5 say one
 *   was logged. ALOG_POS (1F10h) is the next of 4000h entries in the frame
 *   buffer at E0000h: data 7:0, bit 14 a read, port 31:16. Each logged
 *   access raises PRM INTR bit 12. ALOG_IGNORE_0/1 (1F20h/1F24h) leave
 *   classes out: 0 bits 8/9 MPU write/read; 1 bits 0/1 FM index, 4/5 FM
 *   data, 8/9 Sound Blaster. RM.EXE sets 1F00h = 3, 1F20h = 233h (MPU
 *   writes only), 1F24h = 3330333h and INTR_EN = 101000h when Windows
 *   exits, and turns them off when it starts (INT 2Fh 1605h/1606h).
 * - Its interrupt handler reads the entries from its last position to
 *   ALOG_POS through the real-mode window at B4000h (page 10E0000h), gives
 *   writes to 330h-332h to its MIDI code (the wavetable notes the engine
 *   plays, nv1_audio.c), puts ALOG_POS back to the start and clears PRM INTR
 *   111000h.
 * - MPU_STATE (PRM 400h): 7:0 the byte a read of 330h returns, bit 16 set
 *   once it was read. RM.EXE answers a command other than reset (FFh) and
 *   UART (3Fh) by putting FEh there with bit 16 clear, and the answer to
 *   ACh/ADh after it. It does not answer FFh or 3Fh, and its log leaves MPU
 *   reads out, so the chip acknowledges those two itself (inferred: games
 *   poll for FEh at once). The status port 331h reads bit 7 (DSR) set while
 *   nothing is unread (bit 16), bit 6 (DRR) clear: always ready.
 *
 * A class is decoded while the log is on and its writes are not ignored
 * (inferred), so the ports stay free for a real card otherwise. The Sound
 * Blaster and FM ports follow rnndb's RM_STATE (frame buffer F0000h): a write
 * to 22xh is kept at 300h + (port - 220h), a read comes from 310h + (port -
 * 220h) (rnndb's SB_22A at 31Ah, FM_STATUS at 318h), FM data at 400h + the
 * index. No software is known to use them: Diamond's DOS support ignores
 * those classes, so they are untested.
 *
 * debug_cmd "dev isa" dumps the state, "dev isa log N" logs the next N
 * accesses.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include "nv1.h"

#define PRM_ALOG      0x1f00
#define PRM_ALOG_POS  0x1f10
#define PRM_ALOG_IGN0 0x1f20
#define PRM_ALOG_IGN1 0x1f24
#define PRM_MPU_STATE 0x0400

#define ALOG_BASE    0xe0000 /* frame buffer offset of the log */
#define ALOG_ENTRIES 0x4000
#define RM_STATE     0xf0000 /* frame buffer offset of RM_STATE */

#define MPU_READ_BIT 0x10000

enum {
    CLS_NONE,
    CLS_MPU,
    CLS_FM_IDX,
    CLS_FM_DAT,
    CLS_SB
};

static int isa_log_left;
static uint8_t isa_fm_idx;

#define PRM(off) (nv1->r_prm[(off) >> 2])

static int
isa_class(uint16_t port)
{
    if (port == 0x330 || port == 0x331)
        return CLS_MPU;
    if (port == 0x228 || port == 0x388)
        return CLS_FM_IDX;
    if (port == 0x229 || port == 0x389)
        return CLS_FM_DAT;
    if (port >= 0x224 && port <= 0x22f)
        return CLS_SB;
    return CLS_NONE;
}

/* The ignore bits of a class: write bit, read bit = write bit << 1. */
static int
isa_ignored(nv1_t *nv1, int cls, int read)
{
    uint32_t r = 0, bit = 0;
    switch (cls) {
        case CLS_MPU:
            r = PRM(PRM_ALOG_IGN0), bit = 0x100;
            break;
        case CLS_FM_IDX:
            r = PRM(PRM_ALOG_IGN1), bit = 0x001;
            break;
        case CLS_FM_DAT:
            r = PRM(PRM_ALOG_IGN1), bit = 0x010;
            break;
        case CLS_SB:
            r = PRM(PRM_ALOG_IGN1), bit = 0x100;
            break;
        default:
            return 1;
    }
    return !!(r & (bit << read));
}

static int
isa_decoded(nv1_t *nv1, int cls)
{
    return (PRM(PRM_ALOG) & 3) && !isa_ignored(nv1, cls, 0);
}

static void
fb_wr8(nv1_t *nv1, uint32_t off, uint8_t v)
{
    off &= nv1->vram_size - 1;
    nv1->svga.vram[off]               = v;
    nv1->svga.changedvram[off >> 12] = changeframecount;
}

static uint8_t
fb_rd8(nv1_t *nv1, uint32_t off)
{
    return nv1->svga.vram[off & (nv1->vram_size - 1)];
}

static void
isa_log(nv1_t *nv1, uint16_t port, uint8_t val, int read)
{
    int cls = isa_class(port);
    if (!(PRM(PRM_ALOG) & (read ? 2 : 1)) || isa_ignored(nv1, cls, read))
        return;
    uint32_t pos   = PRM(PRM_ALOG_POS) & (ALOG_ENTRIES - 1);
    uint32_t entry = val | (read ? 0x4000 : 0) | ((uint32_t) port << 16);
    uint32_t off   = ALOG_BASE + pos * 4;
    for (int i = 0; i < 4; i++)
        fb_wr8(nv1, off + i, entry >> (i * 8));
    PRM(PRM_ALOG_POS) = (pos + 1) & (ALOG_ENTRIES - 1);
    PRM(PRM_ALOG) |= read ? 0x20 : 0x10;
    nv1_raise(nv1, NV1_PRM + 0x100, 0x1000);
}

static uint8_t
isa_in(uint16_t port, void *priv)
{
    nv1_t *nv1 = priv;
    int    cls = isa_class(port);
    if (!isa_decoded(nv1, cls))
        return 0xff;

    uint8_t v;
    switch (cls) {
        case CLS_MPU:
            if (port & 1)
                v = (PRM(PRM_MPU_STATE) & MPU_READ_BIT) ? 0x80 : 0x00;
            else {
                v = PRM(PRM_MPU_STATE) & 0xff;
                PRM(PRM_MPU_STATE) |= MPU_READ_BIT;
            }
            break;
        case CLS_FM_IDX: /* the FM status */
            v = fb_rd8(nv1, RM_STATE + 0x318);
            break;
        default:
            v = fb_rd8(nv1, RM_STATE + 0x310 + ((port - 0x220) & 0x1f));
            break;
    }
    if (isa_log_left > 0) {
        isa_log_left--;
        pclog("NV1 ISA: in %03X = %02X (MPU_STATE %08X)\n", port, v, PRM(PRM_MPU_STATE));
    }
    isa_log(nv1, port, v, 1);
    return v;
}

static void
isa_out(uint16_t port, uint8_t val, void *priv)
{
    nv1_t *nv1 = priv;
    int    cls = isa_class(port);
    if (!isa_decoded(nv1, cls))
        return;

    switch (cls) {
        case CLS_MPU:
            fb_wr8(nv1, RM_STATE + 0x300 + (port & 1), val);
            /* Reset and UART mode: the chip's own acknowledge. */
            if ((port & 1) && (val == 0xff || val == 0x3f))
                PRM(PRM_MPU_STATE) = (PRM(PRM_MPU_STATE) & ~(MPU_READ_BIT | 0xff)) | 0xfe;
            break;
        case CLS_FM_IDX:
            isa_fm_idx = val;
            fb_wr8(nv1, RM_STATE + 0x308, val);
            break;
        case CLS_FM_DAT:
            fb_wr8(nv1, RM_STATE + 0x400 + isa_fm_idx, val);
            break;
        default:
            fb_wr8(nv1, RM_STATE + 0x300 + ((port - 0x220) & 0x1f), val);
            break;
    }
    if (isa_log_left > 0) {
        isa_log_left--;
        pclog("NV1 ISA: out %03X = %02X (ALOG %08X POS %04X MPU_STATE %08X)\n", port, val, PRM(PRM_ALOG),
              PRM(PRM_ALOG_POS), PRM(PRM_MPU_STATE));
    }
    isa_log(nv1, port, val, 0);
}

void
nv1_prm_isa_debug(nv1_t *nv1, const char *args)
{
    int n;
    if (sscanf(args, " log %d", &n) == 1) {
        isa_log_left = n;
        pclog("debug_cmd: NV1 ISA log %d\n", n);
        return;
    }
    pclog("NV1 ISA: ALOG %08X POS %04X IGNORE %08X/%08X MPU_STATE %08X PRM INTR %08X/%08X\n", PRM(PRM_ALOG),
          PRM(PRM_ALOG_POS), PRM(PRM_ALOG_IGN0), PRM(PRM_ALOG_IGN1), PRM(PRM_MPU_STATE), PRM(0x100), PRM(0x140));
}

void
nv1_prm_isa_init(nv1_t *nv1)
{
    /* Nothing unread at power-on (inferred). */
    PRM(PRM_MPU_STATE) |= MPU_READ_BIT;
    io_sethandler(0x330, 2, isa_in, NULL, NULL, isa_out, NULL, NULL, nv1);
    io_sethandler(0x224, 12, isa_in, NULL, NULL, isa_out, NULL, NULL, nv1);
    io_sethandler(0x388, 2, isa_in, NULL, NULL, isa_out, NULL, NULL, nv1);
}
