#include "../../src/device/kbc_at_ctrl.c"
#include <beige/cpu_lock.h>

uint64_t tsc;
cpu_state_t cpu_states[1]; /* cpu_state is (*cpu_cur): processor 0 here */
int isa_cycles;
int cpu_isa_speed;
CPU *cpu_s;

static unsigned keyboard_irqs, auxiliary_irqs;
static pc_timer_t background_timer;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);   \
            exit(1);                                                         \
        }                                                                    \
    } while (0)

void
fatal(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(1);
}

int
machine_has_flags_ex(uintptr_t flags)
{
    return !!(flags & MACHINE_PS2_KBC);
}

/* What the rest of kbc_at.c reaches (machine-specific paths, the device
   layer, the CPU's resets): never called by these tests. */
CPU_LOCK_TLS int bql_depth;
CPU_LOCK_TLS int cpu_lock_in_turn;
int              cpu_cpurst_on_sr, is386, is486, keyboard_type, machine, mem_a20_alt, mem_a20_key;
int              acpi_sleeping;
const machine_t  machines[1];
const device_t   keyboard_at_generic_device;
void cpu_lock_report(int *r, const char *w, const char *f, int l) { }
void cpu_set_edx(void) { }
void *device_add(const device_t *d) { return NULL; }
void *device_add_params(const device_t *d, void *p) { return NULL; }
void device_reset_all(uint32_t f) { }
void dma_reset(void) { }
void dma_set_at(uint8_t at) { }
void flushmmucache(void) { }
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *),
                   uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *),
                   void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p) { }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *),
                      uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *),
                      void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p) { }
void kbc_at_dev_discard(atkbc_dev_t *d) { }
void keyboard_add_device(void) { }
void loadcs(uint16_t seg) { }
void loadcs_2386(uint16_t seg) { }
int machine_at_acera1g_init(const machine_t *m) { return 0; }
int machine_at_pl4600c_init(const machine_t *m) { return 0; }
int machine_at_sb486pv_init(const machine_t *m) { return 0; }
int machine_at_spc7700plw_init(const machine_t *m) { return 0; }
const device_t *machine_get_kbd_device(int m) { return NULL; }
uint8_t machine_get_p1(uint8_t p1) { return p1; }
void mem_a20_recalc(void) { }
void pci_reset(void) { }
void resetx86(void) { }
void softresetx86_from(int src) { }
uint8_t t3100e_config_get(void) { return 0; }
void t3100e_display_set(uint8_t v) { }
uint8_t t3100e_mono_get(void) { return 0; }
void t3100e_mono_set(uint8_t v) { }
void t3100e_turbo_set(uint8_t v) { }

#undef picint_common /* kbc_at.c sends its IRQs through the legacy USB gate first */
void
picint_common(uint16_t num, int level, int set, uint8_t *irq_state)
{
    if (set) {
        keyboard_irqs += !!(num & (1 << 1));
        auxiliary_irqs += !!(num & (1 << 12));
    }
    if (irq_state)
        *irq_state = set;
}

void
fdc37mx0x_watchdog_reset_ext(int reason)
{
}

int
keyboard_recv(uint16_t key)
{
    return 0;
}

void
t3100e_notify_set(uint8_t value)
{
}

static void
background_tick(void *priv)
{
    timer_advance_u64(&background_timer, 1000000ULL * TIMER_USEC);
}

void
rivatimer_init(void)
{
    /* timer_process expects another timer after removing the expired head. */
    timer_add(&background_timer, background_tick, NULL, 0);
    timer_set_delay_u64(&background_timer, 1000000ULL * TIMER_USEC);
}

static void
setup(atkbc_t *dev, unsigned cpu_mhz, int asic)
{
    timer_close();
    memset(dev, 0, sizeof(*dev));
    TIMER_USEC = (uint64_t) cpu_mhz << 32;
    timer_init();
    keyboard_irqs = auxiliary_irqs = 0;
    dev->misc_flags = FLAG_PS2;
    dev->is_asic = asic;
    dev->irq[0] = 1;
    dev->irq[1] = 12;
    dev->mem[0x20] = CCB_ENABLEKINT | CCB_ENABLEMINT;
    timer_add(&dev->kbc_irq_timer, kbc_at_irq, dev, 0);
}

static void
advance(unsigned cpu_mhz, unsigned microseconds)
{
    tsc += (uint64_t) cpu_mhz * microseconds;
    timer_process();
}

static void
output(atkbc_t *dev, unsigned channel, uint8_t byte)
{
    kbc_send_to_ob(dev, byte, channel, 0);
}

int
main(void)
{
    atkbc_t dev;

    for (unsigned cpu_mhz = 8; cpu_mhz <= 512; cpu_mhz *= 2) {
        for (unsigned channel = 1; channel <= 2; channel++) {
            setup(&dev, cpu_mhz, 0);
            output(&dev, channel, 0x41);
            advance(cpu_mhz, 2);
            CHECK(keyboard_irqs == 0 && auxiliary_irqs == 0);
            advance(cpu_mhz, 2);
            CHECK(keyboard_irqs == (channel == 1));
            CHECK(auxiliary_irqs == (channel == 2));
            CHECK(dev.do_irq == 0);
            CHECK(kbc_at_port_1_read(0x60, &dev) == 0x41);
            advance(cpu_mhz, 4);
            CHECK(keyboard_irqs + auxiliary_irqs == 1);

            setup(&dev, cpu_mhz, 0);
            output(&dev, channel, 0x41);
            advance(cpu_mhz, 1);
            CHECK(kbc_at_port_1_read(0x60, &dev) == 0x41);
            CHECK(!(dev.status & STAT_OFULL));
            CHECK(dev.do_irq == 0);
            CHECK(!timer_is_enabled(&dev.kbc_irq_timer));
            advance(cpu_mhz, 4);
            CHECK(keyboard_irqs == 0 && auxiliary_irqs == 0);

            /* A subsequent byte still gets its own delayed interrupt. */
            output(&dev, channel, 0x55);
            advance(cpu_mhz, 2);
            CHECK(keyboard_irqs == 0 && auxiliary_irqs == 0);
            advance(cpu_mhz, 2);
            CHECK(keyboard_irqs == (channel == 1));
            CHECK(auxiliary_irqs == (channel == 2));
            CHECK(kbc_at_port_1_read(0x60, &dev) == 0x55);

            setup(&dev, cpu_mhz, 1);
            output(&dev, channel, 0x41);
            CHECK(keyboard_irqs == (channel == 1));
            CHECK(auxiliary_irqs == (channel == 2));
            CHECK(kbc_at_port_1_read(0x60, &dev) == 0x41);
            advance(cpu_mhz, 4);
            CHECK(keyboard_irqs + auxiliary_irqs == 1);
        }

        setup(&dev, cpu_mhz, 0);
        dev.mem[0x20] |= CCB_TRANSLATE;
        output(&dev, 1, 0x83);
        CHECK(kbc_at_port_1_read(0x60, &dev) == 0x41);
        advance(cpu_mhz, 4);
        CHECK(keyboard_irqs == 0);

        setup(&dev, cpu_mhz, 0);
        dev.misc_flags = 0;
        output(&dev, 1, 0x41);
        CHECK(keyboard_irqs == 1);
        CHECK(dev.irq_state == 1);
        CHECK(kbc_at_port_1_read(0x60, &dev) == 0x41);
        CHECK(dev.irq_state == 0);
        advance(cpu_mhz, 4);
        CHECK(keyboard_irqs == 1);

        atkbc_t *closing = calloc(1, sizeof(*closing));
        CHECK(closing != NULL);
        setup(closing, cpu_mhz, 0);
        output(closing, 1, 0x41);
        kbc_at_close(closing);
        CHECK(background_timer.prev == NULL && background_timer.next == NULL);
        advance(cpu_mhz, 4);
        CHECK(keyboard_irqs == 0 && auxiliary_irqs == 0);
    }

    /* D2h/D3h's data byte (kbc_write_ob_now(), what both commands call when
       the byte arrives) is in the output buffer as soon as the 8042 has taken
       it, not one poll later: the AN430TX's SMM code puts a byte back with D2h
       and leaves SMM once IBF is clear. */
    for (int ps2 = 0; ps2 <= 1; ps2++) {
        for (uint8_t channel = 0; channel <= 2; channel += 2) {
            if (!ps2 && channel)
                continue;
            setup(&dev, 32, 0);
            dev.misc_flags = ps2 ? FLAG_PS2 : 0;
            dev.state      = STATE_MAIN_IBF;
            kbc_write_ob_now(&dev, 0x3c, channel);
            CHECK(dev.status & STAT_OFULL);
            CHECK(!!(dev.status & STAT_MFULL) == (channel == 2));
            CHECK(dev.state == STATE_MAIN_IBF && !dev.pending);
            CHECK(kbc_at_port_1_read(0x60, &dev) == 0x3c);

            /* A byte already waiting is not overwritten: the new one is left
               for the next poll, as before. */
            setup(&dev, 32, 0);
            dev.misc_flags = ps2 ? FLAG_PS2 : 0;
            output(&dev, 0, 0x11);
            kbc_write_ob_now(&dev, 0x22, channel);
            CHECK(dev.ob == 0x11);
            CHECK((dev.state == STATE_KBC_DELAY_OUT) && dev.pending && (dev.val == 0x22));
            CHECK(kbc_at_port_1_read(0x60, &dev) == 0x11);
        }
    }

    /* A byte for an auxiliary port with nothing on it: the 8042 waits 15 ms for
       the device's clock, then answers FEh with the timeout bit. BIOSes that
       look for a mouse spend that time ("System timer error" on the Compaq Presario 7100 without it). */
    setup(&dev, 32, 0);
    dev.state    = STATE_KBC_PARAM;
    dev.command  = 0xd4;
    dev.wantdata = 1;
    dev.ib       = 0xff;
    dev.status   = STAT_IFULL;
    int polls = 0;
    while (!(dev.status & STAT_OFULL) && (polls < 1000)) {
        kbc_at_poll_ps2(&dev);
        polls++;
    }
    CHECK((polls >= 150) && (polls <= 160)); /* of 100 us */
    CHECK((dev.status & (STAT_MFULL | STAT_RTIMEOUT)) == (STAT_MFULL | STAT_RTIMEOUT));
    CHECK(kbc_at_port_1_read(0x60, &dev) == 0xfe);
    timer_close();
    puts("KBC delayed IRQ tests passed");
    return 0;
}
