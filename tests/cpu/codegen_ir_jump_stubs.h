/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CODEGEN_IR_JUMP_STUBS_H
#define CODEGEN_IR_JUMP_STUBS_H

#define JUMP_SITES_MAX 64

typedef struct jump_site_t {
    int dest;      /* the uop the jump goes to, -1 when never filled in */
    int times_set; /* how often it was filled in: 1 is right */
} jump_site_t;

#ifdef __cplusplus
extern "C" {
#endif
void jump_test_compile(const int *dest, int nr, jump_site_t *sites);
#ifdef __cplusplus
}
#endif

#endif /*CODEGEN_IR_JUMP_STUBS_H*/
