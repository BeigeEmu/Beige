/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          nv10_xf_test.c's side under test: the engine
 *          (nv10_xf.c) and its arithmetic helpers, reached by name.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include "../../src/video/nv/nv4/subsystems/nv10_xf.c"

uint32_t new_x_mul(uint32_t a, uint32_t b) { return x_mul(a, b); }
uint32_t new_xf_sum(const uint32_t *v, int n) { return xf_sum(v, n); }
uint32_t new_x_dp4(const uint32_t *a, const uint32_t *b) { return x_dp4(a, b); }
uint32_t new_x_dp3(const uint32_t *a, const uint32_t *b) { return x_dp3(a, b); }
uint32_t new_lt_mul(uint32_t a, uint32_t b, int sat) { return lt_mul_x(a, b, sat); }
uint32_t new_lt_add3(const uint32_t *v) { return lt_add3(v); }
uint32_t new_lts_add(uint32_t a, uint32_t b) { return lts_add(a, b); }
uint32_t new_lt_dp(const uint32_t *a, const uint32_t *b) { return lt_dp(a, b); }
void new_x_vnorm(uint32_t *d, const uint32_t *a) { x_vnorm(d, a); }
