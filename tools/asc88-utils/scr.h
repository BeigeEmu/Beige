/* ASC-88 utilities: text screen (80 x 25, CGA/EGA/VGA colour or MDA). */
#ifndef SCR_H
#define SCR_H

#define A_NORM  0x07
#define A_BRIGHT 0x0f
#define A_TITLE 0x1f
#define A_FIELD 0x70
#define A_HI    0x0e
#define A_DIM   0x08
#define A_ERR   0x0c
#define A_OK    0x0a

extern int scr_mono;

void scr_init(void);
void scr_done(void);
void scr_clear(unsigned char attr);
void scr_put(int x, int y, unsigned char attr, const char *s);
void scr_putc(int x, int y, unsigned char attr, char c);
void scr_printf(int x, int y, unsigned char attr, const char *fmt, ...);
void scr_fill(int x, int y, int w, unsigned char attr, char c);
void scr_box(int x, int y, int w, int h, unsigned char attr, const char *title);
void scr_cursor(int x, int y);  /* x < 0: hide */
int  scr_key(void);             /* waits; extended keys as 0x100 | scan */
int  scr_keyready(void);
unsigned char scr_attr(unsigned char a); /* mono-safe */

#define K_ESC   0x1b
#define K_ENTER 0x0d
#define K_BS    0x08
#define K_TAB   0x09
#define K_F1    0x13b
#define K_F2    0x13c
#define K_F3    0x13d
#define K_F4    0x13e
#define K_F5    0x13f
#define K_F6    0x140
#define K_F7    0x141
#define K_F8    0x142
#define K_F9    0x143
#define K_F10   0x144
#define K_UP    0x148
#define K_DOWN  0x150
#define K_LEFT  0x14b
#define K_RIGHT 0x14d
#define K_PGUP  0x149
#define K_PGDN  0x151
#define K_HOME  0x147
#define K_END   0x14f

#endif
