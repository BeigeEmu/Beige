/*
 * Port CF9h, the reset control register: which writes reset what, on the usual register (D1 full or INIT only, D2 the
 * trigger, by its rising edge) and on the SiS 5581/5582's and 5597/5598's (11 in D[3:2], no edge needed).  pci.c is the
 * real one, included here; the resets it calls are counted.  D4 chooses what a keyboard reset drives: 1 is INIT on the SiS
 * 501, 551x and 5571, CPURST on the 5581/5582 and 5597/5598; other chipsets have no such bit.
 */
#include "../../src/pci.c"


static int full, soft, devices, checks, failures;

int             cpu_cpurst_on_sr;
cpu_state_t     cpu_states[1];
int             cpu_use_dynarec;
int             mem_a20_alt;
const device_t  dec21150_device;

void resetx86(void) { full++; }
void softresetx86(void) { soft++; }
void device_reset_all(uint32_t match_flags) { devices += (match_flags == DEVICE_ALL); }
void dma_reset(void) { }
void dma_set_at(uint8_t at) { (void) at; }
void flushmmucache(void) { }
void mem_a20_recalc(void) { }
void pic_reset(void) { }
void pic_set_pci_flag(int pci) { (void) pci; }
void pic_elcr_set_enabled(int enabled) { (void) enabled; }
void pic_elcr_io_handler(int set) { (void) set; }
void picint_common(uint16_t num, int level, int set, uint8_t *state) { (void) num; (void) level; (void) set; (void) state; }
void picint_steered(uint16_t num, int level, int set, uint8_t *state) { (void) num; (void) level; (void) set; (void) state; }
int  ioapic_pci_intin_own_wire(uint8_t intin, uint8_t irq) { (void) intin; (void) irq; return 0; }
uint8_t ioapic_pirq_intin(uint8_t pirq) { return pirq; }
int  ioapic_pirq_steered_isa(void) { return 0; }
void ioapic_intin_irq(uint8_t pin, int level, int set) { (void) pin; (void) level; (void) set; }
int  ioapic_legacy_irq_enabled(void) { return 0; }
uint8_t ioapic_legacy_irq_intin(uint8_t irq) { return irq; }
void *device_add_inst(const device_t *dev, int inst) { (void) dev; (void) inst; return NULL; }
const char *device_get_name_from_priv(void *priv) { (void) priv; return ""; }
int  ui_msgbox(int flags, char *message) { (void) flags; (void) message; return 0; }
void fatal(const char *fmt, ...) { fputs(fmt, stderr); exit(2); }
void io_handler(uint8_t set, uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
                void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) set; (void) base; (void) size; (void) inb; (void) inw; (void) inl; (void) outb; (void) outw; (void) outl; (void) priv;
}

/* One write, and the full resets and INITs it has to cause. */
static void
wr(const char *board, uint8_t val, int want_full, int want_soft)
{
    full = soft = devices = 0;
    pci_write(0xcf9, val, NULL);
    checks++;
    /* With the recompiler a full reset is asked for through cpu_init, without it done at once. */
    if ((devices != want_full) || (full > want_full) || (soft != want_soft)) {
        failures++;
        printf("FAIL %s, CF9h = %02X: %d full resets and %d INITs, not %d and %d\n", board, val, devices, soft, want_full, want_soft);
    }
}

/* One write that resets nothing, and what a keyboard reset drives after it: 1 = CPURST, 0 = INIT. */
static void
d4(const char *board, uint8_t val, int want)
{
    wr(board, val, 0, 0);
    checks++;
    if (cpu_cpurst_on_sr != want) {
        failures++;
        printf("FAIL %s, CF9h = %02X: a keyboard reset drives %s, not %s\n", board, val,
               cpu_cpurst_on_sr ? "CPURST" : "INIT", want ? "CPURST" : "INIT");
    }
}

int
main(void)
{
    static const int flags[] = { PCI_CONFIG_TYPE_1, PCI_CONFIG_TYPE_1 | FLAG_TRC_CONTROLS_CPURST };

    for (int i = 0; i < 2; i++) {
        const char *name = i ? "SiS 5571" : "PIIX";

        pci_init(flags[i]);
        wr(name, 0x02, 0, 0);
        wr(name, 0x06, 1, 0);
        wr(name, 0x06, 1, 0);
        wr(name, 0x00, 0, 0);
        wr(name, 0x04, 0, 1);
        wr(name, 0x04, 0, 0); /* no edge */
        wr(name, 0x1c, 0, 0);
        wr(name, 0x00, 0, 0);
        wr(name, 0x1c, 0, 1);
        cpu_cpurst_on_sr = 0;
        d4(name, 0x00, i); /* the PIIX has no D4: always INIT */
        d4(name, 0x10, 0);
        d4(name, 0x01, i);
        d4(name, 0x11, 0);
    }
    pci_init(PCI_CONFIG_TYPE_1 | FLAG_TRC_CONTROLS_CPURST | FLAG_TRC_D3_D2_RESETS | FLAG_TRC_D4_CPURST);
    wr("SiS 5597", 0x10, 0, 0); /* the SP97-XV's BIOS early in its start */
    wr("SiS 5597", 0x1c, 1, 0); /* ... and to leave its setup */
    wr("SiS 5597", 0x1c, 1, 0);
    wr("SiS 5597", 0x0c, 1, 0);
    wr("SiS 5597", 0x08, 0, 0);
    wr("SiS 5597", 0x18, 0, 0);
    wr("SiS 5597", 0x02, 0, 0); /* Beige's own full reset */
    wr("SiS 5597", 0x06, 1, 0);
    d4("SiS 5597", 0x00, 0); /* the SQ-578's BIOS before a keyboard reset */
    d4("SiS 5597", 0x10, 1); /* both boards' BIOSes in their start */
    d4("SiS 5597", 0x01, 0);
    d4("SiS 5597", 0x18, 1);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
