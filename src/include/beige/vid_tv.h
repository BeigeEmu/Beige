/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The parts of a TV card around its capture chip: the tuner (a
 *          PLL synthesiser on I2C), the Micronas MSP 34xx sound decoder,
 *          and the channel list that says what the tuner receives.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_VID_TV_H
#define EMU_VID_TV_H

#ifdef __cplusplus
extern "C" {
#endif

struct vinput_src_t;

/* --- Channel plans and the channel list (vid_tvchan.c) ------------------- */

enum {
    TV_PLAN_PAL_BG = 0, /* Western Europe: E2-E12, S1-S41, E21-E69 */
    TV_PLAN_PAL_I,      /* UK/Ireland: 21-69 */
    TV_PLAN_PAL_DK,     /* Eastern Europe, OIRT: R1-R12, 21-69 */
    TV_PLAN_NTSC_AIR,   /* North America, broadcast: 2-69 */
    TV_PLAN_NTSC_CABLE, /* North America, cable (standard): 1-125 */
    TV_PLAN_PAL_DK_CN,  /* China: DS-1 to DS-68; last, as beige.cfg stores the numbers */
    TV_PLAN_COUNT
};

#define TV_BAND_TV    0
#define TV_BAND_FM    1

#define TV_INPUT_TUNER     0
#define TV_INPUT_COMPOSITE 1
#define TV_INPUT_SVIDEO    2

typedef struct tv_chan_t {
    char  name[64];
    char  url[1024];
    int   band;   /* TV_BAND_* */
    int   input;  /* TV_INPUT_*: a tuner channel, or what a socket carries */
    int   freq;   /* the vision carrier (TV) or the station (FM), kHz; 0 for an input */
    char  label[16]; /* the plan's channel name, "E5" */
    char  teletext[512]; /* beige-teletext: "" built-in, "none", a .t42 file */
    char  captions[512]; /* beige-captions: "" built-in, "none", a text file */
    struct vinput_src_t *src; /* opened when first tuned, kept running */
} tv_chan_t;

typedef struct tv_chanlist_t tv_chanlist_t;

/* Reads an extended M3U channel list (NULL or "" for the built-in one:
   colour bars on the plan's first channel and on the inputs). */
extern tv_chanlist_t *tv_chanlist_load(const char *fn, int plan, int pal);
extern void           tv_chanlist_close(tv_chanlist_t *cl);
/* The channel on that frequency (within the AFC window); *off_khz gets the
   tuning error. NULL for none. */
extern tv_chan_t *tv_chanlist_find(tv_chanlist_t *cl, int band, int freq_khz, int *off_khz);
/* The entry that feeds an input socket, NULL for none. */
extern tv_chan_t *tv_chanlist_input(tv_chanlist_t *cl, int input);
/* The n-th (from 0) entry for that kind of socket, for cards with two of a
   kind; NULL for none. */
extern tv_chan_t *tv_chanlist_input_nth(tv_chanlist_t *cl, int input, int n);
/* The source of an entry, opened on first use. */
extern struct vinput_src_t *tv_chan_source(tv_chanlist_t *cl, tv_chan_t *ch);
extern int                  tv_plan_freq(int plan, const char *label); /* kHz, 0 if no such channel */

/* --- The tuner (vid_tvtuner.c) ------------------------------------------- */

enum {
    TUNER_TEMIC_4002FH5 = 0, /* PAL B/G */
    TUNER_PHILIPS_FI1216,    /* PAL B/G */
    TUNER_PHILIPS_FI1216MK2, /* PAL B/G */
    TUNER_PHILIPS_FM1216,    /* PAL B/G and FM radio */
    TUNER_PHILIPS_FI1236,    /* NTSC M */
    TUNER_PHILIPS_FM1236,    /* NTSC M and FM radio */
    TUNER_PINNACLE_TSA5523,  /* Pinnacle's own can, TSA5523M PLL, PAL B/G and FM */
    TUNER_SAMSUNG_TCPN2121,  /* NTSC M (Samsung TCPN 2121P30A: AIMS' VHX) */
    TUNER_ALPS_TSBH1,        /* NTSC M (S3's TV tuner board, S3 Live) */
    TUNER_COUNT
};

typedef struct tvtuner_t tvtuner_t;

extern tvtuner_t *tvtuner_init(void *i2c, uint8_t addr, int type);
extern void       tvtuner_close(tvtuner_t *t);
extern void       tvtuner_reset(tvtuner_t *t);
extern int        tvtuner_band(const tvtuner_t *t);     /* TV_BAND_TV or TV_BAND_FM */
extern int        tvtuner_freq(const tvtuner_t *t);     /* kHz; 0 before it is programmed */
extern void       tvtuner_set_if(tvtuner_t *t, int khz); /* the picture IF the board's software uses, if not the module's */
extern void       tvtuner_set_afc(tvtuner_t *t, int off_khz, int locked);
extern void       tvtuner_set_afc_idle(tvtuner_t *t, int code); /* ADC code with no station (0) */
extern void       tvtuner_set_stereo(tvtuner_t *t, int stereo);  /* FM12x6: a stereo station (status bit 4) */
/* fn(priv) runs when a write to the tuner has moved its divider, so the owner
   can set the AFC for the new frequency before the guest reads it */
extern void       tvtuner_set_retune_hook(tvtuner_t *t, void (*fn)(void *priv), void *priv);
extern int        tvtuner_has_fm(int type);
extern int        tvtuner_fm_mono(const tvtuner_t *t);       /* FM: ports bits 1:0 = 10, forced mono */
extern int        tvtuner_fm_stereo_out(const tvtuner_t *t); /* FM12x6 in the radio band, not forced mono */
extern const char *tvtuner_name(int type);

/* --- The MSP 34xx sound decoder (vid_msp34xx.c) -------------------------- */

enum {
    MSP_3400C = 0,
    MSP_3451G,
    MSP_3405D, /* FM stereo, autodetect, no NICAM, no BTSC */
    MSP_3440G, /* Beige: the Rainbow Runner G's (34x0G family) */
    MSP_3410D, /* Beige: ATI All-in-Wonder 128 Pro */
    MSP_3415D, /* Voodoo3 3500 TV, PAL boards: the 3405D with NICAM */
    MSP_COUNT
};

typedef struct msp34xx_t msp34xx_t;

extern msp34xx_t *msp34xx_init(void *i2c, uint8_t addr, int type);
extern void       msp34xx_close(msp34xx_t *m);
extern void       msp34xx_reset(msp34xx_t *m);
/* What the tuner now delivers: carrier present, stereo, bilingual, and the
   MSP standard code that sound is (03h B/G FM stereo, 0Ah I NICAM, 04h D/K,
   20h M BTSC, 40h FM radio). */
extern void msp34xx_set_signal(msp34xx_t *m, int carrier, int stereo, int bilingual, int std);

#define MSP_SRC_TUNER 0 /* the demodulated sound (FM/AM or NICAM) */
#define MSP_SRC_SCART 1 /* the SCART/line input: the card's audio-in */
#define MSP_MATRIX_A      0 /* sound A (mono / language 1) on both sides */
#define MSP_MATRIX_B      1 /* sound B (language 2) on both sides */
#define MSP_MATRIX_STEREO 2
#define MSP_MATRIX_MONO   3 /* (L+R)/2 */
/* The output the card's audio-out carries: gain (0 muted), source, matrix. */
extern double msp34xx_output(const msp34xx_t *m, int *src, int *matrix);

/* --- A TV module on a card's I2C bus (vid_tvmod.c) ------------------------ */

/* The tuner, MSP, channel list and audio-out of a video card's TV part (the
   miroMEDIA TV's TIMO module, the Voodoo3 3500 TV): what reaches the card's
   video input from the tuner or a socket, the tuner's AFC, what the MSP
   detects, and the MSP's output on the board's audio-out cable. */

/* Where the audio-out cable goes (option "tv_audio_out"). */
#define TV_AOUT_NONE 0 /* no cable */
#define TV_AOUT_LINE 1 /* the sound card's line input */
#define TV_AOUT_CD   2 /* the sound card's CD input */
#define TV_AOUT_HOST 3 /* straight to the host */

struct vinput_t;
typedef struct tv_module_t tv_module_t;

/* `vin` (the card's port, vinput_init_port()) stays the caller's. `name`
   prefixes the log lines. The tuner and MSP are added with their calls. */
extern tv_module_t *tv_module_init(const char *name, struct vinput_t *vin, int plan, const char *chan_file, int aout);
extern void         tv_module_add_tuner(tv_module_t *m, void *i2c, uint8_t addr, int type);
extern void         tv_module_add_msp(tv_module_t *m, void *i2c, uint8_t addr, int type);
/* A card without an MSP whose audio-out goes through an audio processor of
   its own: the function gives the left gain (0 muted), the right in *right,
   the source in *src (MSP_SRC_TUNER, MSP_SRC_SCART, -1 nothing) and the
   matrix in *matrix (MSP_MATRIX_*, preset to stereo). */
typedef double (*tv_audio_proc_t)(void *priv, int *src, int *matrix, double *right);
extern void         tv_module_set_audio_proc(tv_module_t *m, tv_audio_proc_t fn, void *priv);
/* What a socket (TV_INPUT_COMPOSITE/SVIDEO) carries instead of the channel
   list's entry (the card's vin_source test source); NULL for the list's. */
extern void       tv_module_set_socket(tv_module_t *m, int input, struct vinput_src_t *src);
/* Once a field: the input the decoder selects (TV_INPUT_*, -1 for none). */
extern void       tv_module_update(tv_module_t *m, int input);
extern void       tv_module_reset(tv_module_t *m);
extern void       tv_module_close(tv_module_t *m);
extern tvtuner_t *tv_module_tuner(const tv_module_t *m);
extern int        tv_module_plan(const tv_module_t *m);

#ifdef __cplusplus
}
#endif

#endif /*EMU_VID_TV_H*/
