/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Streaming SIMD Extensions (the Pentium III's): the XMM registers
 *          and MXCSR, packed and scalar single-precision arithmetic,
 *          compares, conversions, shuffles, moves and logic, and the new
 *          MMX instructions (PSHUFW, PINSRW, PEXTRW, PMOVMSKB, PMINUB,
 *          PMAXUB, PAVGB/W, PMULHUW, PMINSW, PMAXSW, PSADBW, MOVNTQ,
 *          MASKMOVQ). SDM 1999, vol. 1 ch. 9 and vol. 2 ch. 3.
 *
 *          The arithmetic is softfloat's (IEEE exact, MXCSR's rounding,
 *          flush-to-zero and masks); RCPPS/RSQRTPS are approximations
 *          within the documented 1.5 * 2^-12 relative error (the real
 *          tables are not documented). The recompiler calls these as any
 *          instruction it does not compile.
 */

/* MXCSR (SDM 1999 vol. 2, LDMXCSR): 5-0 flags, 12-7 masks, 14-13 RC, 15 FZ;
   31-16 and 6 reserved, #GP when LDMXCSR or FXRSTOR loads one */
#define MXCSR_UM       (1 << 11)
#define MXCSR_FZ       (1 << 15)
#define MXCSR_RESERVED 0xffff0040

#define XMM(r)         cpu_sse.xmm[r]

enum {
    SSE_ADD = 0,
    SSE_SUB,
    SSE_MUL,
    SSE_DIV,
    SSE_MIN,
    SSE_MAX,
    SSE_SQRT,
    SSE_RCP,
    SSE_RSQRT
};

/* CR0.EM or CR4.OSFXSR clear, or no SSE: #UD; CR0.TS: #NM (SDM 1999 vol.
   2, Table 3-5) */
#define SSE_ENTER()                                                                     \
    do {                                                                                \
        if (!cpu_has_feature(CPU_FEATURE_SSE) || (cr0 & 0x4) || !(cr4 & CR4_OSFXSR)) { \
            cpu_state.pc = cpu_state.oldpc;                                             \
            x86illegal();                                                               \
            return 1;                                                                   \
        }                                                                               \
        if (cr0 & 0x8) {                                                                \
            x86_int(7);                                                                 \
            return 1;                                                                   \
        }                                                                               \
    } while (0)

/* The conversions that use an MMX register take a pending x87 exception
   first (#MF), as an MMX instruction does */
#define SSE_MMX_PENDING()                    \
    do {                                     \
        if (fpu_softfloat) {                 \
            FPU_check_pending_exceptions();  \
        } else if (x87_legacy_pending())     \
            return 1;                        \
    } while (0)

/* ... and an MMX register operand puts the FPU in MMX mode (TOS 0, every
   tag valid), as MMX_ENTER does */
#define SSE_MMX_TRANSITION()                              \
    do {                                                  \
        if ((cpu_state.TOP & 7) || !cpu_state.ismmx)      \
            CPU_BLOCK_END();                              \
        x87_set_mmx();                                    \
    } while (0)

#define SSE_ILLEGAL()                       \
    do {                                    \
        cpu_state.pc = cpu_state.oldpc;     \
        x86illegal();                       \
        return 1;                           \
    } while (0)

#define SSE_FETCH_EA(a32)          \
    do {                           \
        if (a32) {                 \
            fetch_ea_32(fetchdat); \
        } else {                   \
            fetch_ea_16(fetchdat); \
        }                          \
    } while (0)

#define SSE_IMM8(v)              \
    do {                         \
        (v) = getbyte();         \
        if (cpu_state.abrt)      \
            return 1;            \
    } while (0)

/* A 128-bit memory operand must be on a 16-byte boundary but for MOVUPS'
   (#GP(0), also in the stack segment: SDM 1999 vol. 2, Table 3-4 note 2) */
#define SSE_ALIGN16()                                   \
    do {                                                \
        if ((easeg + cpu_state.eaaddr) & 15) {          \
            x86gpf(NULL, 0);                            \
            return 1;                                   \
        }                                               \
    } while (0)

#define SSE_GET128(v, align)                                  \
    do {                                                      \
        if (cpu_mod == 3)                                     \
            (v) = XMM(cpu_rm);                                \
        else {                                                \
            SEG_CHECK_READ(cpu_state.ea_seg);                 \
            if (align)                                        \
                SSE_ALIGN16();                                \
            CHECK_READ_EA(16);                                \
            (v).q[0] = readmemq(easeg, cpu_state.eaaddr);     \
            (v).q[1] = readmemq(easeg, cpu_state.eaaddr + 8); \
            if (cpu_state.abrt)                               \
                return 1;                                     \
        }                                                     \
    } while (0)

#define SSE_GET64(v)                                     \
    do {                                                 \
        SEG_CHECK_READ(cpu_state.ea_seg);                \
        CHECK_READ_EA(8);                                \
        (v) = readmemq(easeg, cpu_state.eaaddr);         \
        if (cpu_state.abrt)                              \
            return 1;                                    \
    } while (0)

#define SSE_GET32(v)                                         \
    do {                                                     \
        if (cpu_mod == 3)                                    \
            (v) = XMM(cpu_rm).l[0];                          \
        else {                                               \
            SEG_CHECK_READ(cpu_state.ea_seg);                \
            CHECK_READ_EA(4);                                \
            (v) = readmeml(easeg, cpu_state.eaaddr);         \
            if (cpu_state.abrt)                              \
                return 1;                                    \
        }                                                    \
    } while (0)

/* A store that crosses a page is translated whole first: a fault on its
   second page leaves the first unwritten */
#define SSE_PROBE_WRITE(n)                                             \
    do {                                                               \
        const uint32_t probe_lo_ = easeg + cpu_state.eaaddr;           \
        const uint32_t probe_hi_ = probe_lo_ + (n) - 1;                \
                                                                       \
        if ((cr0 & 0x80000000) && ((probe_lo_ ^ probe_hi_) & ~0xfff)) { \
            mmutranslatereal(probe_lo_, 1);                            \
            if (!cpu_state.abrt)                                       \
                mmutranslatereal(probe_hi_, 1);                        \
            if (cpu_state.abrt)                                        \
                return 1;                                              \
        }                                                              \
    } while (0)

#define SSE_PUT128(v, align)                                  \
    do {                                                      \
        SEG_CHECK_WRITE(cpu_state.ea_seg);                    \
        if (align)                                            \
            SSE_ALIGN16();                                    \
        CHECK_WRITE_EA(16);                                   \
        SSE_PROBE_WRITE(16);                                  \
        writememq(easeg, cpu_state.eaaddr, (v).q[0]);         \
        writememq(easeg, cpu_state.eaaddr + 8, (v).q[1]);     \
        if (cpu_state.abrt)                                   \
            return 1;                                         \
    } while (0)

#define SSE_PUT64(v)                                     \
    do {                                                 \
        SEG_CHECK_WRITE(cpu_state.ea_seg);               \
        CHECK_WRITE_EA(8);                               \
        SSE_PROBE_WRITE(8);                              \
        writememq(easeg, cpu_state.eaaddr, (v));         \
        if (cpu_state.abrt)                              \
            return 1;                                    \
    } while (0)

#define SSE_OP(nm)                                         \
    static int op##nm##_a16(uint32_t fetchdat)             \
    {                                                      \
        return sse_##nm(fetchdat, 0);                      \
    }                                                      \
    static int op##nm##_a32(uint32_t fetchdat)             \
    {                                                      \
        return sse_##nm(fetchdat, 1);                      \
    }

/* MXCSR as softfloat's status: RC is softfloat's rounding mode as it is,
   the flags are MXCSR's bit for bit, and flush-to-zero acts only while
   underflow is masked (SDM 1999 vol. 2, LDMXCSR). No DAZ on the Pentium
   III. */
static __inline void
sse_status(struct softfloat_status_t *st)
{
    st->softfloat_roundingMode            = (cpu_sse.mxcsr >> 13) & 3;
    st->softfloat_exceptionFlags          = 0;
    st->softfloat_exceptionMasks          = (cpu_sse.mxcsr >> 7) & 0x3f;
    st->softfloat_suppressException       = 0;
    st->softfloat_denormals_are_zeros     = 0;
    st->softfloat_flush_underflow_to_zero = (cpu_sse.mxcsr & MXCSR_FZ) && (cpu_sse.mxcsr & MXCSR_UM);
    st->extF80_roundingPrecision          = 80;
}

/* The flags an instruction raised go into MXCSR; an unmasked one is #XM
   with CR4.OSXMMEXCPT set, #UD without, and the destination is left as it
   was. An unmasked pre-computation exception (invalid, denormal, divide by
   zero) keeps the post-computation ones out (SDM 1999 vol. 1, 9.5). */
static int
sse_raise(int flags)
{
    int unmasked;

    flags &= 0x3f;
    unmasked = flags & ~(cpu_sse.mxcsr >> 7) & 0x3f;
    if (unmasked & 0x07)
        flags &= 0x07;
    cpu_sse.mxcsr |= flags;
    if (unmasked) {
        if (cr4 & CR4_OSXMMEXCPT)
            x86_int(19);
        else {
            cpu_state.pc = cpu_state.oldpc;
            x86illegal();
        }
        return 1;
    }
    return 0;
}

/* Round-to-nearest status for the approximations */
static __inline void
sse_status_near(struct softfloat_status_t *st)
{
    memset(st, 0, sizeof(struct softfloat_status_t));
    st->softfloat_exceptionMasks = 0x3f;
    st->extF80_roundingPrecision = 80;
}

/* RCPSS/RCPPS: no numeric exceptions; a zero or denormal gives infinity,
   an infinity zero, a NaN itself quieted, a result too small for a normal
   zero; 12 fraction bits kept, a relative error under 2^-12 */
static uint32_t
sse_rcp(uint32_t a)
{
    struct softfloat_status_t st;
    const uint32_t            sign = a & 0x80000000;
    const uint32_t            exp  = (a >> 23) & 0xff;
    uint32_t                  r;

    if (exp == 0xff)
        return (a & 0x007fffff) ? (a | 0x00400000) : sign;
    if (!exp)
        return sign | 0x7f800000;
    sse_status_near(&st);
    r = f32_div(0x3f800000, a, &st);
    if (!(r & 0x7f800000))
        return sign;
    return r & ~0x7ff;
}

/* RSQRTSS/RSQRTPS: a negative number (but -0 and -denormal) is the
   indefinite QNaN, a zero or denormal its signed infinity, +infinity 0 */
static uint32_t
sse_rsqrt(uint32_t a)
{
    struct softfloat_status_t st;
    const uint32_t            sign = a & 0x80000000;
    const uint32_t            exp  = (a >> 23) & 0xff;
    uint32_t                  r;

    if ((exp == 0xff) && (a & 0x007fffff))
        return a | 0x00400000;
    if (!exp)
        return sign | 0x7f800000;
    if (sign)
        return 0xffc00000;
    if (exp == 0xff)
        return 0;
    sse_status_near(&st);
    r = f32_div(0x3f800000, f32_sqrt(a, &st), &st);
    return r & ~0x7ff;
}

static uint32_t
sse_fop(int fop, uint32_t a, uint32_t b, struct softfloat_status_t *st)
{
    switch (fop) {
        case SSE_ADD:
            return f32_add(a, b, st);
        case SSE_SUB:
            return f32_sub(a, b, st);
        case SSE_MUL:
            return f32_mul(a, b, st);
        case SSE_DIV:
            return f32_div(a, b, st);
        case SSE_MIN:
            /* The source when either is a NaN or both are zeros */
            return f32_min(a, b, st);
        case SSE_MAX:
            return f32_max(a, b, st);
        case SSE_SQRT:
            return f32_sqrt(b, st);
        case SSE_RCP:
            return sse_rcp(b);
        case SSE_RSQRT:
            return sse_rsqrt(b);
        default:
            break;
    }
    return a;
}

/* xxxPS (packed: four, m128 aligned) and xxxSS (scalar: the low one, m32;
   the rest of the destination stays) */
static int
sse_arith(uint32_t fetchdat, int a32, int fop, int scalar)
{
    struct softfloat_status_t st;
    XMM_REG                   src;
    XMM_REG                   res;
    const int                 n = scalar ? 1 : 4;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    if (scalar)
        SSE_GET32(src.l[0]);
    else
        SSE_GET128(src, 1);

    sse_status(&st);
    res = XMM(cpu_reg);
    for (int i = 0; i < n; i++)
        res.l[i] = sse_fop(fop, XMM(cpu_reg).l[i], src.l[i], &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg) = res;

    if ((fop == SSE_DIV) || (fop == SSE_SQRT))
        CLOCK_CYCLES(scalar ? 18 : 36);
    else
        CLOCK_CYCLES(scalar ? 1 : 2);
    return 0;
}

#define SSE_ARITH(nm, fop, sc)                             \
    static int op##nm##_a16(uint32_t fetchdat)             \
    {                                                      \
        return sse_arith(fetchdat, 0, fop, sc);            \
    }                                                      \
    static int op##nm##_a32(uint32_t fetchdat)             \
    {                                                      \
        return sse_arith(fetchdat, 1, fop, sc);            \
    }

SSE_ARITH(ADDPS, SSE_ADD, 0)
SSE_ARITH(ADDSS, SSE_ADD, 1)
SSE_ARITH(SUBPS, SSE_SUB, 0)
SSE_ARITH(SUBSS, SSE_SUB, 1)
SSE_ARITH(MULPS, SSE_MUL, 0)
SSE_ARITH(MULSS, SSE_MUL, 1)
SSE_ARITH(DIVPS, SSE_DIV, 0)
SSE_ARITH(DIVSS, SSE_DIV, 1)
SSE_ARITH(MINPS, SSE_MIN, 0)
SSE_ARITH(MINSS, SSE_MIN, 1)
SSE_ARITH(MAXPS, SSE_MAX, 0)
SSE_ARITH(MAXSS, SSE_MAX, 1)
SSE_ARITH(SQRTPS, SSE_SQRT, 0)
SSE_ARITH(SQRTSS, SSE_SQRT, 1)
SSE_ARITH(RCPPS, SSE_RCP, 0)
SSE_ARITH(RCPSS, SSE_RCP, 1)
SSE_ARITH(RSQRTPS, SSE_RSQRT, 0)
SSE_ARITH(RSQRTSS, SSE_RSQRT, 1)

/* ANDPS, ANDNPS, ORPS, XORPS */
static int
sse_logic(uint32_t fetchdat, int a32, int kind)
{
    XMM_REG  src;
    XMM_REG *dst;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);
    dst = &XMM(cpu_reg);
    for (int i = 0; i < 2; i++) {
        switch (kind) {
            case 0:
                dst->q[i] &= src.q[i];
                break;
            case 1:
                dst->q[i] = ~dst->q[i] & src.q[i];
                break;
            case 2:
                dst->q[i] |= src.q[i];
                break;
            default:
                dst->q[i] ^= src.q[i];
                break;
        }
    }
    CLOCK_CYCLES(2);
    return 0;
}

#define SSE_LOGIC(nm, kind)                                \
    static int op##nm##_a16(uint32_t fetchdat)             \
    {                                                      \
        return sse_logic(fetchdat, 0, kind);               \
    }                                                      \
    static int op##nm##_a32(uint32_t fetchdat)             \
    {                                                      \
        return sse_logic(fetchdat, 1, kind);               \
    }

SSE_LOGIC(ANDPS, 0)
SSE_LOGIC(ANDNPS, 1)
SSE_LOGIC(ORPS, 2)
SSE_LOGIC(XORPS, 3)

/* CMPPS/CMPSS predicates 0-7: EQ, LT, LE, UNORD, NEQ, NLT, NLE, ORD (the
   immediate's other bits are reserved). LT, LE, NLT and NLE signal invalid
   on a QNaN too, the others on an SNaN only. */
static uint32_t
sse_cmp_one(uint32_t a, uint32_t b, int pred, struct softfloat_status_t *st)
{
    const int quiet = !((pred == 1) || (pred == 2) || (pred == 5) || (pred == 6));
    const int rel   = f32_compare(a, b, quiet, st);
    int       r;

    switch (pred) {
        case 0:
            r = (rel == softfloat_relation_equal);
            break;
        case 1:
            r = (rel == softfloat_relation_less);
            break;
        case 2:
            r = (rel == softfloat_relation_less) || (rel == softfloat_relation_equal);
            break;
        case 3:
            r = (rel == softfloat_relation_unordered);
            break;
        case 4:
            r = (rel != softfloat_relation_equal);
            break;
        case 5:
            r = (rel != softfloat_relation_less);
            break;
        case 6:
            r = (rel != softfloat_relation_less) && (rel != softfloat_relation_equal);
            break;
        default:
            r = (rel != softfloat_relation_unordered);
            break;
    }
    return r ? 0xffffffff : 0x00000000;
}

static int
sse_cmp(uint32_t fetchdat, int a32, int scalar)
{
    struct softfloat_status_t st;
    XMM_REG                   src;
    XMM_REG                   res;
    uint8_t                   imm;
    const int                 n = scalar ? 1 : 4;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    SSE_IMM8(imm);
    if (scalar)
        SSE_GET32(src.l[0]);
    else
        SSE_GET128(src, 1);

    sse_status(&st);
    res = XMM(cpu_reg);
    for (int i = 0; i < n; i++)
        res.l[i] = sse_cmp_one(XMM(cpu_reg).l[i], src.l[i], imm & 7, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(scalar ? 1 : 2);
    return 0;
}

static int
opCMPPS_a16(uint32_t fetchdat)
{
    return sse_cmp(fetchdat, 0, 0);
}
static int
opCMPPS_a32(uint32_t fetchdat)
{
    return sse_cmp(fetchdat, 1, 0);
}
static int
opCMPSS_a16(uint32_t fetchdat)
{
    return sse_cmp(fetchdat, 0, 1);
}
static int
opCMPSS_a32(uint32_t fetchdat)
{
    return sse_cmp(fetchdat, 1, 1);
}

/* COMISS (signals on any NaN) and UCOMISS (on an SNaN): unordered ZF PF CF,
   less CF, equal ZF; OF SF AF cleared */
static int
sse_comis(uint32_t fetchdat, int a32, int quiet)
{
    struct softfloat_status_t st;
    uint32_t                  src;
    int                       rel;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET32(src);

    sse_status(&st);
    rel = f32_compare(XMM(cpu_reg).l[0], src, quiet, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;

    flags_rebuild();
    cpu_state.flags &= ~(Z_FLAG | P_FLAG | C_FLAG | V_FLAG | N_FLAG | A_FLAG);
    switch (rel) {
        case softfloat_relation_unordered:
            cpu_state.flags |= Z_FLAG | P_FLAG | C_FLAG;
            break;
        case softfloat_relation_less:
            cpu_state.flags |= C_FLAG;
            break;
        case softfloat_relation_equal:
            cpu_state.flags |= Z_FLAG;
            break;
        default:
            break;
    }
    CLOCK_CYCLES(1);
    return 0;
}

static int
opCOMISS_a16(uint32_t fetchdat)
{
    return sse_comis(fetchdat, 0, 0);
}
static int
opCOMISS_a32(uint32_t fetchdat)
{
    return sse_comis(fetchdat, 1, 0);
}
static int
opUCOMISS_a16(uint32_t fetchdat)
{
    return sse_comis(fetchdat, 0, 1);
}
static int
opUCOMISS_a32(uint32_t fetchdat)
{
    return sse_comis(fetchdat, 1, 1);
}

/* Moves */

/* MOVUPS xmm, xmm/m128 (0F 10) and MOVAPS (0F 28, aligned) */
static int
sse_mov_load(uint32_t fetchdat, int a32, int align)
{
    XMM_REG src;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, align);
    XMM(cpu_reg) = src;
    CLOCK_CYCLES(1);
    return 0;
}

/* MOVUPS xmm/m128, xmm (0F 11), MOVAPS (0F 29) and MOVNTPS m128 (0F 2B,
   memory only) */
static int
sse_mov_store(uint32_t fetchdat, int a32, int align, int mem_only)
{
    SSE_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3) {
        if (mem_only)
            SSE_ILLEGAL();
        XMM(cpu_rm) = XMM(cpu_reg);
    } else
        SSE_PUT128(XMM(cpu_reg), align);
    CLOCK_CYCLES(1);
    return 0;
}

static int
opMOVUPS_x_xm_a16(uint32_t fetchdat)
{
    return sse_mov_load(fetchdat, 0, 0);
}
static int
opMOVUPS_x_xm_a32(uint32_t fetchdat)
{
    return sse_mov_load(fetchdat, 1, 0);
}
static int
opMOVAPS_x_xm_a16(uint32_t fetchdat)
{
    return sse_mov_load(fetchdat, 0, 1);
}
static int
opMOVAPS_x_xm_a32(uint32_t fetchdat)
{
    return sse_mov_load(fetchdat, 1, 1);
}
static int
opMOVUPS_xm_x_a16(uint32_t fetchdat)
{
    return sse_mov_store(fetchdat, 0, 0, 0);
}
static int
opMOVUPS_xm_x_a32(uint32_t fetchdat)
{
    return sse_mov_store(fetchdat, 1, 0, 0);
}
static int
opMOVAPS_xm_x_a16(uint32_t fetchdat)
{
    return sse_mov_store(fetchdat, 0, 1, 0);
}
static int
opMOVAPS_xm_x_a32(uint32_t fetchdat)
{
    return sse_mov_store(fetchdat, 1, 1, 0);
}
static int
opMOVNTPS_a16(uint32_t fetchdat)
{
    return sse_mov_store(fetchdat, 0, 1, 1);
}
static int
opMOVNTPS_a32(uint32_t fetchdat)
{
    return sse_mov_store(fetchdat, 1, 1, 1);
}

/* MOVSS xmm, xmm/m32 (F3 0F 10): from memory the upper three are cleared,
   between registers only the low one moves */
static int
sse_MOVSS_x_xm(uint32_t fetchdat, int a32)
{
    uint32_t v;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        XMM(cpu_reg).l[0] = XMM(cpu_rm).l[0];
    else {
        SSE_GET32(v);
        XMM(cpu_reg).q[0] = v;
        XMM(cpu_reg).q[1] = 0;
    }
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(MOVSS_x_xm)

/* MOVSS xmm/m32, xmm (F3 0F 11) */
static int
sse_MOVSS_xm_x(uint32_t fetchdat, int a32)
{
    SSE_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        XMM(cpu_rm).l[0] = XMM(cpu_reg).l[0];
    else {
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        CHECK_WRITE_EA(4);
        writememl(easeg, cpu_state.eaaddr, XMM(cpu_reg).l[0]);
        if (cpu_state.abrt)
            return 1;
    }
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(MOVSS_xm_x)

/* 0F 12: MOVLPS xmm, m64, or MOVHLPS xmm, xmm with a register */
static int
sse_MOVLPS_x_m(uint32_t fetchdat, int a32)
{
    uint64_t v;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        XMM(cpu_reg).q[0] = XMM(cpu_rm).q[1];
    else {
        SSE_GET64(v);
        XMM(cpu_reg).q[0] = v;
    }
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(MOVLPS_x_m)

/* 0F 16: MOVHPS xmm, m64, or MOVLHPS xmm, xmm with a register */
static int
sse_MOVHPS_x_m(uint32_t fetchdat, int a32)
{
    uint64_t v;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        XMM(cpu_reg).q[1] = XMM(cpu_rm).q[0];
    else {
        SSE_GET64(v);
        XMM(cpu_reg).q[1] = v;
    }
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(MOVHPS_x_m)

/* 0F 13 MOVLPS m64, xmm and 0F 17 MOVHPS m64, xmm: memory only */
static int
sse_movxps_store(uint32_t fetchdat, int a32, int high)
{
    SSE_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        SSE_ILLEGAL();
    SSE_PUT64(XMM(cpu_reg).q[high]);
    CLOCK_CYCLES(1);
    return 0;
}

static int
opMOVLPS_m_x_a16(uint32_t fetchdat)
{
    return sse_movxps_store(fetchdat, 0, 0);
}
static int
opMOVLPS_m_x_a32(uint32_t fetchdat)
{
    return sse_movxps_store(fetchdat, 1, 0);
}
static int
opMOVHPS_m_x_a16(uint32_t fetchdat)
{
    return sse_movxps_store(fetchdat, 0, 1);
}
static int
opMOVHPS_m_x_a32(uint32_t fetchdat)
{
    return sse_movxps_store(fetchdat, 1, 1);
}

/* MOVMSKPS r32, xmm (0F 50): the four sign bits; a register only */
static int
sse_MOVMSKPS(uint32_t fetchdat, int a32)
{
    uint32_t m = 0;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    for (int i = 0; i < 4; i++)
        m |= (XMM(cpu_rm).l[i] >> 31) << i;
    cpu_state.regs[cpu_reg].l = m;
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(MOVMSKPS)

/* Shuffles and unpacks */

/* UNPCKLPS (0F 14): d0 s0 d1 s1; UNPCKHPS (0F 15): d2 s2 d3 s3 */
static int
sse_unpck(uint32_t fetchdat, int a32, int high)
{
    XMM_REG src;
    XMM_REG res;
    const int o = high ? 2 : 0;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);
    res.l[0] = XMM(cpu_reg).l[o];
    res.l[1] = src.l[o];
    res.l[2] = XMM(cpu_reg).l[o + 1];
    res.l[3] = src.l[o + 1];
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(2);
    return 0;
}

static int
opUNPCKLPS_a16(uint32_t fetchdat)
{
    return sse_unpck(fetchdat, 0, 0);
}
static int
opUNPCKLPS_a32(uint32_t fetchdat)
{
    return sse_unpck(fetchdat, 1, 0);
}
static int
opUNPCKHPS_a16(uint32_t fetchdat)
{
    return sse_unpck(fetchdat, 0, 1);
}
static int
opUNPCKHPS_a32(uint32_t fetchdat)
{
    return sse_unpck(fetchdat, 1, 1);
}

/* SHUFPS (0F C6): the low two from the destination, the high two from the
   source, each picked by two bits of the immediate */
static int
sse_SHUFPS(uint32_t fetchdat, int a32)
{
    XMM_REG src;
    XMM_REG res;
    uint8_t imm;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    SSE_IMM8(imm);
    SSE_GET128(src, 1);
    res.l[0] = XMM(cpu_reg).l[imm & 3];
    res.l[1] = XMM(cpu_reg).l[(imm >> 2) & 3];
    res.l[2] = src.l[(imm >> 4) & 3];
    res.l[3] = src.l[(imm >> 6) & 3];
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(2);
    return 0;
}
SSE_OP(SHUFPS)

/* Conversions */

/* CVTPI2PS xmm, mm/m64 (0F 2A): the low two from two integers, rounded by
   MXCSR; an MMX register source makes the MMX transition, memory does not
   (SDM 1999 vol. 2, CVTPI2PS) */
static int
sse_CVTPI2PS(uint32_t fetchdat, int a32)
{
    struct softfloat_status_t st;
    MMX_REG                   src;
    uint32_t                  r[2];

    SSE_ENTER();
    SSE_MMX_PENDING();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3) {
        SSE_MMX_TRANSITION();
        src = MMX_GETREG(cpu_rm);
    } else
        SSE_GET64(src.q);

    sse_status(&st);
    r[0] = i32_to_f32(src.sl[0], &st);
    r[1] = i32_to_f32(src.sl[1], &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg).l[0] = r[0];
    XMM(cpu_reg).l[1] = r[1];
    CLOCK_CYCLES(2);
    return 0;
}
SSE_OP(CVTPI2PS)

/* CVTPS2PI (0F 2D, MXCSR rounding) and CVTTPS2PI (0F 2C, truncating)
   mm, xmm/m64: out of range or a NaN is 80000000h with invalid */
static int
sse_cvtps2pi(uint32_t fetchdat, int a32, int trunc)
{
    struct softfloat_status_t st;
    uint64_t                  src;
    MMX_REG                  *dst;
    int32_t                   r[2];

    SSE_ENTER();
    SSE_MMX_PENDING();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        src = XMM(cpu_rm).q[0];
    else
        SSE_GET64(src);

    sse_status(&st);
    for (int i = 0; i < 2; i++) {
        const uint32_t v = (uint32_t) (src >> (i << 5));

        r[i] = trunc ? f32_to_i32_r_minMag(v, true, &st) : f32_to_i32(v, st.softfloat_roundingMode, true, &st);
    }
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    SSE_MMX_TRANSITION();
    dst        = MMX_GETREGP(cpu_reg);
    dst->sl[0] = r[0];
    dst->sl[1] = r[1];
    MMX_SETEXP(cpu_reg);
    CLOCK_CYCLES(2);
    return 0;
}

static int
opCVTPS2PI_a16(uint32_t fetchdat)
{
    return sse_cvtps2pi(fetchdat, 0, 0);
}
static int
opCVTPS2PI_a32(uint32_t fetchdat)
{
    return sse_cvtps2pi(fetchdat, 1, 0);
}
static int
opCVTTPS2PI_a16(uint32_t fetchdat)
{
    return sse_cvtps2pi(fetchdat, 0, 1);
}
static int
opCVTTPS2PI_a32(uint32_t fetchdat)
{
    return sse_cvtps2pi(fetchdat, 1, 1);
}

/* CVTSI2SS xmm, r/m32 (F3 0F 2A) */
static int
sse_CVTSI2SS(uint32_t fetchdat, int a32)
{
    struct softfloat_status_t st;
    uint32_t                  src;
    uint32_t                  r;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        src = cpu_state.regs[cpu_rm].l;
    else {
        SEG_CHECK_READ(cpu_state.ea_seg);
        CHECK_READ_EA(4);
        src = readmeml(easeg, cpu_state.eaaddr);
        if (cpu_state.abrt)
            return 1;
    }

    sse_status(&st);
    r = i32_to_f32((int32_t) src, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg).l[0] = r;
    CLOCK_CYCLES(2);
    return 0;
}
SSE_OP(CVTSI2SS)

/* CVTSS2SI (F3 0F 2D) and CVTTSS2SI (F3 0F 2C) r32, xmm/m32 */
static int
sse_cvtss2si(uint32_t fetchdat, int a32, int trunc)
{
    struct softfloat_status_t st;
    uint32_t                  src;
    int32_t                   r;

    SSE_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET32(src);

    sse_status(&st);
    r = trunc ? f32_to_i32_r_minMag(src, true, &st) : f32_to_i32(src, st.softfloat_roundingMode, true, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    cpu_state.regs[cpu_reg].l = (uint32_t) r;
    CLOCK_CYCLES(2);
    return 0;
}

static int
opCVTSS2SI_a16(uint32_t fetchdat)
{
    return sse_cvtss2si(fetchdat, 0, 0);
}
static int
opCVTSS2SI_a32(uint32_t fetchdat)
{
    return sse_cvtss2si(fetchdat, 1, 0);
}
static int
opCVTTSS2SI_a16(uint32_t fetchdat)
{
    return sse_cvtss2si(fetchdat, 0, 1);
}
static int
opCVTTSS2SI_a32(uint32_t fetchdat)
{
    return sse_cvtss2si(fetchdat, 1, 1);
}

/* The new MMX instructions: MMX's rules (CR0.EM #UD, CR0.TS #NM, pending
   x87 exceptions, the MMX transition), not SSE's -- CR4.OSFXSR does not
   matter (SDM 1999 vol. 2, PAVGB, MOVNTQ) */

#define SSE_MMX_ENTER()                         \
    do {                                        \
        if (!cpu_has_feature(CPU_FEATURE_SSE))  \
            SSE_ILLEGAL();                      \
        MMX_ENTER();                            \
    } while (0)

/* The packed ones of the shape "mm, mm/m64" */
static int
sse_mmx_op(uint32_t fetchdat, int a32, int kind)
{
    MMX_REG  src;
    MMX_REG *dst;
    uint32_t sum = 0;

    SSE_MMX_ENTER();
    SSE_FETCH_EA(a32);
    dst = MMX_GETREGP(cpu_reg);
    MMX_GETSRC();

    switch (kind) {
        case 0: /* PMINUB */
            for (int i = 0; i < 8; i++)
                dst->b[i] = (src.b[i] < dst->b[i]) ? src.b[i] : dst->b[i];
            break;
        case 1: /* PMAXUB */
            for (int i = 0; i < 8; i++)
                dst->b[i] = (src.b[i] > dst->b[i]) ? src.b[i] : dst->b[i];
            break;
        case 2: /* PAVGB */
            for (int i = 0; i < 8; i++)
                dst->b[i] = (uint8_t) ((dst->b[i] + src.b[i] + 1) >> 1);
            break;
        case 3: /* PAVGW */
            for (int i = 0; i < 4; i++)
                dst->w[i] = (uint16_t) ((dst->w[i] + src.w[i] + 1) >> 1);
            break;
        case 4: /* PMULHUW */
            for (int i = 0; i < 4; i++)
                dst->w[i] = (uint16_t) (((uint32_t) dst->w[i] * (uint32_t) src.w[i]) >> 16);
            break;
        case 5: /* PMINSW */
            for (int i = 0; i < 4; i++)
                dst->sw[i] = (src.sw[i] < dst->sw[i]) ? src.sw[i] : dst->sw[i];
            break;
        case 6: /* PMAXSW */
            for (int i = 0; i < 4; i++)
                dst->sw[i] = (src.sw[i] > dst->sw[i]) ? src.sw[i] : dst->sw[i];
            break;
        default: /* PSADBW: the sum of the eight absolute differences in the low word */
            for (int i = 0; i < 8; i++)
                sum += (dst->b[i] > src.b[i]) ? (dst->b[i] - src.b[i]) : (src.b[i] - dst->b[i]);
            dst->q = sum;
            break;
    }
    MMX_SETEXP(cpu_reg);
    CLOCK_CYCLES(1);
    return 0;
}

#define SSE_MMX_OP(nm, kind)                               \
    static int op##nm##_a16(uint32_t fetchdat)             \
    {                                                      \
        return sse_mmx_op(fetchdat, 0, kind);              \
    }                                                      \
    static int op##nm##_a32(uint32_t fetchdat)             \
    {                                                      \
        return sse_mmx_op(fetchdat, 1, kind);              \
    }

SSE_MMX_OP(PMINUB, 0)
SSE_MMX_OP(PMAXUB, 1)
SSE_MMX_OP(PAVGB, 2)
SSE_MMX_OP(PAVGW, 3)
SSE_MMX_OP(PMULHUW, 4)
SSE_MMX_OP(PMINSW, 5)
SSE_MMX_OP(PMAXSW, 6)
SSE_MMX_OP(PSADBW, 7)

/* PSHUFW mm, mm/m64, imm8 (0F 70) */
static int
sse_PSHUFW(uint32_t fetchdat, int a32)
{
    MMX_REG  src;
    MMX_REG *dst;
    uint8_t  imm;

    SSE_MMX_ENTER();
    SSE_FETCH_EA(a32);
    SSE_IMM8(imm);
    dst = MMX_GETREGP(cpu_reg);
    MMX_GETSRC();
    for (int i = 0; i < 4; i++)
        dst->w[i] = src.w[(imm >> (i << 1)) & 3];
    MMX_SETEXP(cpu_reg);
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(PSHUFW)

/* PINSRW mm, r32/m16, imm8 (0F C4) */
static int
sse_PINSRW(uint32_t fetchdat, int a32)
{
    MMX_REG *dst;
    uint16_t v;
    uint8_t  imm;

    SSE_MMX_ENTER();
    SSE_FETCH_EA(a32);
    SSE_IMM8(imm);
    if (cpu_mod == 3)
        v = cpu_state.regs[cpu_rm].w;
    else {
        SEG_CHECK_READ(cpu_state.ea_seg);
        CHECK_READ_EA(2);
        v = readmemw(easeg, cpu_state.eaaddr);
        if (cpu_state.abrt)
            return 1;
    }
    dst            = MMX_GETREGP(cpu_reg);
    dst->w[imm & 3] = v;
    MMX_SETEXP(cpu_reg);
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(PINSRW)

/* PEXTRW r32, mm, imm8 (0F C5): a register only, the word zero-extended */
static int
sse_PEXTRW(uint32_t fetchdat, int a32)
{
    uint8_t imm;

    SSE_MMX_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    SSE_IMM8(imm);
    cpu_state.regs[cpu_reg].l = MMX_GETREGP(cpu_rm)->w[imm & 3];
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(PEXTRW)

/* PMOVMSKB r32, mm (0F D7): the eight sign bits; a register only */
static int
sse_PMOVMSKB(uint32_t fetchdat, int a32)
{
    uint32_t m = 0;

    SSE_MMX_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    for (int i = 0; i < 8; i++)
        m |= (uint32_t) (MMX_GETREGP(cpu_rm)->b[i] >> 7) << i;
    cpu_state.regs[cpu_reg].l = m;
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(PMOVMSKB)

/* MOVNTQ m64, mm (0F E7): memory only */
static int
sse_MOVNTQ(uint32_t fetchdat, int a32)
{
    SSE_MMX_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        SSE_ILLEGAL();
    SSE_PUT64(MMX_GETREGP(cpu_reg)->q);
    CLOCK_CYCLES(1);
    return 0;
}
SSE_OP(MOVNTQ)

/* MASKMOVQ mm1, mm2 (0F F7): the bytes of mm1 whose byte in mm2 has its
   top bit set go to DS:(E)DI (a segment prefix applies); registers only */
static int
sse_MASKMOVQ(uint32_t fetchdat, int a32)
{
    MMX_REG  data;
    MMX_REG  mask;
    uint32_t addr;
    int      lo = -1;
    int      hi = -1;

    SSE_MMX_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    data = MMX_GETREG(cpu_reg);
    mask = MMX_GETREG(cpu_rm);
    addr = a32 ? EDI : DI;

    for (int i = 0; i < 8; i++) {
        if (mask.b[i] & 0x80) {
            if (lo < 0)
                lo = i;
            hi = i;
        }
    }
    if (lo >= 0) {
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        CHECK_WRITE_COMMON(cpu_state.ea_seg, addr + lo, addr + hi);
        for (int i = lo; i <= hi; i++) {
            if (mask.b[i] & 0x80) {
                writememb(cpu_state.ea_seg->base, (a32 ? (addr + i) : ((addr + i) & 0xffff)), data.b[i]);
                if (cpu_state.abrt)
                    return 1;
            }
        }
    }
    CLOCK_CYCLES(2);
    return 0;
}
SSE_OP(MASKMOVQ)

/* 0F AE on the Pentium III, beside FXSAVE (/0) and FXRSTOR (/1): LDMXCSR
   m32 (/2), STMXCSR m32 (/3), SFENCE (/7, a register form); the rest is
   #UD. Called by FXSAVE/FXRSTOR's handler once it fetched the ModR/M; -1
   for FXSAVE and FXRSTOR, which it goes on with. */
static int sse2_0fae(void);

static int
sse_0fae(void)
{
    uint32_t v;
    /* Beige: the Pentium 4's LFENCE, MFENCE and CLFLUSH (x86_ops_sse2.h) */
    const int sse2 = sse2_0fae();

    if (sse2 >= 0)
        return sse2;

    if (cpu_mod == 3) {
        if (cpu_reg == 7) { /* SFENCE: the stores are in order already */
            CLOCK_CYCLES(1);
            return 0;
        }
        SSE_ILLEGAL();
    }

    switch (cpu_reg) {
        case 0:
        case 1:
            return -1;

        case 2: /* LDMXCSR */
            SSE_ENTER();
            SEG_CHECK_READ(cpu_state.ea_seg);
            CHECK_READ_EA(4);
            v = readmeml(easeg, cpu_state.eaaddr);
            if (cpu_state.abrt)
                return 1;
            if (v & MXCSR_RESERVED) {
                x86gpf(NULL, 0);
                return 1;
            }
            cpu_sse.mxcsr = v;
            CLOCK_CYCLES(2);
            return 0;

        case 3: /* STMXCSR */
            SSE_ENTER();
            SEG_CHECK_WRITE(cpu_state.ea_seg);
            CHECK_WRITE_EA(4);
            writememl(easeg, cpu_state.eaaddr, cpu_sse.mxcsr);
            if (cpu_state.abrt)
                return 1;
            CLOCK_CYCLES(2);
            return 0;

        default:
            SSE_ILLEGAL();
    }
}

/* FXSAVE's and FXRSTOR's SSE state: MXCSR at byte 24, XMM0-7 at 160 (SDM
   1999 vol. 2, FXSAVE), while CR4.OSFXSR is set */
static int
sse_fx_active(void)
{
    return cpu_has_feature(CPU_FEATURE_SSE) && (cr4 & CR4_OSFXSR);
}

static void
sse_fxsave(uint32_t base)
{
    writememl(easeg, base + 24, cpu_sse.mxcsr);
    /* Beige: the Pentium 4's MXCSR_MASK, every bit LDMXCSR takes (no DAZ on
       the Willamette, SDM 2001 vol. 1, 11.6.6); the Pentium III leaves the
       field alone */
    if (cpu_has_feature(CPU_FEATURE_SSE2)) {
        writememl(easeg, base + 28, ~MXCSR_RESERVED & 0xffff);
    }
    for (int i = 0; i < 8; i++) {
        writememq(easeg, base + 160 + (i << 4), XMM(i).q[0]);
        writememq(easeg, base + 168 + (i << 4), XMM(i).q[1]);
    }
}

/* Before anything is restored: a reserved MXCSR bit set in the image is
   #GP(0) */
static int
sse_fxrstor_check(uint32_t base)
{
    const uint32_t v = readmeml(easeg, base + 24);

    if (cpu_state.abrt)
        return 1;
    if (v & MXCSR_RESERVED) {
        x86gpf(NULL, 0);
        return 1;
    }
    return 0;
}

static void
sse_fxrstor(uint32_t base)
{
    cpu_sse.mxcsr = readmeml(easeg, base + 24);
    for (int i = 0; i < 8; i++) {
        XMM(i).q[0] = readmemq(easeg, base + 160 + (i << 4));
        XMM(i).q[1] = readmemq(easeg, base + 168 + (i << 4));
    }
}

/* F3 0F with the Pentium III: the scalar forms (x86_opcodes_0f_f3, NULL on
   every other CPU, which keeps F3 0F as the plain 0F instruction it was) */
static int
opREPE_0F(uint32_t fetchdat)
{
    const int opcode = fetchdat & 0xff;

    if (x86_opcodes_0f_f3 && x86_opcodes_0f_f3[opcode | cpu_state.op32]) {
        fopcode = opcode;
        cpu_state.pc++;

        PREFETCH_PREFIX();

        return x86_opcodes_0f_f3[opcode | cpu_state.op32](fetchdat >> 8);
    }
    return x86_opcodes[0x0f | cpu_state.op32](fetchdat);
}
