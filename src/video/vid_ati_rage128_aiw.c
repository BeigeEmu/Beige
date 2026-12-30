/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          ATI All-in-Wonder 128 Pro (AGP, Rage 128 Pro "PF" 5046h, board
 *          subsystem 1002:0028 from its BIOS, P/N 113-65621-100): the Rage 128
 *          Pro of vid_ati_rage128.c with the board's multimedia parts --
 *
 *            - ATI Rage Theater (RT100, VIP device 0): video decoder, scaler
 *              and the DVS port into the Rage 128's capture port 0. It has no
 *              data sheet: its registers and what a driver waits for are from
 *              the open-source code that drives it (X.Org/GATOS theatre.c,
 *              theatre_reg.h, theatre_detect.c, radeon_vip.c) and from ATI's
 *              Windows 98 driver as it runs here (BEIGE_AIW_LOG=1 logs every
 *              access). Its identity, sync/lock and line-count status are
 *              modelled; the rest is a register file whose decoder settings
 *              (input select, standard, output window) the capture follows.
 *            - The VIP host through which a driver reaches it: the Radeon-style
 *              VIPH registers (VIPH_REG_ADDR/DATA 80h/84h, VIPH_CONTROL C40h,
 *              VIPH_TIMEOUT_STAT C50h; channel data C00h-C0Ch), and the MPP
 *              general-purpose port (MPP_GP_ADDR/DATA 78h/7Ch, MPP_GP_CONFIG
 *              1C8h) ATI's VxD uses. Absent VIP devices (1-3) time out.
 *            - Capture port 0: fields from the Theater written into local
 *              memory by CAP0_CONFIG (field/alternating/frame buffers,
 *              single/double, decimation, mirror), windows and pitch, with the
 *              buffer interrupts; the overlay follows the port
 *              (OV0_VID_PORT_SELECT).
 *            - A TEMIC FN5AL-class PAL tuner (the BIOS's multimedia table
 *              names tuner type 0Dh, "TEMIC-FN5AL") or a Philips FI1236 for
 *              NTSC, and a Micronas MSP 3410D, on the chip's multimedia I2C
 *              master (I2C_CNTL_0/1, I2C_DATA), with the channel list, plan
 *              and audio-out cable of Beige's other TV cards.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/plat.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/i2c.h>
#include <beige/thread.h>
#include <beige/sound.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv.h>
#include "cpu.h"
#include <beige/vid_ati_rage128.h>
#include <beige/vid_ati_rage128_regs.h>

#define AIW_ROM_PATH "roms/video/ati_rage128/AIW128Pro_zerostate.VBI"

/* The tuner's and the sound processor's I2C addresses (7-bit). C6h is the
   first a Rage Theater board's tuner is looked for at (xf86-video-ati
   radeon_mm_i2c.c: FI1236_ADDR_1 C6h, then C0h); 80h the MSP's. */
#define AIW_TUNER_ADDR 0x63
#define AIW_MSP_ADDR   0x40

/* Rage Theater registers (theatre_reg.h) */
#define RT_VENDOR_DEVICE_ID  0x0000
#define RT_SUB_VENDOR_ID     0x0004
#define RT_REVISION_ID       0x000c
#define RT_VIN_PLL_FINE_CNTL 0x00d8
#define RT_HOST_READ_DATA    0x0180
#define RT_HOST_WRITE_DATA   0x0184
#define RT_HOST_RD_WT_CNTL   0x0188
#define RT_TC_STATUS         0x030c
#define RT_ADC_CNTL          0x0400
#define RT_STANDARD_SELECT   0x0408
#define RT_HS_PULSE_WIDTH    0x049c
#define RT_VS_LINE_COUNT     0x0554
#define RT_V_SCALER_CONTROL  0x0604 /* V_SCALE_RATIO 11:0, 2048 = 1:1 (theatre.c: Yin * 2048 / Yout) */
#define RT_SCALER_OUT_WINDOW 0x061c
#define RT_REGS              0x0900 /* the register space modelled */

#define RT_ID_RT100 0x4d541002u /* ATI, Rage Theater 100 (theatre_detect.c) */

/* VIP host (radeon_reg.h / radeon_vip.c) */
#define VIPH_REG_ADDR     0x0080
#define VIPH_REG_DATA     0x0084
#define VIPH_CH0_DATA     0x0c00
#define VIPH_CONTROL      0x0c40
#define VIPH_DV_LAT       0x0c44
#define VIPH_BM_CHUNK     0x0c48
#define VIPH_DV_INT       0x0c4c
#define VIPH_TIMEOUT_STAT 0x0c50
#define VIPH_END          0x0c60
#define VIPH_REG_STAT     0x10u       /* TIMEOUT_STAT: a register cycle timed out */
#define VIPH_REGR_DIS     0x01000000u /* TIMEOUT_STAT: register reads disabled */

/* MPP */
#define MPP_TB_ADDR         0x0070
#define MPP_GP_ADDR         0x0078
#define MPP_GP_DATA         0x007c
#define MPP_GP_ALT_REG_ADDR 0x0088
#define MPP_GP_ALT_REG_DATA 0x008c
#define MPP_TB_CONFIG       0x01c0
#define MPP_GP_CONFIG       0x01c8
#define MPP_GP_STROBE_SEQ   0x01cc

/* Capture */
#define CAP_BASE          0x0900
#define CAP_END           0x0a00
#define CAP_INT_CNTL      0x0908
#define CAP_INT_STATUS    0x090c
#define CAP0_BUF0_OFFSET  0x0920
#define CAP0_BUF1_OFFSET  0x0924
#define CAP0_BUF0_EVEN    0x0928
#define CAP0_BUF1_EVEN    0x092c
#define CAP0_BUF_PITCH    0x0930
#define CAP0_V_WINDOW     0x0934
#define CAP0_H_WINDOW     0x0938
#define CAP0_VBI_ODD      0x093c
#define CAP0_VBI_EVEN     0x0940
#define CAP0_VBI_V_WINDOW 0x0944
#define CAP0_VBI_H_WINDOW 0x0948
#define CAP0_TRIG_CNTL    0x0950
#define CAP0_CONFIG       0x0958
#define CAP0_ONESHOT_BUF  0x096c
#define CAP0_BUF_STATUS   0x0970
#define CAP_REG(o)        (((o) - CAP_BASE) >> 2)

#define CAP0_INT_MASK 0x000001ffu /* CAP0_BUF0..ANC1 */
#define CAP_INT_ONESHOT (1u << 6)
#define CAP_INT_VBI0    (1u << 4) /* the odd field's VBI buffer */
#define CAP_INT_VBI1    (1u << 5) /* the even field's */
#define CAP0_VBI_EN     (1u << 13)
#define VBI_BLACK       0x10      /* a raw VBI sample at black level */

#define AIW_AOUT_NONE 0
#define AIW_AOUT_LINE 1
#define AIW_AOUT_CD   2
#define AIW_AOUT_HOST 3

typedef struct aiw_t {
    rage128_t *dev;

    /* Rage Theater */
    uint32_t rt[RT_REGS / 4];
    uint32_t rt_host_ram[0x200]; /* behind HOST_RD_WT_CNTL: the TV-out FIFO / filter RAM */

    /* VIP host */
    uint32_t viph_addr;
    uint32_t viph_latch;
    uint32_t viph_control;
    uint32_t viph_timeout;
    uint32_t viph_regs[(VIPH_END - VIPH_CH0_DATA) / 4];

    /* MPP */
    uint32_t mpp[0x20 / 4]; /* 70h-8Ch */
    uint32_t mpp_tb_config;
    uint32_t mpp_gp_config;
    uint32_t mpp_gp_strobe;

    /* capture */
    uint32_t cap[(CAP_END - CAP_BASE) / 4];
    uint32_t cap_status;  /* CAP_INT_STATUS */
    int      trig_pend;   /* CAP0_TRIGGER: a one-shot asked for */
    int      vsync_cnt;
    int      bufsel;      /* the buffer pair being filled */
    int      pre_idx;     /* the buffer last completed: 0 BUF0, 1 BUF0_EVEN, 2 BUF1, 3 BUF1_EVEN */
    int      cur_idx;
    int      pre_field;
    int      vbi_pre;     /* the VBI buffer last filled: 0 odd, 1 even */
    uint32_t frame_base;  /* frame buffers: the frame's top line, latched at frame start */
    int      frame_latched;
    uint32_t frame_wr[2]; /* each pair: the address last written to BUFn or BUFn_EVEN */
    uint8_t  line[4096];
    uint8_t  sline[2048];

    /* video in */
    vinput_t     *vin;
    pc_timer_t    timer;
    vinput_src_t *snow;
    vinput_src_t *bars;
    tv_chanlist_t *chans;
    tv_chan_t    *tuned;
    int           plan;
    int           pal;

    /* tuner and sound */
    tvtuner_t *tuner;
    msp34xx_t *msp;
    int        aout;
    void      *snd;
    void      *ain; /* Beige: the signal for the sound card's ADC */
    vinput_src_t *asrc;
    uint64_t   a_pos;
    double     a_frac;
    int16_t   *a_buf;
    int        a_buf_len;
    int16_t    a_last[2];

    int log;
} aiw_t;

static void
aiw_log(const aiw_t *aiw, const char *fmt, ...)
{
    va_list ap;

    if (!aiw->log)
        return;
    va_start(ap, fmt);
    pclog_ex(fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------------
   Rage Theater
   ------------------------------------------------------------------------ */

/* The connector the decoder's input select names: INPUT_SELECT (ADC_CNTL
   2:0) 0 is the tuner (the multimedia table's input 0, type 1),
   STANDARD_YC (STANDARD_SELECT bit 2) S-Video, else composite. */
static int
rt_input(const aiw_t *aiw)
{
    if (aiw->rt[RT_STANDARD_SELECT >> 2] & 4)
        return TV_INPUT_SVIDEO;
    if ((aiw->rt[RT_ADC_CNTL >> 2] & 7) == 0)
        return -1; /* the tuner */
    return TV_INPUT_COMPOSITE;
}

static uint32_t
rt_read(aiw_t *aiw, uint32_t reg)
{
    reg &= 0xffc;
    switch (reg) {
        case RT_VENDOR_DEVICE_ID:
            return RT_ID_RT100;
        case RT_SUB_VENDOR_ID:
            return 0x00281002;
        case RT_REVISION_ID:
            return 0x00000001;
        case RT_VIN_PLL_FINE_CNTL:
            /* VIN_MNFLIP_DONE: the PLL took its new dividers */
            return aiw->rt[reg >> 2] | (1u << 24);
        case RT_TC_STATUS:
            return 0x003c0000; /* FIFOs empty, no channel busy */
        case RT_HS_PULSE_WIDTH:
            {
                /* H_SYNC_PULSE_WIDTH, HS_GENLOCKED (8), HS_SYNC_IN_WIN (9):
                   theatre.c waits for HS_GENLOCKED after a connector change */
                uint32_t v = 0x40;

                if (vinput_has_signal(aiw->vin))
                    v |= (1u << 8) | (1u << 9);
                return v;
            }
        case RT_VS_LINE_COUNT:
            {
                /* VS_LINE_COUNT 9:0 (the line now decoded), INTERLACE_DETECTED
                   15, VS_DETECTED_LINES 25:16 (lines a frame) */
                const int    total  = aiw->pal ? 625 : 525;
                const double period = vinput_field_period(aiw->vin);
                const double t      = (double) (vinput_time_us(aiw->vin) % (uint64_t) (period > 1.0 ? period : 1.0));
                const int    lines  = (total + 1) / 2;
                int          line   = (int) (t * lines / period);

                if (line >= lines)
                    line = lines - 1;
                if (!vinput_has_signal(aiw->vin))
                    return 0;
                return (uint32_t) line | (1u << 15) | ((uint32_t) total << 16);
            }
        default:
            if (reg < RT_REGS)
                return aiw->rt[reg >> 2];
            return 0;
    }
}

static void
rt_write(aiw_t *aiw, uint32_t reg, uint32_t val)
{
    reg &= 0xffc;
    if (reg == RT_HOST_RD_WT_CNTL) {
        /* The host port into the TV-out encoder's internal RAM (as Radeon's
           TV_HOST_RD_WT_CNTL): address 8:0, HOST_FIFO_RD 12 / its ack 13,
           HOST_FIFO_WT 14 / its ack 15. The video BIOS writes 41xxh and waits
           for the write ack; an ack is there at once and goes with the request. */
        const uint32_t a = val & 0x1ff;

        val &= ~((1u << 13) | (1u << 15));
        if (val & (1u << 12)) {
            aiw->rt[RT_HOST_READ_DATA >> 2] = aiw->rt_host_ram[a];
            val |= 1u << 13;
        }
        if (val & (1u << 14)) {
            aiw->rt_host_ram[a] = aiw->rt[RT_HOST_WRITE_DATA >> 2];
            val |= 1u << 15;
        }
    }
    if (reg < RT_REGS)
        aiw->rt[reg >> 2] = val;
}

static void
rt_reset(aiw_t *aiw)
{
    memset(aiw->rt, 0, sizeof(aiw->rt));
    memset(aiw->rt_host_ram, 0, sizeof(aiw->rt_host_ram));
    aiw->rt[RT_ADC_CNTL >> 2] = 0x03252338; /* RT_ADC_CNTL_DEFAULT */
}

/* ------------------------------------------------------------------------
   VIP host
   ------------------------------------------------------------------------ */

/* A register cycle on the VIP bus: device (address 15:14) 0 is the Rage
   Theater; the others are not fitted and time out. */
static int
vip_cycle(aiw_t *aiw, uint32_t addr, int write, uint32_t *val)
{
    const int dev = (addr >> 14) & 3;

    if ((dev != 0) || (addr & 0x1000)) {
        /* no device, or a FIFO cycle: the host's timeout */
        aiw->viph_timeout |= VIPH_REG_STAT;
        if (!write)
            *val = 0xffffffff;
        aiw_log(aiw, "AIW VIP: %s %04X: timeout\n", write ? "write" : "read", addr);
        return 0;
    }
    if (write) {
        rt_write(aiw, addr & 0xfff, *val);
        aiw_log(aiw, "AIW RT: %03X <- %08X\n", addr & 0xfff, *val);
    } else {
        *val = rt_read(aiw, addr & 0xfff);
        aiw_log(aiw, "AIW RT: %03X -> %08X\n", addr & 0xfff, *val);
    }
    return 1;
}

static int
viph_read(aiw_t *aiw, uint32_t off, uint32_t *val)
{
    switch (off) {
        case VIPH_REG_ADDR:
            *val = aiw->viph_addr;
            return 1;
        case VIPH_REG_DATA:
            /* With REGR_DIS clear a read starts the cycle at the address
               (radeon_vip.c's dummy read); the value is there at once, and a
               read with REGR_DIS set returns it. */
            if (!(aiw->viph_timeout & VIPH_REGR_DIS))
                vip_cycle(aiw, aiw->viph_addr & ~0x2000u, 0, &aiw->viph_latch);
            *val = aiw->viph_latch;
            return 1;
        case VIPH_CONTROL:
            *val = aiw->viph_control & ~0x2000u; /* never busy */
            return 1;
        case VIPH_TIMEOUT_STAT:
            *val = aiw->viph_timeout;
            return 1;
        default:
            if ((off >= VIPH_CH0_DATA) && (off < VIPH_END)) {
                *val = aiw->viph_regs[(off - VIPH_CH0_DATA) >> 2];
                return 1;
            }
            return 0;
    }
}

static int
viph_write(aiw_t *aiw, uint32_t off, uint32_t val, uint32_t mask)
{
    switch (off) {
        case VIPH_REG_ADDR:
            aiw->viph_addr = (aiw->viph_addr & ~mask) | (val & mask);
            return 1;
        case VIPH_REG_DATA:
            {
                uint32_t v = val;

                if (!(aiw->viph_addr & 0x2000))
                    vip_cycle(aiw, aiw->viph_addr, 1, &v);
                return 1;
            }
        case VIPH_CONTROL:
            aiw->viph_control = (aiw->viph_control & ~mask) | (val & mask);
            return 1;
        case VIPH_TIMEOUT_STAT:
            /* the low byte's status bits clear when written 1; the rest is
               stored (REGR_DIS, the interrupt enables) */
            aiw->viph_timeout &= ~(val & mask & 0xffu);
            aiw->viph_timeout = (aiw->viph_timeout & ~(mask & 0xffffff00u)) | (val & mask & 0xffffff00u);
            return 1;
        default:
            if ((off >= VIPH_CH0_DATA) && (off < VIPH_END)) {
                uint32_t *r = &aiw->viph_regs[(off - VIPH_CH0_DATA) >> 2];

                *r = (*r & ~mask) | (val & mask);
                return 1;
            }
            return 0;
    }
}

/* ------------------------------------------------------------------------
   MPP general-purpose port: a byte-wide window on the VIP device's
   registers (address 15:14 the device, 11:0 the register byte), bytes per
   access by MPP_GP_FORMAT, address incremented by MPP_GP_AUTO_INC_EN.
   ------------------------------------------------------------------------ */

static int
mpp_bytes(const aiw_t *aiw)
{
    return (((aiw->mpp_gp_config >> 6) & 3) & 1) ? 2 : 1;
}

static void
mpp_inc(aiw_t *aiw, int n)
{
    uint32_t *a  = &aiw->mpp[(MPP_GP_ADDR - MPP_TB_ADDR) >> 2];
    const int ai = (aiw->mpp_gp_config >> 20) & 3;

    if (ai == 2)
        *a = (*a & ~0xffffu) | ((*a + n) & 0xffffu);
    else if (ai == 3)
        *a = (*a & ~3u) | ((*a + n) & 3u);
}

static uint32_t
mpp_data_read(aiw_t *aiw)
{
    const uint32_t a = aiw->mpp[(MPP_GP_ADDR - MPP_TB_ADDR) >> 2] & 0xffff;
    const int      n = mpp_bytes(aiw);
    uint32_t       v = 0;
    uint32_t       r;

    if (!vip_cycle(aiw, a & ~3u & 0xcfffu, 0, &r))
        return 0xff;
    for (int i = 0; i < n; i++)
        v |= ((r >> (((a + i) & 3) * 8)) & 0xff) << (i * 8);
    mpp_inc(aiw, n);
    return v;
}

static void
mpp_data_write(aiw_t *aiw, uint32_t val)
{
    const uint32_t a = aiw->mpp[(MPP_GP_ADDR - MPP_TB_ADDR) >> 2] & 0xffff;
    const int      n = mpp_bytes(aiw);
    uint32_t       r;

    if (!vip_cycle(aiw, a & ~3u & 0xcfffu, 0, &r))
        return;
    for (int i = 0; i < n; i++) {
        const int sh = ((a + i) & 3) * 8;

        r = (r & ~(0xffu << sh)) | (((val >> (i * 8)) & 0xff) << sh);
    }
    vip_cycle(aiw, a & ~3u & 0xcfffu, 1, &r);
    mpp_inc(aiw, n);
}

/* ------------------------------------------------------------------------
   Capture port 0
   ------------------------------------------------------------------------ */

static void
cap_irq_update(aiw_t *aiw)
{
    const int on = (aiw->cap_status & aiw->cap[CAP_REG(CAP_INT_CNTL)] & 0x01ff01ffu) != 0;

    if (on != (int) atomic_load(&aiw->dev->board_irq)) {
        atomic_store(&aiw->dev->board_irq, (unsigned) on);
        rage128_gen_int_update(aiw->dev);
    }
}

/* Store a line into local memory as the bus master does (dirty pages, the
   GPU backends' views). */
static void
cap_vram_store(aiw_t *aiw, uint32_t a, const uint8_t *src, uint32_t len)
{
    rage128_t *dev  = aiw->dev;
    svga_t    *svga = &dev->svga;

    while (len) {
        uint32_t run;

        a &= dev->vram_mask;
        run = dev->vram_mask + 1u - a;
        if (run > len)
            run = len;
        if (dev->synctel)
            rage128_synctel_cpu_write(dev, a, run);
        if (dev->gpu)
            rage128_gpu_cpu_access(dev, a, run, 1);
        memcpy(&svga->vram[a], src, run);
        for (uint32_t o = 0; o < run; o += 0x1000u)
            svga->changedvram[(a + o) >> 12] = svga->monitor->mon_changeframecount;
        svga->changedvram[(a + run - 1u) >> 12] = svga->monitor->mon_changeframecount;
        r128_vram_hnew(dev, a, run);
        a += run;
        src += run;
        len -= run;
    }
}

/* The Theater's output line l of this field: the decoded active line scaled
   to out_w x out_l (see cap_field), in the source's YUYV. */
static const uint8_t *
rt_out_line(aiw_t *aiw, int l, int out_w, int out_l)
{
    const int srcw  = vinput_width(aiw->vin);
    const int srcl  = vinput_field_lines(aiw->vin);
    const int sl    = (out_l == srcl) ? l : (l * srcl) / out_l;
    const uint8_t *in;

    if ((sl < 0) || (sl >= srcl))
        return NULL;
    in = vinput_line(aiw->vin, sl);
    if (out_w == srcw)
        return in;
    for (int p = 0; p < out_w; p += 2) {
        const int sp = ((p * srcw) / out_w) & ~1;

        memcpy(&aiw->sline[p * 2], &in[sp * 2], 4);
    }
    return aiw->sline;
}

/* The VBI window of a field: with CAP0_VBI_EN, lines VBI_V_START..VBI_V_END of
   the stream (ATI's driver: 0-24) go to VBI_ODD_OFFSET or VBI_EVEN_OFFSET by
   field, VBI_H_WIDTH raw 8-bit samples each (the driver: 2000), packed at that
   width, and the field raises CAP0_VBI0 or CAP0_VBI1. The samples are the
   line's waveform at the rate ATI's WDM driver gives the VBI codecs in its
   KS_VBI_FRAME_INFO and KS_VBIINFOHEADER (ATIVRVXX.SYS, 525 lines: 28.636363
   MHz, lines 10-21, 1600 samples from 7.80 us after 0H; 625 lines: 29.498 MHz,
   lines 7-23, 2000 samples from 7.32 us): the source's teletext (625 lines) or
   line 21 captions (525) from vid_vbi.c, blanking at black level (10h) and
   white at EBh. On 525 lines stream line n is line n + 2 of the field: the
   driver captures stream lines 0-20 and hands stream lines 8-19 to the codecs
   as lines 10-21 (seen in the guest: a waveform put on stream line 11 reached
   the codecs as line 13). On 625 lines it captures stream lines 0-24 and hands
   stream lines 7-23 to the codecs as lines 7-23 (seen: the KS buffer's first
   line is the window's line 7), so there stream line n is line n
   (VBI_LINE_OFS). The driver also labels the buffer of our field 0
   (CAP0_VBI_ODD) as the second field, so each window gets the other field's
   data -- the field before it, one field late: with this field's own, the CC
   Decoder read only field 2's null pairs as field 1 and showed nothing. */
#define VBI_RATE(pal)  ((pal) ? 29498000.0 : 28636363.0)
#define VBI_T0_US(pal) ((pal) ? 7.32 : 7.80)
#define VBI_WHITE   0xeb
#define VBI_LINE_OFS(pal) ((pal) ? 0 : 2) /* stream line -> field line */
static void
cap_vbi(aiw_t *aiw, int field)
{
    const uint32_t vw    = aiw->cap[CAP_REG(CAP0_VBI_V_WINDOW)];
    const uint32_t hw    = aiw->cap[CAP_REG(CAP0_VBI_H_WINDOW)];
    const int      first = vw & 0xfff;
    const int      last  = (vw >> 16) & 0xfff;
    uint32_t       width = (hw >> 16) & 0xffc;
    uint32_t       base  = aiw->cap[CAP_REG(field ? CAP0_VBI_EVEN : CAP0_VBI_ODD)];
    const int      pal   = vinput_is_pal(aiw->vin);

    if (width > sizeof(aiw->line))
        width = sizeof(aiw->line);
    if (width && (last >= first)) {
        static uint32_t logged_vw, logged_hw;

        if ((vw != logged_vw) || (hw != logged_hw)) {
            pclog("AIW 128 Pro: VBI window lines %i-%i, H %08X (%u samples)\n", first, last, hw, width);
            logged_vw = vw;
            logged_hw = hw;
        }
        for (int l = first; l <= last; l++, base += width) {
            vinput_vbi_raw(aiw->vin, 1, l + VBI_LINE_OFS(pal), aiw->line, (int) width, VBI_RATE(pal), VBI_T0_US(pal), VBI_BLACK, VBI_WHITE);
            cap_vram_store(aiw, base, aiw->line, width);
        }
    }
    aiw->vbi_pre = field;
    aiw->cap_status |= field ? CAP_INT_VBI1 : CAP_INT_VBI0;
}

/* Frame buffers (CAP0_BUF_TYPE 2): the chip takes a frame's address when the
   frame starts, so a write while a frame is being captured is for the next
   one. The frame's first (odd) field goes at its top line, the even field
   pitch / 2 lower (pitch is two lines). ATI's own weave set-up puts BUF0 at
   the top and BUF0_EVEN = BUF0 + width. ATI's WDM driver (TV-on-Demand),
   after that set-up, queues each further frame by writing its top line to
   one register only -- the one of the field whose interrupt it is handling,
   BUF0 or BUF0_EVEN by its phase -- one frame ahead: so a pair that is not
   BUF0 + pitch / 2 starts the frame at the address last written. */
static void
cap_frame_latch(aiw_t *aiw, uint32_t pitch)
{
    const uint32_t b0 = aiw->cap[CAP_REG(aiw->bufsel ? CAP0_BUF1_OFFSET : CAP0_BUF0_OFFSET)];
    const uint32_t ev = aiw->cap[CAP_REG(aiw->bufsel ? CAP0_BUF1_EVEN : CAP0_BUF0_EVEN)];

    aiw->frame_base    = (ev == b0 + pitch / 2) ? b0 : aiw->frame_wr[aiw->bufsel & 1];
    aiw->frame_latched = 1;
}

static void
cap_field(aiw_t *aiw)
{
    const uint32_t cfg     = aiw->cap[CAP_REG(CAP0_CONFIG)];
    const uint32_t trig    = aiw->cap[CAP_REG(CAP0_TRIG_CNTL)];
    const int      field   = vinput_field(aiw->vin); /* 0 odd, 1 even */
    const int      cont    = cfg & 1;
    const int      buftype = (cfg >> 4) & 3;
    const int      nbuf    = ((cfg >> 7) & 3) ? 2 : 1;
    const int      hdown   = 1 << ((cfg >> 19) & 3);
    const int      vdown   = 1 << ((cfg >> 21) & 3);
    const int      mirror  = (cfg >> 9) & 1;
    const int      yfirst  = (cfg >> 29) & 1;
    const uint32_t outwin  = aiw->rt[RT_SCALER_OUT_WINDOW >> 2];
    const int      srcw    = vinput_width(aiw->vin);
    const int      srcl    = vinput_field_lines(aiw->vin);
    const int      vratio  = aiw->rt[RT_V_SCALER_CONTROL >> 2] & 0xfff;
    int            out_w   = outwin & 0x3ff;
    int            out_l;
    uint32_t       pitch   = aiw->cap[CAP_REG(CAP0_BUF_PITCH)] & 0xffc;
    uint32_t       hwin    = aiw->cap[CAP_REG(CAP0_H_WINDOW)];
    uint32_t       vwin    = aiw->cap[CAP_REG(CAP0_V_WINDOW)];
    int            width   = (hwin >> 16) & 0xffc;      /* bytes */
    int            hstart  = hwin & 0xfff;               /* bytes */
    int            vstart  = vwin & 0xfff;
    int            lines   = (int) ((vwin >> 16) & 0xfff) - vstart + 1;
    int            vskip;
    int            oneshot = 0;
    int            idx;
    uint32_t       base;
    static const uint32_t idx_reg[4] = { CAP0_BUF0_OFFSET, CAP0_BUF0_EVEN, CAP0_BUF1_OFFSET, CAP0_BUF1_EVEN };

    aiw->vsync_cnt = (aiw->vsync_cnt + 1) & 0xff;
    if (!(trig & 0x10))
        return;
    if (!cont) {
        if (!aiw->trig_pend)
            return;
        oneshot = 1;
    }
    if (cont && (cfg & CAP0_VBI_EN))
        cap_vbi(aiw, field);

    if ((out_w < 2) || (out_w > srcw))
        out_w = srcw;
    out_w &= ~1;
    /* The lines a field: the active lines through the vertical scaler
       (V_SCALE_RATIO, 2048 = 1:1; it only scales down). SCALER_OUT_WINDOW's
       V_OUT_WIND_WIDTH (25:16) is a window on the output, not its size:
       ATI's WDM driver leaves it at 496 for a 288-line PAL field with the
       ratio 80Eh. */
    out_l = (vratio > 2048) ? (srcl * 2048) / vratio : srcl;
    if (((outwin >> 16) & 0x3ff) && (out_l > (int) ((outwin >> 16) & 0x3ff)))
        out_l = (outwin >> 16) & 0x3ff;
    if (out_l < 1)
        out_l = srcl;
    /* CAP0_V_WINDOW counts the field's lines as the stream numbers them:
       the picture starts at line 23 (625 lines) or 21 (525); what the
       window takes before that is blanking, and a later start loses the
       picture's first lines. */
    vskip = vstart - (aiw->pal ? 23 : 21);
    if ((vstart == 0) || (vskip > out_l) || (vskip < -64))
        vskip = 0;
    if ((width <= 0) || (width > (int) sizeof(aiw->line)))
        width = out_w * 2;
    if (hstart >= out_w * 2)
        hstart = 0;
    if (lines <= 0)
        lines = out_l;

    if (buftype == 0)
        idx = aiw->bufsel * 2;
    else
        idx = aiw->bufsel * 2 + (field ? 1 : 0);
    if (oneshot)
        base = aiw->cap[CAP_REG(CAP0_ONESHOT_BUF)];
    else if (buftype == 2) {
        if (!aiw->frame_latched)
            cap_frame_latch(aiw, pitch);
        base = aiw->frame_base + (field ? pitch / 2 : 0);
    } else
        base = aiw->cap[CAP_REG(idx_reg[idx])];
    aiw->cur_idx = idx;

    for (int l = 0; l < lines; l++) {
        const int      ol  = l * vdown + vskip;
        const uint8_t *src = ((ol >= 0) && (ol < out_l)) ? rt_out_line(aiw, ol, out_w, out_l) : NULL;
        int            n   = 0;

        /* The port stores the stream's bytes as they come: Cb Y Cr Y
           (ITU-R 656), which is the overlay's "YVYU422" (UYVY) format, the
           one ATI's driver sets for its video-port surface. CAP0_CONFIG
           bit 29 (VIDEO_IN_VYUY422) swaps each pair: Y first. */
        for (int b = 0; b + 3 < width; b += 4) {
            const int s = hstart + b * hdown;

            if (src && ((s + 3) < out_w * 2)) {
                const uint8_t *q = &src[s & ~3];

                aiw->line[b ^ yfirst]       = q[1];
                aiw->line[(b + 1) ^ yfirst] = q[0];
                aiw->line[(b + 2) ^ yfirst] = q[3];
                aiw->line[(b + 3) ^ yfirst] = q[2];
            } else {
                aiw->line[b ^ yfirst]       = 128;
                aiw->line[(b + 1) ^ yfirst] = 16;
                aiw->line[(b + 2) ^ yfirst] = 128;
                aiw->line[(b + 3) ^ yfirst] = 16;
            }
            n = b + 4;
        }
        if (mirror) {
            for (int b = 0, e = n - 4; b < e; b += 4, e -= 4) {
                uint8_t t[4];

                memcpy(t, &aiw->line[b], 4);
                memcpy(&aiw->line[b], &aiw->line[e], 4);
                memcpy(&aiw->line[e], t, 4);
            }
        }
        cap_vram_store(aiw, base + (uint32_t) l * pitch, aiw->line, (uint32_t) n);
    }

    {
        static int nlog;

        if (aiw->log && ((aiw->log > 2) || !(nlog++ & 63)))
            aiw_log(aiw, "AIW CAP0: field %d -> buf %d at %08X, %d lines of %d bytes, pitch %u (cfg %08X, out %dx%d)\n",
                    field, idx, base, lines, width, pitch, cfg, out_w, out_l);
    }

    aiw->pre_idx   = idx;
    aiw->pre_field = field;
    if (oneshot) {
        aiw->trig_pend = 0;
        aiw->cap_status |= CAP_INT_ONESHOT;
    } else {
        aiw->cap_status |= 1u << idx;
        aiw->dev->cap_flip_buf = (buftype == 2) ? (idx & ~1) : idx;
        /* the next pair after a field (field buffers) or a frame's even field */
        if ((buftype == 0) || field)
            aiw->bufsel = (aiw->bufsel + 1) % nbuf;
        /* the next frame starts now, before the driver hears of this one */
        if ((buftype == 2) && field)
            cap_frame_latch(aiw, pitch);
    }
    cap_irq_update(aiw);
}

static int
cap_read(aiw_t *aiw, uint32_t off, uint32_t *val)
{
    switch (off) {
        case CAP_INT_STATUS:
            *val = aiw->cap_status;
            break;
        case CAP0_TRIG_CNTL:
            *val = (aiw->trig_pend ? 1 : 0) | (aiw->cap[CAP_REG(off)] & 0x10) | ((uint32_t) aiw->vsync_cnt << 8);
            break;
        case CAP0_CONFIG:
            *val = (aiw->cap[CAP_REG(off)] & ~0x0cu) | ((aiw->bufsel & 1) << 2);
            break;
        case CAP0_BUF_STATUS:
            *val = (uint32_t) (aiw->pre_idx & 3) | ((uint32_t) (aiw->cur_idx & 3) << 2)
                   | ((uint32_t) aiw->pre_field << 4) | ((uint32_t) (vinput_field(aiw->vin) & 1) << 6)
                   | ((uint32_t) aiw->vbi_pre << 8) | ((uint32_t) (vinput_field(aiw->vin) & 1) << 9);
            break;
        default:
            *val = aiw->cap[CAP_REG(off)];
            break;
    }
    return 1;
}

static int
cap_write(aiw_t *aiw, uint32_t off, uint32_t val, uint32_t mask)
{
    uint32_t *r = &aiw->cap[CAP_REG(off)];

    switch (off) {
        case CAP_INT_STATUS:
            aiw->cap_status &= ~(val & mask);
            cap_irq_update(aiw);
            return 1;
        case CAP0_TRIG_CNTL:
            if (mask & val & 1)
                aiw->trig_pend = 1;
            if (mask & val & 0x10000)
                aiw->vsync_cnt = 0;
            if (mask & val & 0x10 & ~*r)
                aiw->frame_latched = 0;
            *r = (*r & ~mask) | (val & mask & 0x10);
            if (!(*r & 0x10))
                aiw->dev->cap_flip_buf = -1;
            return 1;
        case CAP0_CONFIG:
            if (mask & 8)
                aiw->bufsel = (val >> 3) & 1;
            if ((val ^ *r) & mask & 0x30)
                aiw->frame_latched = 0;
            *r = (*r & ~mask) | (val & mask);
            return 1;
        case CAP_INT_CNTL:
            *r = (*r & ~mask) | (val & mask);
            cap_irq_update(aiw);
            return 1;
        case CAP0_BUF0_OFFSET:
        case CAP0_BUF0_EVEN:
        case CAP0_BUF1_OFFSET:
        case CAP0_BUF1_EVEN:
            *r = (*r & ~mask) | (val & mask);
            aiw->frame_wr[(off == CAP0_BUF1_OFFSET) || (off == CAP0_BUF1_EVEN)] = *r;
            return 1;
        default:
            *r = (*r & ~mask) | (val & mask);
            return 1;
    }
}

static void
cap_reset(aiw_t *aiw)
{
    memset(aiw->cap, 0, sizeof(aiw->cap));
    aiw->cap[CAP_REG(CAP0_CONFIG)] = 0x0c010000; /* FAKE_FIELD_EN, HDWNS_DEC, VDWNS_DEC */
    aiw->cap[CAP_REG(0x09c8)]      = 0x0c010000; /* CAP1_CONFIG */
    aiw->cap_status = 0;
    aiw->trig_pend  = 0;
    aiw->bufsel     = 0;
    aiw->frame_latched = 0;
    aiw->pre_idx = aiw->cur_idx = 0;
    aiw->dev->cap_flip_buf = -1;
    atomic_store(&aiw->dev->board_irq, 0);
}

/* ------------------------------------------------------------------------
   The chip's register hooks
   ------------------------------------------------------------------------ */

static int
aiw_reg_read(void *priv, uint32_t off, uint32_t *val)
{
    aiw_t *aiw = (aiw_t *) priv;
    int    ret = 0;

    if ((off >= VIPH_CH0_DATA && off < VIPH_END) || (off == VIPH_REG_ADDR) || (off == VIPH_REG_DATA))
        ret = viph_read(aiw, off, val);
    else if ((off >= CAP_BASE) && (off < CAP_END))
        ret = cap_read(aiw, off, val);
    else if ((off >= MPP_TB_ADDR) && (off < 0x0090)) {
        if (off == MPP_GP_DATA)
            *val = mpp_data_read(aiw);
        else
            *val = aiw->mpp[(off - MPP_TB_ADDR) >> 2];
        ret = 1;
    } else if (off == MPP_TB_CONFIG) {
        *val = aiw->mpp_tb_config;
        ret  = 1;
    } else if (off == MPP_GP_CONFIG) {
        *val = aiw->mpp_gp_config;
        ret  = 1;
    } else if (off == MPP_GP_STROBE_SEQ) {
        *val = aiw->mpp_gp_strobe;
        ret  = 1;
    }
    /* BEIGE_AIW_LOG=2 also logs the status reads an interrupt handler makes */
    if (ret && aiw->log && ((aiw->log > 1) || off < CAP_BASE || off >= CAP_END || (off != CAP0_BUF_STATUS && off != CAP_INT_STATUS)))
        aiw_log(aiw, "AIW: read  %04X = %08X\n", off, *val);
    return ret;
}

static int
aiw_reg_write(void *priv, uint32_t off, uint32_t val, uint32_t mask)
{
    aiw_t *aiw = (aiw_t *) priv;
    int    ret = 0;

    if ((off >= VIPH_CH0_DATA && off < VIPH_END) || (off == VIPH_REG_ADDR) || (off == VIPH_REG_DATA))
        ret = viph_write(aiw, off, val, mask);
    else if ((off >= CAP_BASE) && (off < CAP_END))
        ret = cap_write(aiw, off, val, mask);
    else if ((off >= MPP_TB_ADDR) && (off < 0x0090)) {
        if (off == MPP_GP_DATA)
            mpp_data_write(aiw, val);
        else {
            uint32_t *r = &aiw->mpp[(off - MPP_TB_ADDR) >> 2];

            *r = (*r & ~mask) | (val & mask);
        }
        ret = 1;
    } else if (off == MPP_TB_CONFIG) {
        aiw->mpp_tb_config = (aiw->mpp_tb_config & ~mask) | (val & mask);
        ret                = 1;
    } else if (off == MPP_GP_CONFIG) {
        aiw->mpp_gp_config = (aiw->mpp_gp_config & ~mask) | (val & mask);
        ret                = 1;
    } else if (off == MPP_GP_STROBE_SEQ) {
        aiw->mpp_gp_strobe = (aiw->mpp_gp_strobe & ~mask) | (val & mask);
        ret                = 1;
    }
    if (ret)
        aiw_log(aiw, "AIW: write %04X = %08X (mask %08X)\n", off, val, mask);
    return ret;
}

/* ------------------------------------------------------------------------
   Tuner, sound and the field clock
   ------------------------------------------------------------------------ */

static void
aiw_tv_update(aiw_t *aiw)
{
    const int     input = rt_input(aiw);
    tv_chan_t    *ch    = NULL;
    vinput_src_t *src   = NULL;
    int           off   = 0;

    if (input < 0) {
        const int band = tvtuner_band(aiw->tuner);

        if (aiw->chans)
            ch = tv_chanlist_find(aiw->chans, band, tvtuner_freq(aiw->tuner), &off);
        tvtuner_set_afc(aiw->tuner, off, ch != NULL);
        src = (ch && (band != TV_BAND_FM)) ? tv_chan_source(aiw->chans, ch) : aiw->snow;
    } else {
        if (aiw->chans)
            ch = tv_chanlist_input(aiw->chans, input);
        /* no channel list: the sockets carry the test pattern */
        src = ch ? tv_chan_source(aiw->chans, ch) : (aiw->chans ? NULL : aiw->bars);
    }
    if (ch != aiw->tuned) {
        if (ch)
            pclog("All-in-Wonder 128 Pro: %s (%s)\n", ch->name, ch->url);
        aiw->tuned = ch;
    }
    vinput_set_source(aiw->vin, src);

    /* what the MSP 3410D detects: the tuned channel's sound carrier */
    {
        tv_chan_t *tch       = NULL;
        int        stereo    = 0;
        int        bilingual = 0;
        int        std;
        const int  fm = (tvtuner_band(aiw->tuner) == TV_BAND_FM);

        if (aiw->chans)
            tch = (input < 0) ? ch : tv_chanlist_find(aiw->chans, tvtuner_band(aiw->tuner), tvtuner_freq(aiw->tuner), &off);
        if (tch && tch->src)
            vinput_src_audio_info(tch->src, &stereo, &bilingual);
        switch (aiw->plan) {
            case TV_PLAN_PAL_I:
                std = 0x000a;
                break;
            case TV_PLAN_PAL_DK:
            case TV_PLAN_PAL_DK_CN:
                std = 0x0004;
                break;
            case TV_PLAN_NTSC_AIR:
            case TV_PLAN_NTSC_CABLE:
                std = 0x0020;
                break;
            default:
                std = 0x0003;
                break;
        }
        if (fm)
            std = 0x0040;
        msp34xx_set_signal(aiw->msp, tch != NULL, stereo, bilingual, std);
    }
}

/* The audio-out jack: the MSP 3410D's output, the tuned channel's sound or
   the audio-in socket's, by its source, matrix and volume. */
static vinput_src_t *
aiw_aout_route(aiw_t *aiw, double *gain, int *matrix)
{
    tv_chan_t *ch = NULL;
    int        sel;
    int        off;

    *gain = msp34xx_output(aiw->msp, &sel, matrix);
    if ((*gain <= 0.0) || !aiw->chans)
        return NULL;
    if (sel == MSP_SRC_SCART) {
        ch = tv_chanlist_input(aiw->chans, TV_INPUT_COMPOSITE);
        if (!ch)
            ch = tv_chanlist_input(aiw->chans, TV_INPUT_SVIDEO);
    } else
        ch = tv_chanlist_find(aiw->chans, tvtuner_band(aiw->tuner), tvtuner_freq(aiw->tuner), &off);
    return ch ? tv_chan_source(aiw->chans, ch) : NULL;
}

static void
aiw_aout_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    aiw_t        *aiw  = (aiw_t *) priv;
    const int     rate = (sound_sample_rate > 0) ? sound_sample_rate : 48000;
    const double  step = 48000.0 / (double) rate;
    double        gain;
    int           matrix;
    int           n;
    int           stereo;
    int           bilingual;
    int64_t       now;
    vinput_src_t *src = aiw_aout_route(aiw, &gain, &matrix);

    if (src != aiw->asrc) {
        pclog("All-in-Wonder 128 Pro: audio-out %s, gain %.3f, matrix %i\n", src ? "a source" : "nothing", gain, matrix);
        vinput_src_activate(src, 1);
        vinput_src_activate(aiw->asrc, 0);
        aiw->asrc = src;
    }
    if (!src)
        return;

    /* the sound follows the picture's clock; resynchronised when they part */
    now = (int64_t) (vinput_time_us(aiw->vin) * 48 / 1000);
    if (((int64_t) aiw->a_pos < now - 9600) || ((int64_t) aiw->a_pos > now + 9600))
        aiw->a_pos = (uint64_t) now;

    n = (int) (aiw->a_frac + (double) len * step);
    if (n + 1 > aiw->a_buf_len) {
        aiw->a_buf_len = n + 64;
        aiw->a_buf     = realloc(aiw->a_buf, (size_t) aiw->a_buf_len * 4);
    }
    aiw->a_buf[0] = aiw->a_last[0];
    aiw->a_buf[1] = aiw->a_last[1];
    if (n > 0) {
        vinput_src_audio(src, aiw->a_buf + 2, n, aiw->a_pos * 1000 / 48);
        aiw->a_pos += n;
    }

    vinput_src_audio_info(src, &stereo, &bilingual);
    for (int i = 0; i < len; i++) {
        const double pos = aiw->a_frac + (double) i * step;
        int          k   = (int) pos;
        const double f   = pos - (double) k;
        int          k1  = k + 1;
        double       l;
        double       r;
        double       out[2];

        if (k > n)
            k = n;
        if (k1 > n)
            k1 = n;
        l = aiw->a_buf[k * 2] * (1.0 - f) + aiw->a_buf[k1 * 2] * f;
        r = aiw->a_buf[k * 2 + 1] * (1.0 - f) + aiw->a_buf[k1 * 2 + 1] * f;
        switch (matrix) {
            case MSP_MATRIX_A:
                out[0] = out[1] = bilingual ? l : (l + r) * 0.5;
                break;
            case MSP_MATRIX_MONO:
                out[0] = out[1] = (l + r) * 0.5;
                break;
            case MSP_MATRIX_B:
                out[0] = out[1] = r;
                break;
            default:
                out[0] = l;
                out[1] = r;
                break;
        }
        out[0] *= gain;
        out[1] *= gain;
        if ((aiw->aout == AIW_AOUT_CD) || (aiw->aout == AIW_AOUT_LINE))
            sound_ain_write(aiw->ain, (aiw->aout == AIW_AOUT_CD) ? SOUND_AIN_CD : SOUND_AIN_LINE, out[0], out[1]);
        for (int c = 0; c < 2; c++) {
            if (aiw->aout == AIW_AOUT_CD)
                sound_cd_audio_filter_apply(c, &out[c]);
            else if (aiw->aout == AIW_AOUT_LINE)
                sound_line_in_filter_apply(c, &out[c]);
            if (out[c] > 32767.0)
                out[c] = 32767.0;
            else if (out[c] < -32768.0)
                out[c] = -32768.0;
            buffer[i * 2 + c] += (int32_t) out[c];
        }
    }
    sound_ain_commit(aiw->ain);
    aiw->a_frac    = aiw->a_frac + (double) len * step - (double) n;
    aiw->a_last[0] = aiw->a_buf[n * 2];
    aiw->a_last[1] = aiw->a_buf[n * 2 + 1];
}

/* A field of the decoder's input arrives. */
static void
aiw_timer(void *priv)
{
    aiw_t *aiw = (aiw_t *) priv;

    timer_on_auto(&aiw->timer, vinput_field_period(aiw->vin));
    aiw_tv_update(aiw);
    vinput_next_field(aiw->vin);
    cap_field(aiw);
}

/* ------------------------------------------------------------------------
   Device
   ------------------------------------------------------------------------ */

static void aiw_patch_bios_tuner(aiw_t *aiw);

static void *
aiw_init(const device_t *info)
{
    aiw_t      *aiw  = calloc(1, sizeof(aiw_t));
    const char *lg   = getenv("BEIGE_AIW_LOG");
    const int   plan = device_get_config_int("tv_plan");
    const int   p    = (plan > 0) ? (plan - 1) : TV_PLAN_PAL_BG;

    const rage128_chip_cfg_t cfg = {
        .vga_disabled = 0,
        .subsys_strap = 0, /* 1002:0028 from the BIOS */
        .rom_path     = AIW_ROM_PATH,
        .cap_tag      = NULL,
    };

    aiw->log  = (lg && lg[0] && strcmp(lg, "0")) ? ((atoi(lg) > 2) ? 3 : (atoi(lg) > 1) ? 2 : 1) : 0;
    aiw->plan = p;
    aiw->pal  = (p != TV_PLAN_NTSC_AIR) && (p != TV_PLAN_NTSC_CABLE);

    aiw->dev = rage128_chip_init(info, &cfg);
    aiw->dev->board_priv   = aiw;
    aiw->dev->board_read   = aiw_reg_read;
    aiw->dev->board_write  = aiw_reg_write;
    aiw->dev->board_xstrap = RAGE128_XSTRAP_VIP_DEVICE;
    aiw->dev->i2c_nack_halt = 1;
    aiw_patch_bios_tuner(aiw);

    rt_reset(aiw);
    cap_reset(aiw);
    aiw->viph_control = 0x003f0004;
    aiw->viph_regs[(VIPH_DV_LAT - VIPH_CH0_DATA) >> 2]   = 0x444400ff;
    aiw->viph_regs[(VIPH_BM_CHUNK - VIPH_CH0_DATA) >> 2] = 0x00000151;
    aiw->viph_regs[(VIPH_CONTROL - VIPH_CH0_DATA) >> 2]  = 0x003f0004;

    aiw->vin   = vinput_init_port(aiw->pal);
    aiw->snow  = vinput_src_open("snow:", aiw->pal);
    aiw->bars  = vinput_src_open("bars:", aiw->pal);
    aiw->chans = tv_chanlist_load(device_get_config_string("tv_channels"), p, aiw->pal);
    aiw->tuner = tvtuner_init(aiw->dev->mm_i2c, AIW_TUNER_ADDR, aiw->pal ? TUNER_TEMIC_4002FH5 : TUNER_PHILIPS_FI1236);
    aiw->msp   = msp34xx_init(aiw->dev->mm_i2c, AIW_MSP_ADDR, MSP_3410D);
    aiw->aout  = device_get_config_int("tv_audio_out");
    if (aiw->aout != AIW_AOUT_NONE) {
        aiw->snd = sound_source_add_stream(I_NORMAL, aiw_aout_get_buffer, aiw);
        aiw->ain = sound_ain_add(aiw, sound_source_get_rate(aiw->snd));
    }

    timer_add(&aiw->timer, aiw_timer, aiw, 0);
    timer_on_auto(&aiw->timer, vinput_field_period(aiw->vin));

    pclog("All-in-Wonder 128 Pro: Rage Theater (VIP 0), %s tuner at I2C %02Xh, MSP 3410D at %02Xh\n",
          aiw->pal ? "PAL" : "NTSC", AIW_TUNER_ADDR << 1, AIW_MSP_ADDR << 1);
    return aiw;
}

static void
aiw_close(void *priv)
{
    aiw_t *aiw = (aiw_t *) priv;

    timer_disable(&aiw->timer);
    vinput_set_source(aiw->vin, NULL);
    vinput_close(aiw->vin);
    if (aiw->snd)
        sound_source_remove(aiw->snd);
    sound_ain_remove(aiw->ain, aiw);
    vinput_src_activate(aiw->asrc, 0);
    free(aiw->a_buf);
    /* the parts come off the chip's bus before it goes */
    tvtuner_close(aiw->tuner);
    msp34xx_close(aiw->msp);
    tv_chanlist_close(aiw->chans);
    vinput_src_close(aiw->snow);
    vinput_src_close(aiw->bars);
    aiw->dev->board_read  = NULL;
    aiw->dev->board_write = NULL;
    rage128_chip_close(aiw->dev);
    free(aiw);
}

static void
aiw_reset(void *priv)
{
    aiw_t *aiw = (aiw_t *) priv;

    rage128_chip_reset(aiw->dev);
    rt_reset(aiw);
    cap_reset(aiw);
    aiw->viph_addr    = 0;
    aiw->viph_timeout = 0;
    aiw->viph_control = 0x003f0004;
    memset(aiw->mpp, 0, sizeof(aiw->mpp));
    aiw->mpp_tb_config = aiw->mpp_gp_config = aiw->mpp_gp_strobe = 0;
    tvtuner_reset(aiw->tuner);
    msp34xx_reset(aiw->msp);
}

static int
aiw_available(void)
{
    return rom_present(AIW_ROM_PATH);
}

static void
aiw_speed_changed(void *priv)
{
    rage128_chip_speed_changed(((aiw_t *) priv)->dev);
}

static void
aiw_force_redraw(void *priv)
{
    rage128_chip_force_redraw(((aiw_t *) priv)->dev);
}

/* The BIOS's multimedia table (ROM table word +38h; GATOS reads it the same
   way on the Radeon) names the tuner in byte 0, bits 4:0 -- 0Dh, Temic
   FN5AL, on the dumped (European) board -- and ATI's Multimedia Center
   offers only the countries that tuner can receive. For an NTSC plan the
   table names a Philips FI1236 (type 1, NTSC M/N: GATOS's ATI tuner
   list) instead, the NTSC board's tuner, and the image's checksum is kept. */
static void
aiw_patch_bios_tuner(aiw_t *aiw)
{
    uint8_t *rom = aiw->dev->bios_rom.rom;
    uint32_t len;
    uint32_t rt;
    uint32_t mm;
    uint8_t  old;

    if (aiw->pal || !aiw->dev->has_bios_rom || !rom || (aiw->dev->bios_rom.sz < 0x8000) || (rom[0] != 0x55) || (rom[1] != 0xaa))
        return;
    len = rom[2] * 512u;
    if ((len < 0x8000) || (len > (uint32_t) aiw->dev->bios_rom.sz))
        return;
    rt = rom[0x48] | (rom[0x49] << 8);
    if ((rt + 0x3a) > len)
        return;
    mm = rom[rt + 0x38] | (rom[rt + 0x39] << 8);
    if (!mm || (mm >= len))
        return;
    old     = rom[mm];
    rom[mm] = (old & ~0x1f) | 0x01;
    rom[len - 1] += old - rom[mm];
    pclog("All-in-Wonder 128 Pro: BIOS multimedia table at %04Xh: tuner %02Xh -> %02Xh (NTSC)\n", mm, old & 0x1f, rom[mm] & 0x1f);
}

/* clang-format off */
static const device_config_t aiw_config[] = {
    /* the Rage 128's own options (rage128_config) */
#if R128_JIT_HAVE_BACKEND
    {
        .name           = "recompiler",
        .description    = "Dynamic recompiler",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
#endif
#ifdef R128_GPU_HAVE_VULKAN
    {
        .name           = "gpu_raster",
        .description    = "GPU raster backend (uses 1 render thread)",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Off (CPU renderer)", .value = 0 },
            { .description = "On",                 .value = 1 },
            { .description = ""                               }
        },
        .bios           = { { 0 } }
    },
#endif
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "3", .value = 3 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 32,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "16 MB", .value = 16 },
            { .description = "32 MB", .value = 32 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    /* the TV parts */
    {
        .name           = "tv_channels",
        .description    = "TV: channel list (M3U)",
        .type           = CONFIG_FNAME,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = "Channel lists (*.m3u *.m3u8)|*.m3u,*.m3u8",
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_plan",
        .description    = "TV: channel plan",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "The tuner's own (PAL B/G)",               .value = 0 },
            { .description = "PAL B/G (Western Europe: E2-E69, S1-S41)", .value = TV_PLAN_PAL_BG + 1 },
            { .description = "PAL I (UK, Ireland: 21-69)",              .value = TV_PLAN_PAL_I + 1 },
            { .description = "PAL D/K (Eastern Europe: R1-R12, 21-69)", .value = TV_PLAN_PAL_DK + 1 },
            { .description = "PAL D/K (China: DS-1 to DS-68)",          .value = TV_PLAN_PAL_DK_CN + 1 },
            { .description = "NTSC broadcast (2-69)",                   .value = TV_PLAN_NTSC_AIR + 1 },
            { .description = "NTSC cable (1-125)",                      .value = TV_PLAN_NTSC_CABLE + 1 },
            { .description = ""                                                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_audio_out",
        .description    = "TV: audio-out cable",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = AIW_AOUT_LINE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "To the sound card's line input", .value = AIW_AOUT_LINE },
            { .description = "To the sound card's CD input",   .value = AIW_AOUT_CD   },
            { .description = "Straight to the host",           .value = AIW_AOUT_HOST },
            { .description = "None",                           .value = AIW_AOUT_NONE },
            { .description = ""                                                     }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t ati_aiw128pro_device = {
    .name          = "ATI All-in-Wonder 128 Pro",
    .internal_name = "ati_aiw128pro",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = aiw_init,
    .close         = aiw_close,
    .reset         = aiw_reset,
    .available     = aiw_available,
    .speed_changed = aiw_speed_changed,
    .force_redraw  = aiw_force_redraw,
    .config        = aiw_config
};
/* clang-format on */
