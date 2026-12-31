#ifndef EMU_PC98_BOARD_H
#define EMU_PC98_BOARD_H

#include <stdint.h>
#include <stdio.h>

#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/m_pc98.h>
#include <beige/mem.h>
#include <beige/nec_pc98.h>
#include <beige/serial.h>
#include <beige/vid_pc98.h>
#include <beige/ppi.h>
#include <beige/pc98_log.h>
#include <beige/pc98_sasi.h>

/* System 8255 port C (35h), read/write, per the PC-9801 I/O map:
 *
 *   D7 SHUT0  0: continue processing after reset
 *   D6 PSTM   printer PSTB mask
 *   D5 SHUT1  0: abort processing on reset
 *   D4 MCKE   store the memory check result
 *   D3 BUZ    buzzer (0: sounding, 1: stopped)
 *   D2 TXRE / D1 TXEE / D0 RXRE   RS-232C interrupt enables
 *
 * The whole register is driven by bit set/reset commands to 37h (00h..0Fh)
 * and read back at 35h.  The firmware never sends port C a mode word, so the
 * 8255 keeps it configured as an input and the read has to come from the
 * board-level latch modelled here. */
#define PC98_SYS_C_SHUT0 0x80u
#define PC98_SYS_C_PSTM  0x40u
#define PC98_SYS_C_SHUT1 0x20u
#define PC98_SYS_C_MCKE  0x10u
#define PC98_SYS_C_BUZ   0x08u

/* Power-on latch: both shutdown flags inactive, buzzer stopped. */
#define PC98_SYS_C_RESET (PC98_SYS_C_SHUT0 | PC98_SYS_C_SHUT1 | PC98_SYS_C_BUZ)

typedef struct pc98_mb_t {
    i8255_t        ppi_sys;
    uint8_t        ppi_quiet; /* suppress pin callbacks during reset */
    pc98_lpt_t    *lpt;
    pc98_rtc_t    *rtc;
    pc98_mouse_t  *mouse;
    pc98_serial_t *serial;
    pc98_pit_t    *pit;
    pc98_dma_t    *dma;
    pc98_fdc_t    *fdc;

    nec_pc98_t  *chipset;
    void        *video_dev;
    pc98_video_t *video;
    pc98_model_t model;
    uint8_t      sdip[24];
    uint8_t      sdip_bank;
    uint8_t      display_frequency;
    uint8_t      f0_mode; /* VX/DA: 00F0h readback bits 1 and 2 */
    uint8_t      bx4_clock_ctrl[2]; /* [0] 9894h, [1] 9892h */
    uint8_t      bx4_cpu_mode; /* 0534h, see pc98_bx4_cpu_mode_out() */
    uint8_t      bx4_cpu_mode_reset; /* bit 0 changed: CLI/HLT resets the CPU */
    uint8_t      bx4_063f; /* 063Fh latch, see pc98_bx4_063x_in() */
    /* 18F0h index / 18F2h data, see pc98_bx4_cfg_out(). */
    uint8_t      bx4_cfg_index;
    uint16_t     bx4_cfg[256];
    uint8_t      dsw3;
    uint8_t      nmi_ff;
    uint8_t      ide_f1_phase; /* 00F1h/00F0h two-read IDE presence F/F */
    uint16_t     b00_index; /* 0B00h: board config index */
    uint8_t      b00_regs[256]; /* 0B02h: board config data */
    uint8_t      dsw1;
    uint8_t      dsw2;
    /* PC-H98S (NESA) motherboard, see pc98_h98s.c (Beige). */
    uint8_t      h98s;
    mem_mapping_t h98s_e0000_map; /* RAM at E0000h-EFFFFh */
    uint8_t       h98s_e0000_ram[0x10000];
    /* H98S 468h legacy serial memory-switch readout position. */
    uint8_t    memsw_index;
    /* PC-H98S paged configuration EEPROM: 468h data, 46Ah mode, 46Ch page.
     * The ITF and the reference disk both use 256-byte pages; page 0 holds
     * the device-present bitmap, 8/10h the device entries, 4 the boot setup. */
    uint8_t    nvram[32][256];
    uint8_t    nvram_page;
    uint8_t    nvram_off;
    uint8_t    nvram_mode;
    uint8_t    nvram_dirty;
    /* PC-H98S 0431h display mode latch; its low two bits always read as the
     * native H98S display, see pc98_h98s_disp_in(). */
    uint8_t    h98s_disp_ctrl;
    /* PC-H98S 0467h display-mode latch.  The ITF writes 02h there when it
     * takes the high-resolution cold-boot branch, after which the CRTT strap
     * (port 33h bit 3) reads clear for the rest of the boot. */
    uint8_t    h98s_disp_mode;
    /* PC-H98S backup memory behind ports 864h/866h.  The ITF checks it at
     * F800:0BE1 by writing every position with FFh, AAh, 55h and 00h and
     * reading it back; 866h restarts the address counter.  Its result is
     * stored in EEPROM page 1F byte 1Ch and reported as BUM ERROR. */
    uint8_t    h98s_bum[0x100];
    uint8_t    h98s_bum_index;
    /* PC-H98S SASI host (ports 80h/82h).  The ITF carries its own driver, so
     * this only needs the protocol core and a backing store - no board ROM. */
    pc98_sasi_t *sasi;
    uint8_t     *sasi_ram;
    uint32_t     sasi_blocks;
    /* System PPI port C output latch.  It lives on the board rather than
     * inside the 8255 - the firmware only ever drives it with bit set/reset
     * commands to 37h - so it is tracked from the raw port writes and is
     * unaffected by 8255 mode words and by an 80286 software reset. */
    uint8_t      sys_port_c;
} pc98_mb_t;

/* pc98_board.c */
void     pc98_cpu_reset_out(uint16_t port, uint8_t val, void *priv);
void     pc98_install_io(pc98_mb_t *d);

/* pc98_bx4_xe10.c */
void     pc98_bx4_install_io(pc98_mb_t *d);
void     pc98_bx4_reset(pc98_mb_t *d);
void     pc98_bx4_close(const pc98_mb_t *d);

/* pc98_h98s.c (Beige) */
void     pc98_h98s_map_ram(pc98_mb_t *d);
void     pc98_h98s_init(pc98_mb_t *d);
void     pc98_h98s_install_io(pc98_mb_t *d);
void     pc98_h98s_close(pc98_mb_t *d);

/* pc98_ppi.c */
void     pc98_system_ppi_install_io(pc98_mb_t *d);
void     pc98_ppi_reset(pc98_mb_t *d);
void     pc98_ppi_init(pc98_mb_t *d);

/* pc98_sdip.c */
void     pc98_sdip_save(const pc98_mb_t *d);
void     pc98_sdip_install_io(pc98_mb_t *d);
void     pc98_switches_init(pc98_mb_t *d);
void     pc98_switches_changed(pc98_mb_t *d);

#endif
