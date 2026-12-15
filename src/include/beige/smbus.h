/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Definitions for the SMBus host controllers.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2020 RichardG.
 */
#ifndef EMU_SMBUS_H
#define EMU_SMBUS_H

#define SMBUS_PIIX4_BLOCK_DATA_SIZE   32
#define SMBUS_PIIX4_BLOCK_DATA_MASK   (SMBUS_PIIX4_BLOCK_DATA_SIZE - 1)

#define SMBUS_ALI7101_BLOCK_DATA_SIZE 32
#define SMBUS_ALI7101_BLOCK_DATA_MASK (SMBUS_ALI7101_BLOCK_DATA_SIZE - 1)

#define SMBUS_SIS5595_BLOCK_DATA_SIZE 32
#define SMBUS_SIS5595_BLOCK_DATA_MASK (SMBUS_ALI7101_BLOCK_DATA_SIZE - 1)

enum {
    SMBUS_PIIX4 = 0,
    SMBUS_VIA   = 1,
    SMBUS_ICH   = 2  /* Beige: the ICH2's (D31:F3) */
};

typedef struct smbus_piix4_t {
    uint32_t   local;
    uint16_t   io_base;
    int        clock;
    double     bit_period;
    uint8_t    stat;
    uint8_t    next_stat;
    uint8_t    inuse;   /* ICH: INUSE_STS, the software semaphore */
    uint8_t    block_db;     /* ICH: BLOCK_DB (07h), every block byte goes through it */
    uint8_t    block_active; /* ICH: a byte-by-byte transfer is open: 1 block write, 2 block read, 3 I2C Read */
    uint8_t    block_left;   /* ICH: block write/read bytes still to move after the one in BLOCK_DB */
    uint8_t    block_final;  /* ICH: I2C Read: the byte in BLOCK_DB was the last (LAST_BYTE was set) */
    uint8_t    block_addr;   /* ICH: its device */
    uint8_t    last_byte;    /* ICH: HST_CNT LAST_BYTE (bit 5, write-only) */
    uint8_t    hostc;        /* ICH: D31:F3 HOSTC (40h), from smbus_piix4_set_hostc() */
    uint8_t    no_slave;     /* Beige: the ICH/ICH0: no slave registers (08h-0Fh) */
    uint8_t    rcv_slva;     /* ICH: RCV_SLVA (09h), resume well */
    uint8_t    smlink_pin;   /* ICH: SMLINK_PIN_CTL (0Eh) bit 2, resume well */
    uint8_t    smbus_pin;    /* ICH: SMBUS_PIN_CTL (0Fh) bit 2, resume well */
    int        irq_level;    /* ICH: the level last given to irq_hook */
    int        smi_level;    /* ICH: the level last given to smi_hook */
    void     (*irq_hook)(void *priv, int level);
    void      *irq_priv;
    void     (*smi_hook)(void *priv, int level);
    void      *smi_priv;
    uint8_t    ctl;
    uint8_t    cmd;
    uint8_t    addr;
    uint8_t    data0;
    uint8_t    data1;
    uint8_t    index;
    uint8_t    data[SMBUS_PIIX4_BLOCK_DATA_SIZE];
    pc_timer_t response_timer;
    void      *i2c;
} smbus_piix4_t;

typedef struct smbus_ali7101_t {
    uint32_t   local;
    uint16_t   io_base;
    uint8_t    stat;
    uint8_t    next_stat;
    uint8_t    ctl;
    uint8_t    cmd;
    uint8_t    addr;
    uint8_t    data0;
    uint8_t    data1;
    uint8_t    index;
    uint8_t    data[SMBUS_ALI7101_BLOCK_DATA_SIZE];
    pc_timer_t response_timer;
    void      *i2c;
} smbus_ali7101_t;

typedef struct smbus_sis5595_t {
    uint32_t   local;
    uint16_t   stat;
    uint16_t   next_stat;
    uint16_t   ctl;
    uint8_t    cmd;
    uint8_t    addr;
    uint8_t    saved_addr;
    uint8_t    block_ptr;
    uint8_t    count;
    uint8_t    data0;
    uint8_t    data1;
    uint8_t    alias;
    uint8_t    reg_ff;
    uint8_t    index;
    uint8_t    irq_enable;
    uint8_t    irq_state;
    uint8_t    data[SMBUS_SIS5595_BLOCK_DATA_SIZE];
    pc_timer_t response_timer;
    void      *i2c;
} smbus_sis5595_t;

extern void    smbus_piix4_remap(smbus_piix4_t *dev, uint16_t new_io_base, uint8_t enable);
extern void    smbus_piix4_setclock(smbus_piix4_t *dev, int clock);
/* Beige: ICH only. The controller's interrupt (PIRQB# on the ICH2) and SMI#,
   each a level: 1 while a status bit that causes it is set with INTREN (and
   routed there by HOSTC SMB_SMI_EN), 0 once software clears it. HOSTC (D31:F3
   40h) is the chipset's; it hands each write over. */
extern void    smbus_piix4_set_irq_hook(smbus_piix4_t *dev, void (*hook)(void *priv, int level), void *priv);
extern void    smbus_piix4_set_smi_hook(smbus_piix4_t *dev, void (*hook)(void *priv, int level), void *priv);
extern void    smbus_piix4_set_hostc(smbus_piix4_t *dev, uint8_t hostc);
extern void    smbus_piix4_set_no_slave(smbus_piix4_t *dev, int no_slave);

extern void    smbus_ali7101_remap(smbus_ali7101_t *dev, uint16_t new_io_base, uint8_t enable);

extern void    smbus_sis5595_irq_enable(void *priv, uint8_t enable);

extern uint8_t smbus_sis5595_read_index(void *priv);
extern uint8_t smbus_sis5595_read_data(void *priv);
extern void    smbus_sis5595_write_index(void *priv, uint8_t val);
extern void    smbus_sis5595_write_data(void *priv, uint8_t val);

#ifdef EMU_DEVICE_H
extern const device_t piix4_smbus_device;
extern const device_t via_smbus_device;
extern const device_t ich_smbus_device;

extern const device_t ali7101_smbus_device;

extern const device_t sis5595_smbus_device;
#endif

#endif /*EMU_SMBUS_H*/
