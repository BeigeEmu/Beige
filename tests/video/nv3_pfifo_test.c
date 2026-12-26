/* The RIVA 128's PFIFO registers: each cache's puller keeps its own context state. */
#include "../../src/video/nv/nv3/subsystems/nv3_pfifo.c"

#define CHECK(x)                                            \
    do {                                                    \
        if (!(x)) {                                         \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x); \
            exit(1);                                        \
        }                                                   \
    } while (0)

static nv3_t card;
nv3_t       *nv3 = &card;

static void
test_puller_ctx_state(void)
{
    static const struct {
        uint32_t reg;
        uint32_t other;
    } t[2] = {
        { NV3_PFIFO_CACHE0_PULLER_CTX_STATE, NV3_PFIFO_CACHE1_PULLER_CTX_STATE },
        { NV3_PFIFO_CACHE1_PULLER_CTX_STATE, NV3_PFIFO_CACHE0_PULLER_CTX_STATE }
    };

    for (int i = 0; i < 2; i++) {
        nv3_pfifo_write(t[i].reg, 0x10);
        nv3_pfifo_write(t[i].other, 0);
        CHECK(nv3_pfifo_read(t[i].reg) == 0x10);
        CHECK(nv3_pfifo_read(t[i].other) == 0);
    }
}

int
main(void)
{
    card.pmc.enable = 0xFFFFFFFF;
    test_puller_ctx_state();
    puts("NV3 PFIFO tests passed");
    return 0;
}

/* What nv3_pfifo.c calls in the rest of the card and the emulator: not reached here */
cpu_state_t cpu_states[1];
int         nv_do_log;
uint32_t    nv3_mmio_trace_left;

void
always_log(const char *fmt, ...)
{
}

void(nv_log)(const char *fmt, ...)
{
}

void(nv_log_verbose_only)(const char *fmt, ...)
{
}

uint32_t
nv3_ramin_read32(uint32_t addr, void *priv)
{
    CHECK(0);
    return 0;
}

void
nv3_ramin_write32(uint32_t addr, uint32_t val, void *priv)
{
    CHECK(0);
}

bool
nv3_ramin_find_object(uint32_t name, uint32_t cache_num, uint8_t channel_id, uint8_t subchannel_id)
{
    CHECK(0);
    return false;
}

void
nv3_debug_ramin_print_context_info(uint32_t name, nv3_ramin_context_t context)
{
    CHECK(0);
}

uint32_t
nv3_pmc_handle_interrupts(bool send_now)
{
    CHECK(0);
    return 0;
}

void
nv3_pfifo_interrupt(uint32_t id, bool fire_now)
{
    CHECK(0);
}

void
nv3_pgraph_interrupt_context_switch(void)
{
    CHECK(0);
}

void
nv3_pgraph_submit(uint32_t param, uint16_t method, uint8_t channel, uint8_t subchannel, uint8_t class_id, nv3_ramin_context_t context)
{
    CHECK(0);
}

const uint8_t *
agpgart_bus_ptr(uint32_t addr, uint32_t len)
{
    CHECK(0);
    return NULL;
}

void
dma_bm_read(uint32_t addr, uint8_t *data, uint32_t len, int size)
{
    CHECK(0);
}

void
timer_on_auto(pc_timer_t *timer, double period)
{
    CHECK(0);
}
