/* ASC-88 utilities: access to the card through its BIOS (INT 40h, AH >= 80h)
   and its memory window. Layouts: F:\Claude\Beige\Reports\ASC-88 SCSI host adapter.md */
#ifndef ASC_H
#define ASC_H

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned long  u32;

/* The BIOS's command block (INT 40h AH=99h, ES:BX). */
#pragma pack(1)
typedef struct {
    u8  status;      /* 00h out: the SCSI status when completed, else an adapter error (40h+) */
    u8  target;      /* 01h */
    u8  lun;         /* 02h */
    u8  r3, r4, r5;  /* 03h-05h */
    u8  disconnect;  /* 06h */
    u8  dir;         /* 07h FFh data out, 00h data in */
    u16 len;         /* 08h */
    u16 buf_off;     /* 0Ah */
    u16 buf_seg;     /* 0Ch */
    u8  cdb_len;     /* 0Eh */
    u8  cdb[12];     /* 0Fh */
    u8  len_hi;      /* 1Bh */
    u8  work[11];    /* 1Ch-26h: the BIOS's */
    u8  scsi_status; /* 27h */
    u8  pad[8];
} scb_t;
#pragma pack()

#define DIR_IN  0x00
#define DIR_OUT 0xff

extern u16 asc_seg;   /* card window segment, 0 if none */

int  asc_find(void);                 /* 1 if found (sets asc_seg) */
int  asc_bios_ok(void);              /* INT 40h vector points into the card */
u8   asc_exec(scb_t far *s);         /* AH=99h; 0 completed (SCSI status at 27h), else the adapter's error */
void asc_bus_reset(void);            /* AH=83h */
u8   asc_reg(u8 r);                  /* 5380 register, read from the window */
u8   asc_ee_read_byte(u8 a);         /* AH=87h */
u16  asc_ee_read_word(u8 w);         /* through the latch */
int  asc_ee_write_word(u8 w, u16 v); /* EWEN, WRITE, wait, EWDS; 1 ok */
const char *asc_status_text(u8 st);
const char *scsi_status_text(u8 st);
const char *asc_type_name(u8 t);

#endif
