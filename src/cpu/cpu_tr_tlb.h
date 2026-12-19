/* The TR6/TR7 TLB test registers of the 386 and 486 class and of the Cyrix
   6x86, 6x86MX and MediaGX (cpu_tr_tlb.c). */
#ifndef EMU_CPU_TR_TLB_H
#define EMU_CPU_TR_TLB_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    TR_TLB_NONE = 0, /* no TR6/TR7 model: the registers only hold what is written */
    TR_TLB_386,      /* TR7: physical address, HT, REP */
    TR_TLB_486,      /* TR7: physical address, PCD, PWT, LRU, PL, REP */
    TR_TLB_GX,       /* MediaGX: the 486 layout without PCD and PWT */
    TR_TLB_6X86,     /* 6x86: main and victim TLBs, VSPM; 3-bit CMD */
    TR_TLB_6X86MX    /* 6x86MX: L1 and L2 TLBs read and written by index */
};

/* Set from the CPU type at cpu_set(). */
extern int tr_tlb_kind;

extern void tr_tlb_reset(void);
/* A write to TR6: runs its command, reading and updating TR6 and TR7. */
extern void tr_tlb_command(uint32_t *tr6, uint32_t *tr7);
extern void tr_tlb_flush(int pge);
extern void tr_tlb_invlpg(uint32_t addr);

#ifdef __cplusplus
}
#endif

#endif
