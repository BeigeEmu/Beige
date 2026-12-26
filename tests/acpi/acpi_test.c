/*
 * Beige: unit tests for the ACPI power management blocks (src/acpi.c).
 *
 * acpi.c is included whole, so its register handlers can be called
 * directly; the timers are the real timer.c, everything else it touches is
 * faked below. Each check prints and counts its failure; the program
 * returns non-zero if any failed.
 */
#include "../../src/acpi.c"

/* ---------------------------------------------------------------- fakes */

/* timer.c's. */
#include <beige/cpu_lock.h>
CPU_LOCK_TLS int bql_depth;
CPU_LOCK_TLS int cpu_lock_in_turn;
void cpu_lock_report(UNUSED(int *r), UNUSED(const char *w), UNUSED(const char *f), UNUSED(int l)) { }
void rivatimer_init(void) { }
void
fatal(const char *fmt, ...)
{
    puts(fmt);
    exit(2);
}

cpu_state_t cpu_states[2];
uint64_t    tsc;
int         cpu_use_dynarec;
double      cpuclock = 100000000.0;
atomic_int  cpu_stpclk;
atomic_int  cpu_throttle_run;
atomic_int  cpu_throttle_period;
atomic_int  cpu_throttle_break;
uint32_t    cpu_stpclk_count[2];
int         mem_a20_alt;
pic_t       pic;
pic_t       pic2;
void       *i2c_smbus;
void (*usbn_board_wake_hook)(void);
const device_t apm_pci_acpi_device  = { .name = "APM (fake)" };
const device_t sis5595_smbus_device = { .name = "SiS 5595 SMBus (fake)" };

static apm_t    fake_apm;
static int      smi_count;
static int      sci_level_seen;
static int      power_offs;
static int      resets;
static int      fake_i2c;

void *
device_add(const device_t *d)
{
    if (d == &apm_pci_acpi_device) {
        memset(&fake_apm, 0, sizeof(fake_apm));
        return &fake_apm;
    }
    return NULL;
}
/* The PCI reset of a wake from S3 resets the ACPI block itself too. */
void     device_reset_all(uint32_t f) { if ((f & DEVICE_PCI) && acpi_active) acpi_reset(acpi_active); }
/* pause_on_sleep (upstream PR 9056) and the machine's power button (PR 9080). */
int      pause_on_sleep;
uint32_t net_wake_armed; /* Beige */
int      dopause;
void     plat_pause(UNUSED(int p)) { }
void     runctl_pause(UNUSED(run_pause_t r)) { }
void     runctl_resume(UNUSED(run_pause_t r)) { }
void     machine_set_power_button(UNUSED(int t), UNUSED(void (*p)(void *)), UNUSED(void *v)) { }
void     device_reset_all_but(UNUSED(uint32_t f), UNUSED(const device_t *skip)) { }
const device_t nvr_at_device = { 0 };
void     dma_reset(void) { }
void     dma_set_at(UNUSED(uint8_t at)) { }
void     flushmmucache(void) { }
void     mem_a20_recalc(void) { }
uint8_t  mem_readb_phys(UNUSED(uint32_t a)) { return 0; }
uint16_t mem_readw_phys(UNUSED(uint32_t a)) { return 0; }
uint32_t mem_readl_phys(UNUSED(uint32_t a)) { return 0; }
void     nvr_reg_write(UNUSED(uint16_t r), UNUSED(uint8_t v), UNUSED(void *p)) { }
void     pci_reset(void) { }
static int cf9_resets;
void
pci_write(uint16_t port, uint8_t val, UNUSED(void *priv))
{
    if ((port == 0xcf9) && (val & 0x04))
        cf9_resets++;
}
void     pci_irq(UNUSED(uint8_t s), UNUSED(uint8_t i), UNUSED(int l), UNUSED(int set), UNUSED(uint8_t *st)) { }
void     plat_power_off(void) { power_offs++; }
void     resetx86(void) { resets++; }
static int hard_resets;
void     pc_reset_hard(void) { hard_resets++; }
void     smi_raise(void) { smi_count++; }
int      nmi_mask;
static int nmi_count;
void     nmi_raise(void) { nmi_count++; }
void     update_tsc(void) { }
void     pclog(UNUSED(const char *fmt), ...) { }
void     io_sethandler(UNUSED(uint16_t b), UNUSED(uint16_t s), UNUSED(uint8_t (*a)(uint16_t, void *)),
                       UNUSED(uint16_t (*bb)(uint16_t, void *)), UNUSED(uint32_t (*c)(uint16_t, void *)),
                       UNUSED(void (*d)(uint16_t, uint8_t, void *)), UNUSED(void (*e)(uint16_t, uint16_t, void *)),
                       UNUSED(void (*f)(uint16_t, uint32_t, void *)), UNUSED(void *p)) { }
void     io_removehandler(UNUSED(uint16_t b), UNUSED(uint16_t s), UNUSED(uint8_t (*a)(uint16_t, void *)),
                          UNUSED(uint16_t (*bb)(uint16_t, void *)), UNUSED(uint32_t (*c)(uint16_t, void *)),
                          UNUSED(void (*d)(uint16_t, uint8_t, void *)), UNUSED(void (*e)(uint16_t, uint16_t, void *)),
                          UNUSED(void (*f)(uint16_t, uint32_t, void *)), UNUSED(void *p)) { }
void    *i2c_gpio_init(UNUSED(char *n)) { return &fake_i2c; }
void     i2c_gpio_close(UNUSED(void *h)) { }
void     i2c_gpio_set(UNUSED(void *h), UNUSED(uint8_t scl), UNUSED(uint8_t sda)) { }
uint8_t  i2c_gpio_get_scl(UNUSED(void *h)) { return 1; }
uint8_t  i2c_gpio_get_sda(UNUSED(void *h)) { return 1; }
void    *i2c_gpio_get_bus(UNUSED(void *h)) { return NULL; }
uint8_t  smbus_sis5595_read_index(UNUSED(void *p)) { return 0; }
uint8_t  smbus_sis5595_read_data(UNUSED(void *p)) { return 0; }
void     smbus_sis5595_write_index(UNUSED(void *p), UNUSED(uint8_t v)) { }
void     smbus_sis5595_write_data(UNUSED(void *p), UNUSED(uint8_t v)) { }

/* The SCI line: the southbridge drives IRQ 9 as a level. */
void
picint_common(uint16_t num, UNUSED(int level), int set, UNUSED(uint8_t *irq_state))
{
    if (num & (1 << 9))
        sci_level_seen = !!set;
}

/* The southbridge's own view of SCI (acpi_set_sci_hook()), whatever line
   it is steered to: the M7101 drives a PCI MIRQ, not IRQ 9. */
static void
sci_hook(UNUSED(void *priv), int set)
{
    sci_level_seen = !!set;
}

/* ---------------------------------------------------------------- helpers */

static int failures;
static int checks;

#define CHECK(cond)                                                             \
    do {                                                                        \
        checks++;                                                               \
        if (!(cond)) {                                                          \
            failures++;                                                         \
            printf("FAIL %s:%d: %s\n", __func__, __LINE__, #cond);              \
        }                                                                       \
    } while (0)

static acpi_t *
make(const device_t *d)
{
    timer_close();
    TIMER_USEC = (uint64_t) 100 << 32;
    timer_init();
    tsc            = 0;
    smi_count      = 0;
    sci_level_seen = 0;
    power_offs     = 0;
    resets         = 0;
    cf9_resets     = 0;
    acpi_rtc_status = 0;
    memset(&pic, 0, sizeof(pic));
    memset(&pic2, 0, sizeof(pic2));
    return (acpi_t *) acpi_init(d);
}

static void
done(acpi_t *dev)
{
    acpi_close(dev);
}

static void
wr(acpi_t *dev, uint16_t off, uint8_t val)
{
    acpi_reg_write(off, val, dev);
}

static uint8_t
rd(acpi_t *dev, uint16_t off)
{
    return acpi_reg_read(off, dev);
}

/* Microseconds of machine time, the timers run. */
static void
advance(unsigned us)
{
    tsc += (uint64_t) 100 * us;
    timer_process();
}

/* ---------------------------------------------------------------- PIIX4 */

/* RTC_STS is set only while RTC_EN is set, and is not an SCI source
   (specification update, clarifications 10 and 11). */
static void
test_piix4_rtc(void)
{
    acpi_t *dev = make(&acpi_intel_device);

    acpi_rtc_irq();
    CHECK(acpi_rtc_status == 0);
    wr(dev, 0x03, 0x04); /* RTC_EN */
    acpi_rtc_irq();
    CHECK(acpi_rtc_status == 1);
    CHECK(rd(dev, 0x01) & 0x04);
    wr(dev, 0x04, 0x01); /* SCI_EN */
    acpi_update_irq(dev);
    CHECK(!sci_level_seen);
    done(dev);
}

/* TMROF_STS with TMROF_EN raises SCI whatever SCI_EN says. */
static void
test_piix4_tmrof_sci(void)
{
    acpi_t *dev = make(&acpi_intel_device);

    wr(dev, 0x02, 0x01); /* TMROF_EN */
    dev->regs.pmsts |= TMROF_STS;
    acpi_update_irq(dev);
    CHECK(sci_level_seen);
    wr(dev, 0x00, 0x01); /* clear TMROF_STS */
    CHECK(!sci_level_seen);
    done(dev);
}

/* The first SMI# after reset needs no EOS; after it, SMI# waits for EOS:
   with EOS clear an APMC write sets only APM_STS, the handler's EOS write
   asserts it, and EOS clears as SMI# goes active. */
static void
test_piix4_eos(void)
{
    acpi_t *dev = make(&acpi_intel_device);

    dev->apm->do_smi = 1;
    wr(dev, 0x28, 0x01); /* SMI_EN, EOS clear */
    acpi_apm_out(0xb2, 0x41, dev);
    CHECK(smi_count == 1); /* the first, EOS clear: the BIOS's relocation SMI */
    CHECK(!(rd(dev, 0x2a) & 0x01));
    acpi_apm_out(0xb2, 0x42, dev);
    CHECK(smi_count == 1);
    CHECK(rd(dev, 0x18) & 0x20); /* APM_STS */
    wr(dev, 0x2a, 0x01); /* EOS */
    CHECK(smi_count == 2);
    CHECK(!(rd(dev, 0x2a) & 0x01));
    /* With EOS set, the next one goes straight through. */
    wr(dev, 0x18, 0x20);
    wr(dev, 0x2a, 0x01);
    CHECK(smi_count == 2);
    acpi_apm_out(0xb2, 0x43, dev);
    CHECK(smi_count == 3);
    done(dev);
}

/* A bus master request sets BM_STS, raises SMI# with the PIIX4's BM_TRP_EN,
   and with BM_RLD ends C3 (not C2).  The SMC is not the arbiter. */
static void
test_bus_master(void)
{
    acpi_t *dev = make(&acpi_intel_device);

    CHECK(!(rd(dev, 0x00) & 0x10));
    acpi_bus_master_request();
    CHECK(rd(dev, 0x00) & 0x10);
    wr(dev, 0x00, 0x10);
    CHECK(!(rd(dev, 0x00) & 0x10));

    /* CC_EN on, BM_RLD on. */
    wr(dev, 0x11, 0x02);
    wr(dev, 0x04, 0x02);
    (void) rd(dev, 0x14); /* P_LVL2: C2 */
    CHECK(cpu_stpclk);
    acpi_bus_master_request();
    CHECK(cpu_stpclk); /* a bus master does not end C2 */
    cpu_stpclk = 0;
    (void) rd(dev, 0x15); /* P_LVL3: C3 */
    CHECK(cpu_stpclk);
    acpi_bus_master_request();
    CHECK(!cpu_stpclk);
    /* Without BM_RLD it does not end C3 either. */
    wr(dev, 0x04, 0x00);
    (void) rd(dev, 0x15);
    acpi_bus_master_request();
    CHECK(cpu_stpclk);
    cpu_stpclk = 0;

    /* BM_TRP_EN (GLBEN bit 3): the setting of BM_STS is an SMI#. */
    wr(dev, 0x00, 0x10);
    wr(dev, 0x28, 0x01);
    wr(dev, 0x20, 0x08);
    acpi_bus_master_request();
    CHECK(smi_count == 1);
    acpi_bus_master_request(); /* already set: no new SMI# */
    CHECK(smi_count == 1);
    done(dev);

    dev = make(&acpi_smc_device);
    acpi_bus_master_request();
    CHECK(!(rd(dev, 0x00) & 0x10));
    done(dev);
}

/* CC_STS (PCNTRL bit 17) reads 1 while throttling. */
static void
test_piix4_cc_sts(void)
{
    acpi_t *dev = make(&acpi_intel_device);

    CHECK(!(rd(dev, 0x12) & 0x02));
    cpu_throttle_run = 4;
    CHECK(rd(dev, 0x12) & 0x02);
    cpu_throttle_run = 0;
    done(dev);
}

/* SLP_EN with SLP_TYP 001b (STR) puts the machine to sleep; 000b is soft
   off. */
static void
test_piix4_sleep(void)
{
    acpi_t *dev = make(&acpi_intel_device);

    wr(dev, 0x05, 0x24);
    CHECK(acpi_sleep_state() == 2);
    done(dev);

    dev = make(&acpi_intel_device);
    wr(dev, 0x05, 0x20);
    CHECK(power_offs == 1);
    CHECK(acpi_sleep_state() == 0);
    done(dev);
}

/* The board hooks set the general-purpose inputs at reset. */
static void
fake_board_reset(acpi_t *dev)
{
    dev->regs.gpireg[0] = 0x12;
}
static const acpi_board_hooks_t fake_hooks = { .reset = fake_board_reset };

static void
test_board_hooks(void)
{
    acpi_t *dev = make(&acpi_intel_device);

    CHECK(rd(dev, 0x30) == 0xff);
    acpi_board_hooks = &fake_hooks;
    acpi_reset(dev);
    CHECK(rd(dev, 0x30) == 0x12);
    acpi_board_hooks = NULL;
    done(dev);
}

/* ---------------------------------------------------------------- VIA */

/* Global Control 2Ch: SMI_EN is bit 0, SMIIG bit 4, INSMI bit 8. */
static void
test_via_glbctl_read(void)
{
    acpi_t *dev = make(&acpi_via_596b_device);

    dev->regs.smi_active = 1;
    CHECK(!(rd(dev, 0x2c) & 0x01));
    CHECK(rd(dev, 0x2c) & 0x10); /* SMIIG: 1 at reset on the 596B */
    CHECK(rd(dev, 0x2d) & 0x01); /* INSMI */
    done(dev);
}

/* An SMI# that came while INSMI held the lock follows when INSMI is
   cleared, its cause still pending. */
static void
test_via_insmi(void)
{
    acpi_t *dev = make(&acpi_via_596b_device);

    wr(dev, 0x2a, 0x40); /* SW_SMI_EN */
    wr(dev, 0x2c, 0x11); /* SMI_EN, SMIIG */
    wr(dev, 0x2f, 0x01);
    CHECK(smi_count == 1);
    wr(dev, 0x2f, 0x02);
    CHECK(smi_count == 1);
    wr(dev, 0x2d, 0x01); /* end of the handler: clear INSMI */
    CHECK(smi_count == 2);
    done(dev);
}

/* The BIOS sleeps from inside its PM1_CNT trap handler; the wake's reset
   ends that SMI, so INSMI is clear and the first SMI after the wake is not
   held (the CUV4X-LS relocates SMBASE with it). */
static void
test_via_insmi_wake(void)
{
    acpi_t *dev = make(&acpi_via_596b_device);

    wr(dev, 0x2a, 0x40); /* SW_SMI_EN */
    wr(dev, 0x2c, 0x11); /* SMI_EN, SMIIG */
    wr(dev, 0x2f, 0x01);
    CHECK(smi_count == 1);
    wr(dev, 0x28, 0x40); /* the handler: its status, */
    wr(dev, 0x04, 0x01); /* SCI_EN (an ACPI OS) */
    wr(dev, 0x05, 0x24); /* then SLP_EN, STR */
    CHECK(acpi_sleep_state() != 0);
    CHECK(acpi_wake());
    acpi_sleep_run(1000);
    CHECK(acpi_sleep_state() == 0);
    CHECK(!(rd(dev, 0x2d) & 0x01)); /* INSMI */
    wr(dev, 0x28, 0x40);
    wr(dev, 0x2f, 0x02);
    CHECK(smi_count == 2);
    done(dev);
}

/* With the SMI lock, SMI# stays low until INSMI is written: a P_LVL2/P_LVL3
   read in the handler meets that break event and does not stop the clock
   (the ABIT VP6's ACPI-enable handler reads them; ArcaOS hung there). */
static void
test_via_cx_in_smi(void)
{
    acpi_t *dev = make(&acpi_via_596b_device);

    wr(dev, 0x2a, 0x40); /* SW_SMI_EN */
    wr(dev, 0x2c, 0x11); /* SMI_EN, SMIIG */
    wr(dev, 0x2f, 0xa1);
    CHECK(smi_count == 1);
    cpu_stpclk = 0;
    (void) rd(dev, 0x14); /* P_LVL2 in the handler */
    CHECK(!cpu_stpclk);
    (void) rd(dev, 0x15); /* P_LVL3 */
    CHECK(!cpu_stpclk);
    wr(dev, 0x2d, 0x01); /* INSMI cleared: SMI# up again */
    (void) rd(dev, 0x14);
    CHECK(cpu_stpclk);
    cpu_stpclk = 0;
    done(dev);
}

/* GP2 and GP3 time out on Global Status bits 12 and 13. */
static void
test_via_gp23(void)
{
    acpi_t *dev = make(&acpi_via_596b_device);

    wr(dev, 0x2c, 0x01);
    wr(dev, 0x2b, 0x10); /* GP2_TO_EN */
    acpi_gp_timer_timeout(dev, 2);
    CHECK(dev->regs.glbsts & 0x1000);
    CHECK(smi_count == 1);
    acpi_gp_timer_timeout(dev, 3);
    CHECK(dev->regs.glbsts & 0x2000);
    done(dev);
}

/* The 686A/B: PB_EN is 0 at reset, the GPO port 26 bits. */
static void
test_via_686(void)
{
    acpi_t *dev = make(&acpi_via_596b_device);

    CHECK(dev->regs.pmen & PWRBTN_EN);
    acpi_set_via_686(dev, 2);
    acpi_reset(dev);
    CHECK(!(dev->regs.pmen & PWRBTN_EN));
    CHECK(dev->regs.gpo_val == 0x03ffffff);
    done(dev);
}

/* Offsets from 40h up are not the ACPI registers again: a write of FFFFh to
   the 686B's read-only 45h (the CUV4X-LS's S3 resume) was SLP_EN with
   SLP_TYP 7 through the common code's 3Fh mask. */
static void
test_via_no_alias(void)
{
    acpi_t *dev = make(&acpi_via_596b_device);

    acpi_set_via_686(dev, 2);
    acpi_reset(dev);
    wr(dev, 0x04, 0x01); /* SCI_EN */
    wr(dev, 0x44, 0xff);
    wr(dev, 0x45, 0xff);
    CHECK(power_offs == 0);
    CHECK(acpi_sleep_state() == 0);
    CHECK(rd(dev, 0x04) == 0x01);
    CHECK(rd(dev, 0x50) == 0x00); /* not the GPE block at 10h */
    CHECK(rd(dev, 0x44) != 0x01); /* its own register, not PM1_CNT */
    done(dev);
}

/* SLP_TYP 3 is reserved on the 596B/686: with an SMI (the BIOS's trap of
   the write) the BIOS decides; with none it is Power On Suspend, as before. */
static void
test_via_reserved_slp_typ(void)
{
    acpi_t *dev = make(&acpi_via_596b_device);

    wr(dev, 0x05, 0x2c);           /* SLP_EN, SLP_TYP 3 */
    CHECK(acpi_sleep_state() == 0); /* not at once */
    advance(30);
    CHECK(acpi_sleep_state() != 0); /* no SMI came: POS */
    done(dev);

    dev = make(&acpi_via_596b_device);
    wr(dev, 0x05, 0x2c);
    acpi_raise_smi(dev, 1);         /* the trap's SMI */
    advance(30);
    CHECK(acpi_sleep_state() == 0);
    wr(dev, 0x05, 0x24);            /* the handler's real type: STR */
    CHECK(acpi_sleep_state() != 0);
    CHECK(dev->sleep_typ == 1);
    done(dev);
}

/* ---------------------------------------------------------------- SiS 5595 */

/* RI_STS with RI_EN: SCI with SCI_EN, else SMI# through LEG_EN SMI_EN. */
static void
test_sis5595_ri(void)
{
    acpi_t *dev = make(&acpi_sis_5595_device);

    wr(dev, 0x18, 0x02); /* RI_EN */
    wr(dev, 0x04, 0x01); /* SCI_EN */
    acpi_gpe_event(ACPI_GPE_RI);
    CHECK(sci_level_seen);
    CHECK(smi_count == 0);
    done(dev);

    dev = make(&acpi_sis_5595_device);
    wr(dev, 0x18, 0x02);
    wr(dev, 0x31, 0x20); /* SMI_EN */
    acpi_gpe_event(ACPI_GPE_RI);
    CHECK(!sci_level_seen);
    CHECK(smi_count == 1);
    done(dev);
}

/* The general purpose timer counts down at 1 us, reads its count, runs
   out once and sets GPTMR_STS. */
static void
test_sis5595_gp_timer(void)
{
    acpi_t *dev = make(&acpi_sis_5595_device);

    wr(dev, 0x1f, 100);
    CHECK(rd(dev, 0x1f) == 100);
    advance(40);
    CHECK((rd(dev, 0x1f) >= 59) && (rd(dev, 0x1f) <= 61));
    advance(70);
    CHECK(dev->regs.gpe_sts & 0x00000400);
    CHECK(rd(dev, 0x1f) == 0);
    advance(200);
    CHECK(!timer_is_enabled(&dev->gp_timer));
    done(dev);
}

/* SMB_STS latches whatever SMB_EN says. */
static void
test_sis5595_smbus(void)
{
    acpi_t *dev = make(&acpi_sis_5595_device);

    acpi_sis5595_smbus_event(dev);
    CHECK(dev->regs.gpe_sts & 0x00000800);
    CHECK(smi_count == 0);
    done(dev);
}

/* ---------------------------------------------------------------- SMC */

/* The PM timer runs only with TMR_ON_OFF (MSC_EN bit 1). */
static void
test_smc_timer(void)
{
    acpi_t  *dev = make(&acpi_smc_device);
    uint32_t t0;

    t0 = acpi_timer_get(dev);
    advance(1000);
    CHECK(acpi_timer_get(dev) == t0);
    acpi_aux_reg_write_smc(1, 0x06, 0x02, dev);
    advance(1000);
    CHECK(acpi_timer_get(dev) > t0 + 3000);
    t0 = acpi_timer_get(dev);
    acpi_aux_reg_write_smc(1, 0x06, 0x00, dev);
    advance(1000);
    CHECK(acpi_timer_get(dev) == t0);
    done(dev);
}

/* ---------------------------------------------------------------- ALi */

/* The M1543C's EGPI1-7 (GPE1 bits 7-1) raise SCI; the M1543 has no such
   bits. */
static void
test_ali_egpi(void)
{
    acpi_t *dev = make(&acpi_ali_device);

    acpi_set_ali_m1543c(dev, 1);
    acpi_set_sci_hook(dev, sci_hook, NULL);
    wr(dev, 0x1e, 0x02);
    wr(dev, 0x04, 0x01);
    dev->regs.gpsts1 |= 0x02;
    acpi_update_irq(dev);
    CHECK(sci_level_seen);
    done(dev);

    dev = make(&acpi_ali_device);
    wr(dev, 0x1e, 0x02);
    CHECK(!(dev->regs.gpen1 & 0x02));
    done(dev);
}

/* ---------------------------------------------------------------- ICH2 */

/* GPE1_STS follows the GPIs: set while one is active, a status write
   cannot clear it until the input goes inactive (9.8.3.11); routed to SCI
   by GPI_ROUT with its GPE1_EN bit. */
static void
test_ich2_gpi(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    acpi_set_sci_hook(dev, sci_hook, NULL);
    wr(dev, 0x04, 0x01);              /* SCI_EN */
    acpi_ich_set_gpi(dev, 0x0001);
    CHECK(rd(dev, 0x2c) & 0x01);
    CHECK(!sci_level_seen);
    wr(dev, 0x2c, 0x01);              /* still active: stays set */
    CHECK(rd(dev, 0x2c) & 0x01);
    acpi_ich_set_gpi_rout(dev, 0x00000002); /* GPI[0] to SCI */
    wr(dev, 0x2e, 0x01);              /* GPI0_EN */
    CHECK(sci_level_seen);
    acpi_ich_set_gpi(dev, 0x0000);    /* inactive: the bit stays until cleared */
    CHECK(rd(dev, 0x2c) & 0x01);
    wr(dev, 0x2c, 0x01);
    CHECK(!(rd(dev, 0x2c) & 0x01));
    CHECK(!sci_level_seen);
    /* GPIO2 and GPIO5 are not implemented. */
    acpi_ich_set_gpi(dev, 0x0024);
    CHECK(!(rd(dev, 0x2c) & 0x24));
    done(dev);
}

/* DEVACT_STS bits 9:6: PIRQ[A or E] .. PIRQ[D or H] activity, R/WC. */
static void
test_ich2_pirq_activity(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    acpi_ich_pirq_activity(dev, 5); /* PIRQF: PIRQBF_ACT_STS, bit 7 */
    CHECK(rd(dev, 0x44) == 0x80);
    acpi_ich_pirq_activity(dev, 3); /* PIRQD: bit 9 */
    CHECK(rd(dev, 0x45) == 0x02);
    wr(dev, 0x44, 0x80);
    wr(dev, 0x45, 0x02);
    CHECK((rd(dev, 0x44) == 0x00) && (rd(dev, 0x45) == 0x00));
    CHECK(!smi_count);
    done(dev);
}

/* S5 (SLP_TYP 111b): with no wake event armed the emulator ends; with a
   resume-well one (a GPI[7:0] enable) the machine stays off until it comes,
   then resets and sets WAK_STS. GPI[15:8] are core-well, S1 only. */
static void
test_ich2_soft_off(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    wr(dev, 0x05, 0x3c);
    CHECK(power_offs == 1);
    CHECK(!dev->sleeping);
    done(dev);

    dev = make(&acpi_intel_ich2_device);
    wr(dev, 0x2f, 0x01);               /* GPI8_EN: core well, no S5 wake */
    wr(dev, 0x05, 0x3c);
    CHECK(power_offs == 1);
    done(dev);

    dev = make(&acpi_intel_ich2_device);
    wr(dev, 0x2e, 0x02);               /* GPI1_EN */
    wr(dev, 0x05, 0x3c);
    CHECK(power_offs == 0);
    CHECK(dev->sleeping && (dev->sleep_flags & SUS_SOFT_OFF));
    acpi_sleep_run(1000);
    CHECK(dev->sleeping);
    acpi_ich_set_gpi(dev, 0x0002);
    CHECK(dev->wake_pending);
    hard_resets = 0;
    acpi_sleep_run(1000);
    CHECK(!dev->sleeping);
    CHECK(hard_resets == 1);           /* a power-on: the machine is made again */
    CHECK(resets == 0);
    done(dev);
}

/* TCO_STS (SMI_STS bit 13) is the read-only OR of the TCO status. */
/* Beige: pause_on_sleep pauses the emulator, but not while a network card waits
   for a packet to wake the machine: PME# then does. */
static void
test_pause_on_sleep_network(void)
{
    for (int armed = 0; armed < 2; armed++) {
        acpi_t *dev = make(&acpi_intel_ich2_device);

        pause_on_sleep = 1;
        net_wake_armed = armed;
        wr(dev, 0x2b, 0x08); /* PME_EN */
        wr(dev, 0x05, 0x24);
        CHECK(dev->sleeping);
        CHECK(atomic_load(&acpi_sleep_pause) == (armed ? 0 : ACPI_SLEEP_PAUSED));
        acpi_gpe_event(ACPI_GPE_GPI);
        CHECK(dev->wake_pending);
        acpi_sleep_run(1000);
        CHECK(!dev->sleeping);
        pause_on_sleep = 0;
        net_wake_armed = 0;
        done(dev);
    }
}

static void
test_ich2_tco_sts(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    CHECK(!(rd(dev, 0x35) & 0x20));
    wr(dev, 0x62, 0x00); /* TCO_DAT_IN: OS_TCO_SMI */
    CHECK(rd(dev, 0x35) & 0x20);
    wr(dev, 0x35, 0x20); /* not write-1-to-clear */
    CHECK(rd(dev, 0x35) & 0x20);
    wr(dev, 0x64, 0x02); /* clear OS_TCO_SMI in TCO1_STS */
    CHECK(!(rd(dev, 0x35) & 0x20));
    done(dev);
}

/* Both UHCIs' legacy SMIs land on LEGACY_USB_STS (bit 3); bit 17 is
   reserved on the ICH2. */
static void
test_ich2_usb_legacy(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    acpi_ich_usb_legacy(dev, 1, 1);
    CHECK(rd(dev, 0x34) & 0x08);
    CHECK(!(rd(dev, 0x36) & 0x02));
    done(dev);
}

/* The TCO timer: TIMEOUT and an SMI# at the first time-out, a reboot at
   the second, unless halted or NO_REBOOT. */
static void
test_ich2_tco_timer(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    CHECK(rd(dev, 0x60) == 4);
    wr(dev, 0x30, 0x01);   /* GBL_SMI_EN */
    wr(dev, 0x31, 0x20);   /* TCO_EN */
    advance(600000 * 4 + 1000);
    CHECK(rd(dev, 0x64) & 0x08); /* TIMEOUT */
    CHECK(smi_count == 1);
    CHECK(cf9_resets == 0);
    advance(600000 * 4 + 1000);
    CHECK(rd(dev, 0x66) & 0x02); /* SECOND_TO_STS */
    CHECK(cf9_resets == 1);
    done(dev);

    /* Halted, it does not count. */
    dev = make(&acpi_intel_ich2_device);
    wr(dev, 0x69, 0x08);
    advance(600000 * 10);
    CHECK(rd(dev, 0x60) == 4);
    CHECK(!(rd(dev, 0x64) & 0x08));
    done(dev);

    /* NO_REBOOT: the second time-out reboots nothing. */
    dev = make(&acpi_intel_ich2_device);
    acpi_ich_set_no_reboot(dev, 1);
    wr(dev, 0x61, 0x05);
    wr(dev, 0x60, 0x00);   /* reload: 5 */
    CHECK(rd(dev, 0x60) == 5);
    advance(600000 * 11);
    CHECK(rd(dev, 0x66) & 0x02);
    CHECK(cf9_resets == 0);
    done(dev);
}

/* TCO_STS counts only the TCO SMI causes: TCO_INT_STS (a TCO_DAT_OUT
   write) and SECOND_TO_STS do not, BIOSWR_STS does; the TCO interrupt goes
   to the hook, or to SCI with TCOSCI_EN. */
static int tco_level;
static void tco_hook(UNUSED(void *priv), int level) { tco_level = level; }

static void
test_ich2_tco_causes(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    acpi_ich_set_tco_hook(dev, tco_hook, NULL);
    wr(dev, 0x63, 0x55);  /* TCO_DAT_OUT */
    CHECK(rd(dev, 0x64) & 0x04);
    CHECK(!(rd(dev, 0x35) & 0x20));
    CHECK(tco_level == 1);
    wr(dev, 0x64, 0x04);
    CHECK(tco_level == 0);
    wr(dev, 0x2a, 0x40);  /* TCOSCI_EN */
    wr(dev, 0x63, 0x01);
    CHECK(tco_level == 0);
    CHECK(rd(dev, 0x28) & 0x40); /* TCOSCI_STS */
    dev->regs.tco[0x06] |= 0x02; /* SECOND_TO_STS, kept across a reset */
    CHECK(!(rd(dev, 0x35) & 0x20));
    acpi_ich_bios_write(dev);
    CHECK(rd(dev, 0x65) & 0x01);
    CHECK(rd(dev, 0x35) & 0x20);
    wr(dev, 0x65, 0x01);
    CHECK(!(rd(dev, 0x35) & 0x20));
    wr(dev, 0x64, 0x01);  /* NMI2SMI_STS is read-only */
    /* TCO1_CNT 15:8: TCO_TMR_HLT 11, SENDNOW 10, NMI2SMI_EN 9, NMI_NOW 8
       (ICH2 9.9.8). */
    wr(dev, 0x69, 0x01);  /* NMI_NOW, NMIs disabled at 70h: no NMI */
    CHECK(nmi_count == 0);
    CHECK(rd(dev, 0x69) & 0x01);
    wr(dev, 0x69, 0x01);  /* write 1 clears */
    CHECK(!(rd(dev, 0x69) & 0x01));
    wr(dev, 0x69, 0x02);  /* NMI2SMI_EN alone: stored, no NMI */
    CHECK(rd(dev, 0x69) == 0x02);
    CHECK(nmi_count == 0);
    wr(dev, 0x69, 0x00);
    nmi_mask = 1;
    wr(dev, 0x69, 0x01);
    CHECK(nmi_count == 1);
    wr(dev, 0x69, 0x01);
    nmi_mask = 0;
    CHECK(rd(dev, 0x70) == 0x03); /* SW_IRQ_GEN */
    done(dev);
}

/* The device activity monitors: DEVACT_STS records an access, DEVTRAP_EN
   makes it an SMI# with DEVMON_STS and the bus trackers latched. */
static void
test_ich2_device_traps(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    wr(dev, 0x30, 0x01);  /* GBL_SMI_EN */
    CHECK(!acpi_ich_trap_wanted(dev, 12));
    acpi_ich_device_trap(dev, 12, 0x64, 1, 1);
    CHECK(rd(dev, 0x45) & 0x10);  /* KBC_ACT_STS */
    CHECK(smi_count == 0);
    wr(dev, 0x45, 0x10);
    CHECK(!(rd(dev, 0x45) & 0x10));
    wr(dev, 0x49, 0x10);  /* KBC_TRP_EN */
    CHECK(acpi_ich_trap_wanted(dev, 12));
    acpi_ich_device_trap(dev, 12, 0x64, 1, 1);
    CHECK(smi_count == 1);
    CHECK(rd(dev, 0x35) & 0x10);  /* DEVMON_STS */
    CHECK(rd(dev, 0x4c) == 0x64);
    CHECK(rd(dev, 0x4e) == 0xe3); /* BE# 1110b, I/O write */
    wr(dev, 0x45, 0x10);
    CHECK(!(rd(dev, 0x35) & 0x10));
    /* Monitor 5: its status only while its trap is enabled. */
    acpi_ich_device_trap(dev, 16 + 5, 0x1234, 0, 2);
    CHECK(!(rd(dev, 0x41) & 0x20));
    wr(dev, 0x41, 0x02);
    acpi_ich_device_trap(dev, 16 + 5, 0x1234, 0, 2);
    CHECK((rd(dev, 0x41) & 0x22) == 0x22);
    wr(dev, 0x41, 0x22);
    CHECK((rd(dev, 0x41) & 0x22) == 0x02);
    done(dev);
}

/* Beige: the ICH (82801AA) and ICH0 (82801AB) variants of the block
   (datasheet 290655-003, 8.8.3 and 8.9): 16-bit SMI_EN/SMI_STS, no MCSMI,
   GPE0/GPE1 bits of their own, no FORCE_THTL, no DEVTRAP_EN, two I/O
   monitors at 40h, no SW_IRQ_GEN; the ICH0 has no Alert On LAN. */
static void
test_ich_variants(void)
{
    for (int type = ACPI_ICH_82801AA; type <= ACPI_ICH_82801AB; type++) {
        acpi_t *dev = make(&acpi_intel_ich2_device);

        acpi_ich_set_type(dev, type);
        acpi_reset(dev);
        CHECK(rd(dev, 0x70) == 0x00); /* no SW_IRQ_GEN */
        wr(dev, 0x70, 0x03);
        CHECK(rd(dev, 0x70) == 0x00);
        wr(dev, 0x30, 0xff);
        wr(dev, 0x31, 0xff);
        wr(dev, 0x32, 0xff);
        CHECK(rd(dev, 0x31) == 0x60); /* 1MIN_EN, TCO_EN; no MCSMI_EN */
        CHECK(rd(dev, 0x32) == 0x00);
        wr(dev, 0x30, 0x00);
        wr(dev, 0x31, 0x00);
        /* An SMBus SMI#: a cause, but no SMBUS_SMI_STS. */
        wr(dev, 0x30, 0x01);
        acpi_ich_smbus_smi(dev, 1);
        CHECK(smi_count == 1);
        CHECK(rd(dev, 0x36) == 0x00);
        acpi_ich_smbus_smi(dev, 0);
        wr(dev, 0x30, 0x00);
        /* GPE0_EN: SMB_WAK_EN (7), no USB2_EN (4). */
        wr(dev, 0x2a, 0xff);
        CHECK(rd(dev, 0x2a) == 0xed);
        wr(dev, 0x2e, 0xff);
        wr(dev, 0x2f, 0xff);
        CHECK(rd(dev, 0x2e) == 0xe3 && rd(dev, 0x2f) == 0x3b);
        /* PROC_CNT: no FORCE_THTL (8). */
        wr(dev, 0x11, 0x01);
        CHECK(rd(dev, 0x11) == 0x00);
        /* No DEVTRAP_EN: an access is activity, never an SMI#. EOS lets
           the next SMI# through. */
        wr(dev, 0x30, 0x03);
        wr(dev, 0x49, 0x10);
        CHECK(rd(dev, 0x49) == 0x00);
        smi_count = 0;
        acpi_ich_device_trap(dev, 12, 0x64, 1, 1);
        CHECK(smi_count == 0);
        CHECK(rd(dev, 0x45) & 0x10);
        /* I/O monitor 2 (IOMON2_EN 9): IOMON2_STS (13) and DEVMON_STS. */
        CHECK(!acpi_ich_trap_wanted(dev, 16 + 2));
        wr(dev, 0x41, 0x02);
        CHECK(acpi_ich_trap_wanted(dev, 16 + 2));
        acpi_ich_device_trap(dev, 16 + 2, 0x0300, 0, 1);
        CHECK(smi_count == 1);
        CHECK(rd(dev, 0x41) == 0x22);
        CHECK(rd(dev, 0x35) & 0x10);
        wr(dev, 0x41, 0x22); /* clear the status, keep the enable */
        CHECK(rd(dev, 0x41) == 0x02);
        CHECK(!(rd(dev, 0x35) & 0x10));
        /* TCO_MESSAGE1: Alert On LAN, the ICH's but not the ICH0's. */
        wr(dev, 0x6c, 0x5a);
        CHECK(rd(dev, 0x6c) == ((type == ACPI_ICH_82801AA) ? 0x5a : 0x00));
        done(dev);
    }
}

/* The software SMI timer: 64 ms by default, 1.5 ms with SWSMI_RATE_SEL. */
static void
test_ich2_swsmi_rate(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    acpi_ich_set_rates(dev, 0, 0);
    CHECK(dev->ich_swsmi_us == 64000.0);
    acpi_ich_set_rates(dev, 0, 1);
    CHECK(dev->ich_swsmi_us == 1500.0);
    done(dev);
}

/* THRM_DTY (PROC_CNT bits 7-5) takes only its first write after reset. */
static void
test_ich2_thrm_dty(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    wr(dev, 0x10, 0x60);
    CHECK((rd(dev, 0x10) & 0xe0) == 0x60);
    wr(dev, 0x10, 0xa2);
    CHECK((rd(dev, 0x10) & 0xe0) == 0x60);
    CHECK(rd(dev, 0x10) & 0x02);
    acpi_reset(dev);
    wr(dev, 0x10, 0xa0);
    CHECK((rd(dev, 0x10) & 0xe0) == 0xa0);
    done(dev);
}

/* The 686B's PM1_CNT bit 8: STD (SLP_TYP 010b) resets instead of soft off.
   Bit 15 (Soft Resume) is stored on the 686A/B. */
static void
test_via_686b_std(void)
{
    acpi_t *dev = make(&acpi_via_596b_device);

    acpi_set_via_686(dev, 2);
    wr(dev, 0x05, 0x29); /* SLP_EN, SLP_TYP 010b, bit 8 */
    CHECK(cf9_resets == 1);
    CHECK(power_offs == 0);
    wr(dev, 0x05, 0x80);
    CHECK(rd(dev, 0x05) & 0x80);
    done(dev);

    dev = make(&acpi_via_596b_device);
    wr(dev, 0x05, 0x28); /* SLP_EN, SLP_TYP 010b, bit 8 clear: soft off */
    CHECK(power_offs == 1);
    CHECK(cf9_resets == 0);
    done(dev);
}

/* TCO_TMR takes 2 and up (specification update, correction 34). */
static void
test_ich2_tco_tmr(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    wr(dev, 0x61, 0x01);
    CHECK(rd(dev, 0x61) == 0x04);
    wr(dev, 0x61, 0x02);
    CHECK(rd(dev, 0x61) == 0x02);
    done(dev);
}

/* S3 powers the core well off: SMI_EN, SMI_STS and PM1_CNT's SCI_EN come
   back at their defaults after the wake (290687 9.8.3), while WAK_STS (in
   the resume well) is set. The 3IWM-E's Award BIOS traps SLP_EN with
   SLP_SMI_EN; its kept SMI_EN/SLP_SMI_STS raised an SMI# in the resume path
   before the BIOS had any SMI handler. */
static void
test_ich2_s3_core_well(void)
{
    acpi_t *dev = make(&acpi_intel_ich2_device);

    wr(dev, 0x30, 0x11); /* GBL_SMI_EN, SLP_SMI_EN */
    wr(dev, 0x04, 0x01); /* SCI_EN */
    wr(dev, 0x05, 0x34); /* SLP_EN, SLP_TYP 101b (S3): trapped */
    CHECK(smi_count == 1);
    CHECK(acpi_sleep_state() == 0);
    CHECK(rd(dev, 0x34) & 0x10); /* SLP_SMI_STS */
    wr(dev, 0x30, 0x01); /* the handler: SLP_SMI_EN off, then sleeps */
    wr(dev, 0x05, 0x34);
    CHECK(acpi_sleep_state() != 0);
    CHECK(acpi_wake());
    acpi_sleep_run(1000);
    CHECK(acpi_sleep_state() == 0);
    CHECK(rd(dev, 0x30) == 0x00);
    CHECK(rd(dev, 0x34) == 0x00);
    CHECK(!(rd(dev, 0x04) & 0x01)); /* SCI_EN */
    CHECK(rd(dev, 0x01) & 0x80);    /* WAK_STS */
    CHECK(smi_count == 1);
    done(dev);
}

int
main(void)
{
    test_piix4_rtc();
    test_piix4_tmrof_sci();
    test_piix4_eos();
    test_piix4_cc_sts();
    test_bus_master();
    test_piix4_sleep();
    test_board_hooks();
    test_via_glbctl_read();
    test_via_insmi();
    test_via_gp23();
    test_via_686();
    test_via_no_alias();
    test_via_reserved_slp_typ();
    test_via_insmi_wake();
    test_via_cx_in_smi();
    test_sis5595_ri();
    test_sis5595_gp_timer();
    test_sis5595_smbus();
    test_smc_timer();
    test_ali_egpi();
    test_ich2_tco_sts();
    test_ich2_gpi();
    test_ich2_pirq_activity();
    test_ich2_soft_off();
    test_pause_on_sleep_network();
    test_ich2_usb_legacy();
    test_ich2_tco_timer();
    test_ich2_tco_causes();
    test_ich2_swsmi_rate();
    test_ich2_device_traps();
    test_ich_variants();
    test_ich2_thrm_dty();
    test_via_686b_std();
    test_ich2_tco_tmr();
    test_ich2_s3_core_well();

    printf("acpi: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
