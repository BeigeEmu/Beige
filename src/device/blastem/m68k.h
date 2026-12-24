#ifndef M68K_H_
#define M68K_H_
#include <stdio.h>
#include "backend.h"
#include "host.h"

typedef struct m68k_options m68k_options;

typedef struct m68k_context m68k_context;
typedef m68k_context *(sync_fun)(m68k_context * context, uint32_t address);
typedef m68k_context *(*int_ack_fun)(m68k_context * context);
typedef m68k_context *(*m68k_reset_handler)(m68k_context *context);
void init_m68k_opts(m68k_options *opts, memmap_chunk * memmap, uint32_t num_chunks, uint32_t clock_divider, sync_fun *sync_components, int_ack_fun int_ack);
m68k_context *init_68k_context(m68k_options * opts, m68k_reset_handler *reset_handler);
void m68k_reset(m68k_context *context);
void start_68k_context(m68k_context *context, uint32_t pc);
uint16_t m68k_instruction_fetch(uint32_t address, void *vcontext);
#define NUM_MEM_AREAS 10
#define M68K_OPT_BROKEN_READ_MODIFY 1
#define INT_PENDING_SR_CHANGE 254
#define INT_PENDING_NONE 255
#define M68K_STATUS_TRACE 0x80
#define m68k_invalidate_code_range(context, start, end)
#define m68k_options_free free
#define m68k_handle_code_write(address, context)
#define resume_68k(context) m68k_execute(context, context->target_cycle)
#define m68k_add_watchpoint(context, address, size)
#define m68k_remove_watchpoint(context, address, size)

struct m68k_options {
	cpu_options gen;
	FILE* address_log;
};

struct m68k_context {
	m68k_options *opts;
	void *system;
	void *reset_handler;
	void *int_ack_handler;
	sync_fun *sync_components;
	uint16_t *mem_pointers[12];
	void *read16_data[256];
	void *read8_data[256];
	void *write16_data[256];
	void *write8_data[256];
	interp_read_16 read16[256];
	interp_read_8 read8[256];
	interp_write_16 write16[256];
	interp_write_8 write8[256];
	uint32_t dregs[8];
	uint32_t aregs[8];
	uint32_t wp_hit_address;
	uint32_t target_cycle;
	uint32_t sync_cycle;
	uint32_t scratch2;
	uint32_t scratch1;
	uint32_t pc;
	uint32_t other_sp;
	uint32_t int_cycle;
	uint32_t cycles;
	uint16_t wp_old_value;
	uint16_t wp_hit_value;
	uint16_t prefetch;
	uint8_t zflag;
	uint8_t xflag;
	uint8_t wp_hit;
	uint8_t vflag;
	uint8_t trace_pending;
	uint8_t stopped;
	uint8_t status;
	uint8_t should_return;
	uint8_t nflag;
	uint8_t int_priority;
	uint8_t int_pending_num;
	uint8_t int_pending;
	uint8_t int_num;
	uint8_t int_ack;
	uint8_t cflag;
	uint8_t ccr;
};

void m68k_execute(m68k_context *context, uint32_t target_cycle);
#endif //M68K_H_
