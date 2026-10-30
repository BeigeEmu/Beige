#ifndef EMU_808X_MARTY_BEIGE_H
#define EMU_808X_MARTY_BEIGE_H

#include <stdbool.h>
#include <stdint.h>

bool m808x_beige_should_use(void);
bool m808x_beige_active(void);

void m808x_beige_reset(int hard);
void m808x_beige_refresh(void);
void m808x_beige_dma_request(unsigned wait_clocks);
void m808x_beige_dma_request_ex(unsigned wait_clocks,
                                void (*ack_callback)(void *opaque),
                                void *opaque);
bool m808x_beige_dma_try_request_ex(unsigned wait_clocks,
                                    void (*ack_callback)(void *opaque),
                                    void *opaque);
bool m808x_beige_dma_cancel_request_ex(void (*ack_callback)(void *opaque),
                                       void *opaque);
uint64_t m808x_beige_cycle_number(void);
void m808x_beige_wait(int clocks, int bus);
void m808x_beige_external_sub_cycles(int clocks);
void m808x_beige_interrupt(uint16_t vector);
void m808x_beige_iret_complete(void);

void m808x_beige_pfq_set_pos(int pos);
void m808x_beige_pfq_set_ip(uint16_t ip);
void m808x_beige_pfq_set_prefetching(int enabled);
int m808x_beige_pfq_get_pos(void);
uint16_t m808x_beige_pfq_get_ip(void);
int m808x_beige_pfq_get_prefetching(void);
int m808x_beige_pfq_get_size(void);

#ifdef M808X_BEIGE_TESTING
bool m808x_beige_test_halted(void);
uint64_t m808x_beige_test_captured_wait_clocks(void);
uint64_t m808x_beige_test_tw_clocks(void);
unsigned m808x_beige_test_dma_state(void);
unsigned m808x_beige_test_dma_wait_states(void);
bool m808x_beige_test_dma_holda(void);
bool m808x_beige_test_dma_ack(void);
bool m808x_beige_test_dma_aen(void);
unsigned m808x_beige_test_t_cycle(void);
unsigned m808x_beige_test_bus_status(void);
#endif

#endif
