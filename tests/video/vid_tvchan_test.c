/*
 * The TV cards' channel plans (vid_tvchan.c): China's DS channels beside the
 * Eastern European plan, and the numbers the settings store for the plans.
 */
#include "../../src/video/vid_tvchan.c"

void
pclog(const char *fmt, ...)
{
    (void) fmt;
}

FILE *
plat_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

vinput_src_t *
vinput_src_open(const char *url, int pal)
{
    (void) url; (void) pal;
    return NULL;
}

void
vinput_src_close(vinput_src_t *src)
{
    (void) src;
}

void
vinput_src_set_vbi(vinput_src_t *src, const char *name, const char *teletext, const char *captions)
{
    (void) src; (void) name; (void) teletext; (void) captions;
}

static int failures;

static void
check(int got, int want, const char *what)
{
    if (got != want) {
        printf("FAIL %s: %d, want %d\n", what, got, want);
        failures++;
    }
}

int
main(void)
{
    char           label[8];
    char           want[16];
    int            off = 0;
    tv_chanlist_t *cl;
    tv_chan_t     *ch;

    /* beige.cfg keeps these numbers (plus one) */
    check(TV_PLAN_PAL_BG, 0, "PAL B/G's number");
    check(TV_PLAN_PAL_I, 1, "PAL I's number");
    check(TV_PLAN_PAL_DK, 2, "PAL D/K's number");
    check(TV_PLAN_NTSC_AIR, 3, "NTSC broadcast's number");
    check(TV_PLAN_NTSC_CABLE, 4, "NTSC cable's number");
    check(TV_PLAN_PAL_DK_CN, 5, "PAL D/K China's number");

    for (int n = 1; n <= 68; n++) {
        int khz;

        if (n <= 3)
            khz = 49750 + 8000 * (n - 1);
        else if (n <= 5)
            khz = 77250 + 8000 * (n - 4);
        else if (n <= 12)
            khz = 168250 + 8000 * (n - 6);
        else if (n <= 24)
            khz = 471250 + 8000 * (n - 13);
        else
            khz = 607250 + 8000 * (n - 25);
        snprintf(want, sizeof(want), "DS-%d", n);
        check(tv_plan_nth(TV_PLAN_PAL_DK_CN, n - 1, label, sizeof(label)), khz, want);
        check(strcmp(label, want), 0, "the label");
        check(tv_plan_freq(TV_PLAN_PAL_DK_CN, want), khz, "the label's frequency");
    }
    check(tv_plan_nth(TV_PLAN_PAL_DK_CN, 68, label, sizeof(label)), 0, "past DS-68");
    check(tv_plan_freq(TV_PLAN_PAL_DK, "R3"), 77250, "R3");
    check(tv_plan_freq(TV_PLAN_PAL_DK, "DS-3"), 0, "DS-3 in the Eastern European plan");

    /* 3dfx's driver tunes DS-1 250 kHz below its station */
    cl = tv_chanlist_load(NULL, TV_PLAN_PAL_DK_CN, 1);
    ch = tv_chanlist_find(cl, TV_BAND_TV, 49500, &off);
    check(ch != NULL, 1, "a station on DS-1");
    check(off, -250, "DS-1's tuning error");
    tv_chanlist_close(cl);

    printf("tvchan: %d failed\n", failures);
    return failures ? 1 : 0;
}
