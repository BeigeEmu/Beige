/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Streaming SIMD Extensions 2 (the Pentium 4's): packed and scalar
 *          double-precision arithmetic, compares and conversions, the
 *          128-bit integer forms of the MMX and SSE integer instructions,
 *          the 128-bit shuffles and byte shifts, the new moves (MOVSD,
 *          MOVQ, MOVD, MOVQ2DQ, MOVDQ2Q, MOVNTI, MASKMOVDQU), PADDQ/PSUBQ/
 *          PMULUDQ on the MMX registers, CLFLUSH, LFENCE and MFENCE. SDM
 *          2001, vol. 1 ch. 11 and vol. 2 ch. 3.
 *
 *          As x86_ops_sse.h: softfloat's arithmetic with MXCSR's rounding,
 *          flags and masks (flush-to-zero while underflow is masked; no
 *          DAZ on the Willamette), #XM or #UD by CR4.OSXMMEXCPT. The 66 0F
 *          forms are x86_opcodes_0f_66, the F2 0F ones x86_opcodes_0f_f2
 *          (both NULL but on the Pentium 4); the recompiler calls them all
 *          with the ModR/M decoded.
 *
 *          Mandatory prefixes, as the Pentium 4 decodes them (the SDM calls
 *          any other mix reserved; checked on the host): F2 or F3 wins over
 *          66 in either order, the last of F2/F3 wins, and 66 applies
 *          wherever it stands among the prefixes. A REP prefix whose
 *          opcode has no F2/F3 form is ignored, as on the Pentium III: the
 *          instruction is then the 66 form with a 66, else the plain one.
 */

/* SSE2 present, CR0.EM clear, CR4.OSFXSR set: else #UD; CR0.TS: #NM */
#define SSE2_ENTER()                                                                     \
    do {                                                                                 \
        if (!cpu_has_feature(CPU_FEATURE_SSE2) || (cr0 & 0x4) || !(cr4 & CR4_OSFXSR)) { \
            cpu_state.pc = cpu_state.oldpc;                                              \
            x86illegal();                                                                \
            return 1;                                                                    \
        }                                                                                \
        if (cr0 & 0x8) {                                                                 \
            x86_int(7);                                                                  \
            return 1;                                                                    \
        }                                                                                \
    } while (0)

/* The MMX-register forms (PADDQ, PSUBQ, PMULUDQ mm): MMX's rules */
#define SSE2_MMX_ENTER()                        \
    do {                                        \
        if (!cpu_has_feature(CPU_FEATURE_SSE2)) \
            SSE_ILLEGAL();                      \
        MMX_ENTER();                            \
    } while (0)

#define SSE2_REQUIRE()                          \
    do {                                        \
        if (!cpu_has_feature(CPU_FEATURE_SSE2)) \
            SSE_ILLEGAL();                      \
    } while (0)

/* xmm/m64: the low quadword of a register, else 64 bits of memory */
#define SSE2_GET64X(v)                    \
    do {                                  \
        if (cpu_mod == 3)                 \
            (v) = XMM(cpu_rm).q[0];       \
        else                              \
            SSE_GET64(v);                 \
    } while (0)

/* r/m32 */
#define SSE2_GETRM32(v)                                  \
    do {                                                 \
        if (cpu_mod == 3)                                \
            (v) = cpu_state.regs[cpu_rm].l;              \
        else {                                           \
            SEG_CHECK_READ(cpu_state.ea_seg);            \
            CHECK_READ_EA(4);                            \
            (v) = readmeml(easeg, cpu_state.eaaddr);     \
            if (cpu_state.abrt)                          \
                return 1;                                \
        }                                                \
    } while (0)

#define SSE2_OP(nm)                                        \
    static int op##nm##_a16(uint32_t fetchdat)             \
    {                                                      \
        return sse2_##nm(fetchdat, 0);                     \
    }                                                      \
    static int op##nm##_a32(uint32_t fetchdat)             \
    {                                                      \
        return sse2_##nm(fetchdat, 1);                     \
    }

#define SSE2_OPK(nm, fn, k)                                \
    static int op##nm##_a16(uint32_t fetchdat)             \
    {                                                      \
        return fn(fetchdat, 0, k);                         \
    }                                                      \
    static int op##nm##_a32(uint32_t fetchdat)             \
    {                                                      \
        return fn(fetchdat, 1, k);                         \
    }

#define SSE2_OPKK(nm, fn, k1, k2)                          \
    static int op##nm##_a16(uint32_t fetchdat)             \
    {                                                      \
        return fn(fetchdat, 0, k1, k2);                    \
    }                                                      \
    static int op##nm##_a32(uint32_t fetchdat)             \
    {                                                      \
        return fn(fetchdat, 1, k1, k2);                    \
    }

/* ---------------------------------------------------------------- double precision */

static uint64_t
sse2_fop(int fop, uint64_t a, uint64_t b, struct softfloat_status_t *st)
{
    switch (fop) {
        case SSE_ADD:
            return f64_add(a, b, st);
        case SSE_SUB:
            return f64_sub(a, b, st);
        case SSE_MUL:
            return f64_mul(a, b, st);
        case SSE_DIV:
            return f64_div(a, b, st);
        case SSE_MIN:
            /* The source when either is a NaN or both are zeros */
            return f64_min(a, b, st);
        case SSE_MAX:
            return f64_max(a, b, st);
        case SSE_SQRT:
            return f64_sqrt(b, st);
        default:
            break;
    }
    return a;
}

/* xxxPD (packed: two, m128 aligned) and xxxSD (scalar: the low one, m64;
   the high quadword of the destination stays) */
static int
sse2_arith(uint32_t fetchdat, int a32, int fop, int scalar)
{
    struct softfloat_status_t st;
    XMM_REG                   src;
    XMM_REG                   res;
    const int                 n = scalar ? 1 : 2;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (scalar)
        SSE2_GET64X(src.q[0]);
    else
        SSE_GET128(src, 1);

    sse_status(&st);
    res = XMM(cpu_reg);
    for (int i = 0; i < n; i++)
        res.q[i] = sse2_fop(fop, XMM(cpu_reg).q[i], src.q[i], &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg) = res;

    if ((fop == SSE_DIV) || (fop == SSE_SQRT))
        CLOCK_CYCLES(scalar ? 35 : 70);
    else
        CLOCK_CYCLES(scalar ? 2 : 4);
    return 0;
}

SSE2_OPKK(ADDPD, sse2_arith, SSE_ADD, 0)
SSE2_OPKK(ADDSD, sse2_arith, SSE_ADD, 1)
SSE2_OPKK(SUBPD, sse2_arith, SSE_SUB, 0)
SSE2_OPKK(SUBSD, sse2_arith, SSE_SUB, 1)
SSE2_OPKK(MULPD, sse2_arith, SSE_MUL, 0)
SSE2_OPKK(MULSD, sse2_arith, SSE_MUL, 1)
SSE2_OPKK(DIVPD, sse2_arith, SSE_DIV, 0)
SSE2_OPKK(DIVSD, sse2_arith, SSE_DIV, 1)
SSE2_OPKK(MINPD, sse2_arith, SSE_MIN, 0)
SSE2_OPKK(MINSD, sse2_arith, SSE_MIN, 1)
SSE2_OPKK(MAXPD, sse2_arith, SSE_MAX, 0)
SSE2_OPKK(MAXSD, sse2_arith, SSE_MAX, 1)
SSE2_OPKK(SQRTPD, sse2_arith, SSE_SQRT, 0)
SSE2_OPKK(SQRTSD, sse2_arith, SSE_SQRT, 1)

/* CMPPD/CMPSD: the predicates of CMPPS (sse_cmp_one), on doubles */
static uint64_t
sse2_cmp_one(uint64_t a, uint64_t b, int pred, struct softfloat_status_t *st)
{
    const int quiet = !((pred == 1) || (pred == 2) || (pred == 5) || (pred == 6));
    const int rel   = f64_compare(a, b, quiet, st);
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
    return r ? 0xffffffffffffffffULL : 0;
}

static int
sse2_cmp(uint32_t fetchdat, int a32, int scalar)
{
    struct softfloat_status_t st;
    XMM_REG                   src;
    XMM_REG                   res;
    uint8_t                   imm;
    const int                 n = scalar ? 1 : 2;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_IMM8(imm);
    if (scalar)
        SSE2_GET64X(src.q[0]);
    else
        SSE_GET128(src, 1);

    sse_status(&st);
    res = XMM(cpu_reg);
    for (int i = 0; i < n; i++)
        res.q[i] = sse2_cmp_one(XMM(cpu_reg).q[i], src.q[i], imm & 7, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(scalar ? 2 : 4);
    return 0;
}

SSE2_OPK(CMPPD, sse2_cmp, 0)
SSE2_OPK(CMPSD, sse2_cmp, 1)

/* COMISD (signals on any NaN) and UCOMISD (on an SNaN): the flags of
   COMISS */
static int
sse2_comis(uint32_t fetchdat, int a32, int quiet)
{
    struct softfloat_status_t st;
    uint64_t                  src;
    int                       rel;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE2_GET64X(src);

    sse_status(&st);
    rel = f64_compare(XMM(cpu_reg).q[0], src, quiet, &st);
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
    CLOCK_CYCLES(2);
    return 0;
}

SSE2_OPK(COMISD, sse2_comis, 0)
SSE2_OPK(UCOMISD, sse2_comis, 1)

/* UNPCKLPD (66 0F 14): d0 s0; UNPCKHPD (66 0F 15): d1 s1 */
static int
sse2_unpckpd(uint32_t fetchdat, int a32, int high)
{
    XMM_REG src;
    XMM_REG res;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);
    res.q[0]     = XMM(cpu_reg).q[high];
    res.q[1]     = src.q[high];
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(2);
    return 0;
}

SSE2_OPK(UNPCKLPD, sse2_unpckpd, 0)
SSE2_OPK(UNPCKHPD, sse2_unpckpd, 1)

/* SHUFPD (66 0F C6): the low one from the destination, the high one from
   the source, each picked by an immediate bit */
static int
sse2_SHUFPD(uint32_t fetchdat, int a32)
{
    XMM_REG src;
    XMM_REG res;
    uint8_t imm;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_IMM8(imm);
    SSE_GET128(src, 1);
    res.q[0]     = XMM(cpu_reg).q[imm & 1];
    res.q[1]     = src.q[(imm >> 1) & 1];
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(2);
    return 0;
}
SSE2_OP(SHUFPD)

/* MOVMSKPD r32, xmm (66 0F 50): the two sign bits; a register only */
static int
sse2_MOVMSKPD(uint32_t fetchdat, int a32)
{
    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    cpu_state.regs[cpu_reg].l = (uint32_t) ((XMM(cpu_rm).q[0] >> 63) | ((XMM(cpu_rm).q[1] >> 63) << 1));
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(MOVMSKPD)

/* ---------------------------------------------------------------- moves */

/* MOVLPD xmm, m64 (66 0F 12) and MOVHPD xmm, m64 (66 0F 16): memory only
   (the register forms are MOVHLPS/MOVLHPS without the 66) */
static int
sse2_movxpd_load(uint32_t fetchdat, int a32, int high)
{
    uint64_t v;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        SSE_ILLEGAL();
    SSE_GET64(v);
    XMM(cpu_reg).q[high] = v;
    CLOCK_CYCLES(1);
    return 0;
}

SSE2_OPK(MOVLPD_x_m, sse2_movxpd_load, 0)
SSE2_OPK(MOVHPD_x_m, sse2_movxpd_load, 1)

/* MOVSD xmm, xmm/m64 (F2 0F 10): from memory the high quadword is cleared,
   between registers only the low one moves */
static int
sse2_MOVSD_x_xm(uint32_t fetchdat, int a32)
{
    uint64_t v;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        XMM(cpu_reg).q[0] = XMM(cpu_rm).q[0];
    else {
        SSE_GET64(v);
        XMM(cpu_reg).q[0] = v;
        XMM(cpu_reg).q[1] = 0;
    }
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(MOVSD_x_xm)

/* MOVSD xmm/m64, xmm (F2 0F 11) */
static int
sse2_MOVSD_xm_x(uint32_t fetchdat, int a32)
{
    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        XMM(cpu_rm).q[0] = XMM(cpu_reg).q[0];
    else
        SSE_PUT64(XMM(cpu_reg).q[0]);
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(MOVSD_xm_x)

/* MOVQ xmm, xmm/m64 (F3 0F 7E): the high quadword cleared either way */
static int
sse2_MOVQ_x_xm(uint32_t fetchdat, int a32)
{
    uint64_t v;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE2_GET64X(v);
    XMM(cpu_reg).q[0] = v;
    XMM(cpu_reg).q[1] = 0;
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(MOVQ_x_xm)

/* MOVQ xmm/m64, xmm (66 0F D6): a register destination's high quadword is
   cleared */
static int
sse2_MOVQ_xm_x(uint32_t fetchdat, int a32)
{
    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3) {
        XMM(cpu_rm).q[0] = XMM(cpu_reg).q[0];
        XMM(cpu_rm).q[1] = 0;
    } else
        SSE_PUT64(XMM(cpu_reg).q[0]);
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(MOVQ_xm_x)

/* MOVD xmm, r/m32 (66 0F 6E): zero-extended to 128 bits */
static int
sse2_MOVD_x_rm(uint32_t fetchdat, int a32)
{
    uint32_t v;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE2_GETRM32(v);
    XMM(cpu_reg).q[0] = v;
    XMM(cpu_reg).q[1] = 0;
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(MOVD_x_rm)

/* MOVD r/m32, xmm (66 0F 7E) */
static int
sse2_MOVD_rm_x(uint32_t fetchdat, int a32)
{
    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        cpu_state.regs[cpu_rm].l = XMM(cpu_reg).l[0];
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
SSE2_OP(MOVD_rm_x)

/* MOVQ2DQ xmm, mm (F3 0F D6) and MOVDQ2Q mm, xmm (F2 0F D6): registers
   only; a pending x87 exception first, then the MMX transition */
static int
sse2_MOVQ2DQ(uint32_t fetchdat, int a32)
{
    SSE2_ENTER();
    SSE_MMX_PENDING();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    SSE_MMX_TRANSITION();
    XMM(cpu_reg).q[0] = MMX_GETREGP(cpu_rm)->q;
    XMM(cpu_reg).q[1] = 0;
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(MOVQ2DQ)

static int
sse2_MOVDQ2Q(uint32_t fetchdat, int a32)
{
    SSE2_ENTER();
    SSE_MMX_PENDING();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    SSE_MMX_TRANSITION();
    MMX_GETREGP(cpu_reg)->q = XMM(cpu_rm).q[0];
    MMX_SETEXP(cpu_reg);
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(MOVDQ2Q)

/* MOVNTI m32, r32 (0F C3): memory only; no SSE state, so none of its
   checks (SDM 2001 vol. 2, MOVNTI) */
static int
sse2_MOVNTI(uint32_t fetchdat, int a32)
{
    SSE2_REQUIRE();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3)
        SSE_ILLEGAL();
    SEG_CHECK_WRITE(cpu_state.ea_seg);
    CHECK_WRITE_EA(4);
    writememl(easeg, cpu_state.eaaddr, cpu_state.regs[cpu_reg].l);
    if (cpu_state.abrt)
        return 1;
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(MOVNTI)

/* MASKMOVDQU xmm1, xmm2 (66 0F F7): MASKMOVQ's sixteen bytes */
static int
sse2_MASKMOVDQU(uint32_t fetchdat, int a32)
{
    XMM_REG  data;
    XMM_REG  mask;
    uint32_t addr;
    int      lo = -1;
    int      hi = -1;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    data = XMM(cpu_reg);
    mask = XMM(cpu_rm);
    addr = a32 ? EDI : DI;

    for (int i = 0; i < 16; i++) {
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
SSE2_OP(MASKMOVDQU)

/* ---------------------------------------------------------------- conversions */

/* CVTPS2PD xmm, xmm/m64 (0F 5A): the low two singles widened */
static int
sse2_CVTPS2PD(uint32_t fetchdat, int a32)
{
    struct softfloat_status_t st;
    uint64_t                  src;
    uint64_t                  r[2];

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE2_GET64X(src);

    sse_status(&st);
    r[0] = f32_to_f64((uint32_t) src, &st);
    r[1] = f32_to_f64((uint32_t) (src >> 32), &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg).q[0] = r[0];
    XMM(cpu_reg).q[1] = r[1];
    CLOCK_CYCLES(2);
    return 0;
}
SSE2_OP(CVTPS2PD)

/* CVTPD2PS xmm, xmm/m128 (66 0F 5A): two singles, the high quadword
   cleared */
static int
sse2_CVTPD2PS(uint32_t fetchdat, int a32)
{
    struct softfloat_status_t st;
    XMM_REG                   src;
    uint32_t                  r[2];

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);

    sse_status(&st);
    r[0] = f64_to_f32(src.q[0], &st);
    r[1] = f64_to_f32(src.q[1], &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg).l[0] = r[0];
    XMM(cpu_reg).l[1] = r[1];
    XMM(cpu_reg).q[1] = 0;
    CLOCK_CYCLES(2);
    return 0;
}
SSE2_OP(CVTPD2PS)

/* CVTSS2SD xmm, xmm/m32 (F3 0F 5A) */
static int
sse2_CVTSS2SD(uint32_t fetchdat, int a32)
{
    struct softfloat_status_t st;
    uint32_t                  src;
    uint64_t                  r;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET32(src);

    sse_status(&st);
    r = f32_to_f64(src, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg).q[0] = r;
    CLOCK_CYCLES(2);
    return 0;
}
SSE2_OP(CVTSS2SD)

/* CVTSD2SS xmm, xmm/m64 (F2 0F 5A): the low single, the rest stays */
static int
sse2_CVTSD2SS(uint32_t fetchdat, int a32)
{
    struct softfloat_status_t st;
    uint64_t                  src;
    uint32_t                  r;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE2_GET64X(src);

    sse_status(&st);
    r = f64_to_f32(src, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg).l[0] = r;
    CLOCK_CYCLES(2);
    return 0;
}
SSE2_OP(CVTSD2SS)

/* CVTDQ2PS xmm, xmm/m128 (0F 5B), rounded by MXCSR */
static int
sse2_CVTDQ2PS(uint32_t fetchdat, int a32)
{
    struct softfloat_status_t st;
    XMM_REG                   src;
    XMM_REG                   res;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);

    sse_status(&st);
    for (int i = 0; i < 4; i++)
        res.l[i] = i32_to_f32(src.sl[i], &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(2);
    return 0;
}
SSE2_OP(CVTDQ2PS)

/* CVTPS2DQ (66 0F 5B, MXCSR rounding) and CVTTPS2DQ (F3 0F 5B, truncating)
   xmm, xmm/m128: out of range or a NaN is 80000000h with invalid */
static int
sse2_cvtps2dq(uint32_t fetchdat, int a32, int trunc)
{
    struct softfloat_status_t st;
    XMM_REG                   src;
    XMM_REG                   res;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);

    sse_status(&st);
    for (int i = 0; i < 4; i++)
        res.sl[i] = trunc ? f32_to_i32_r_minMag(src.l[i], true, &st) : f32_to_i32(src.l[i], st.softfloat_roundingMode, true, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(2);
    return 0;
}

SSE2_OPK(CVTPS2DQ, sse2_cvtps2dq, 0)
SSE2_OPK(CVTTPS2DQ, sse2_cvtps2dq, 1)

/* CVTDQ2PD xmm, xmm/m64 (F3 0F E6): exact */
static int
sse2_CVTDQ2PD(uint32_t fetchdat, int a32)
{
    uint64_t src;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE2_GET64X(src);
    XMM(cpu_reg).q[0] = i32_to_f64((int32_t) (uint32_t) src);
    XMM(cpu_reg).q[1] = i32_to_f64((int32_t) (uint32_t) (src >> 32));
    CLOCK_CYCLES(2);
    return 0;
}
SSE2_OP(CVTDQ2PD)

/* CVTPD2DQ (F2 0F E6) and CVTTPD2DQ (66 0F E6) xmm, xmm/m128: the two
   integers in the low quadword, the high one cleared */
static int
sse2_cvtpd2dq(uint32_t fetchdat, int a32, int trunc)
{
    struct softfloat_status_t st;
    XMM_REG                   src;
    int32_t                   r[2];

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);

    sse_status(&st);
    for (int i = 0; i < 2; i++)
        r[i] = trunc ? f64_to_i32_r_minMag(src.q[i], true, &st) : f64_to_i32(src.q[i], st.softfloat_roundingMode, true, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    XMM(cpu_reg).sl[0] = r[0];
    XMM(cpu_reg).sl[1] = r[1];
    XMM(cpu_reg).q[1]  = 0;
    CLOCK_CYCLES(2);
    return 0;
}

SSE2_OPK(CVTPD2DQ, sse2_cvtpd2dq, 0)
SSE2_OPK(CVTTPD2DQ, sse2_cvtpd2dq, 1)

/* CVTPI2PD xmm, mm/m64 (66 0F 2A): exact; an MMX register source makes the
   MMX transition, memory does not (as CVTPI2PS; the host does the same) */
static int
sse2_CVTPI2PD(uint32_t fetchdat, int a32)
{
    MMX_REG src;

    SSE2_ENTER();
    SSE_MMX_PENDING();
    SSE_FETCH_EA(a32);
    if (cpu_mod == 3) {
        SSE_MMX_TRANSITION();
        src = MMX_GETREG(cpu_rm);
    } else
        SSE_GET64(src.q);
    XMM(cpu_reg).q[0] = i32_to_f64(src.sl[0]);
    XMM(cpu_reg).q[1] = i32_to_f64(src.sl[1]);
    CLOCK_CYCLES(2);
    return 0;
}
SSE2_OP(CVTPI2PD)

/* CVTPD2PI (66 0F 2D, MXCSR rounding) and CVTTPD2PI (66 0F 2C, truncating)
   mm, xmm/m128 */
static int
sse2_cvtpd2pi(uint32_t fetchdat, int a32, int trunc)
{
    struct softfloat_status_t st;
    XMM_REG                   src;
    MMX_REG                  *dst;
    int32_t                   r[2];

    SSE2_ENTER();
    SSE_MMX_PENDING();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);

    sse_status(&st);
    for (int i = 0; i < 2; i++)
        r[i] = trunc ? f64_to_i32_r_minMag(src.q[i], true, &st) : f64_to_i32(src.q[i], st.softfloat_roundingMode, true, &st);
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

SSE2_OPK(CVTPD2PI, sse2_cvtpd2pi, 0)
SSE2_OPK(CVTTPD2PI, sse2_cvtpd2pi, 1)

/* CVTSI2SD xmm, r/m32 (F2 0F 2A): exact */
static int
sse2_CVTSI2SD(uint32_t fetchdat, int a32)
{
    uint32_t src;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE2_GETRM32(src);
    XMM(cpu_reg).q[0] = i32_to_f64((int32_t) src);
    CLOCK_CYCLES(2);
    return 0;
}
SSE2_OP(CVTSI2SD)

/* CVTSD2SI (F2 0F 2D) and CVTTSD2SI (F2 0F 2C) r32, xmm/m64 */
static int
sse2_cvtsd2si(uint32_t fetchdat, int a32, int trunc)
{
    struct softfloat_status_t st;
    uint64_t                  src;
    int32_t                   r;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE2_GET64X(src);

    sse_status(&st);
    r = trunc ? f64_to_i32_r_minMag(src, true, &st) : f64_to_i32(src, st.softfloat_roundingMode, true, &st);
    if (sse_raise(st.softfloat_exceptionFlags))
        return 1;
    cpu_state.regs[cpu_reg].l = (uint32_t) r;
    CLOCK_CYCLES(2);
    return 0;
}

SSE2_OPK(CVTSD2SI, sse2_cvtsd2si, 0)
SSE2_OPK(CVTTSD2SI, sse2_cvtsd2si, 1)

/* ---------------------------------------------------------------- 128-bit integers */

enum {
    SSE2_PUNPCKLBW = 0,
    SSE2_PUNPCKLWD,
    SSE2_PUNPCKLDQ,
    SSE2_PUNPCKLQDQ,
    SSE2_PUNPCKHBW,
    SSE2_PUNPCKHWD,
    SSE2_PUNPCKHDQ,
    SSE2_PUNPCKHQDQ,
    SSE2_PACKSSWB,
    SSE2_PACKUSWB,
    SSE2_PACKSSDW,
    SSE2_PCMPGTB,
    SSE2_PCMPGTW,
    SSE2_PCMPGTD,
    SSE2_PCMPEQB,
    SSE2_PCMPEQW,
    SSE2_PCMPEQD,
    SSE2_PADDB,
    SSE2_PADDW,
    SSE2_PADDD,
    SSE2_PADDQ,
    SSE2_PSUBB,
    SSE2_PSUBW,
    SSE2_PSUBD,
    SSE2_PSUBQ,
    SSE2_PADDSB,
    SSE2_PADDSW,
    SSE2_PADDUSB,
    SSE2_PADDUSW,
    SSE2_PSUBSB,
    SSE2_PSUBSW,
    SSE2_PSUBUSB,
    SSE2_PSUBUSW,
    SSE2_PMULLW,
    SSE2_PMULHW,
    SSE2_PMULHUW,
    SSE2_PMULUDQ,
    SSE2_PMADDWD,
    SSE2_PAVGB,
    SSE2_PAVGW,
    SSE2_PMINUB,
    SSE2_PMAXUB,
    SSE2_PMINSW,
    SSE2_PMAXSW,
    SSE2_PSADBW
};

static void
sse2_int_core(XMM_REG *r, const XMM_REG *d, const XMM_REG *s, int kind)
{
    int32_t  t;
    uint32_t sum;

    switch (kind) {
        case SSE2_PUNPCKLBW:
            for (int i = 0; i < 8; i++) {
                r->b[2 * i]     = d->b[i];
                r->b[2 * i + 1] = s->b[i];
            }
            break;
        case SSE2_PUNPCKLWD:
            for (int i = 0; i < 4; i++) {
                r->w[2 * i]     = d->w[i];
                r->w[2 * i + 1] = s->w[i];
            }
            break;
        case SSE2_PUNPCKLDQ:
            r->l[0] = d->l[0];
            r->l[1] = s->l[0];
            r->l[2] = d->l[1];
            r->l[3] = s->l[1];
            break;
        case SSE2_PUNPCKLQDQ:
            r->q[0] = d->q[0];
            r->q[1] = s->q[0];
            break;
        case SSE2_PUNPCKHBW:
            for (int i = 0; i < 8; i++) {
                r->b[2 * i]     = d->b[i + 8];
                r->b[2 * i + 1] = s->b[i + 8];
            }
            break;
        case SSE2_PUNPCKHWD:
            for (int i = 0; i < 4; i++) {
                r->w[2 * i]     = d->w[i + 4];
                r->w[2 * i + 1] = s->w[i + 4];
            }
            break;
        case SSE2_PUNPCKHDQ:
            r->l[0] = d->l[2];
            r->l[1] = s->l[2];
            r->l[2] = d->l[3];
            r->l[3] = s->l[3];
            break;
        case SSE2_PUNPCKHQDQ:
            r->q[0] = d->q[1];
            r->q[1] = s->q[1];
            break;
        case SSE2_PACKSSWB:
            for (int i = 0; i < 8; i++) {
                r->b[i]     = (uint8_t) SSATB((int16_t) d->w[i]);
                r->b[i + 8] = (uint8_t) SSATB((int16_t) s->w[i]);
            }
            break;
        case SSE2_PACKUSWB:
            for (int i = 0; i < 8; i++) {
                r->b[i]     = (uint8_t) USATB((int16_t) d->w[i]);
                r->b[i + 8] = (uint8_t) USATB((int16_t) s->w[i]);
            }
            break;
        case SSE2_PACKSSDW:
            for (int i = 0; i < 4; i++) {
                r->w[i]     = (uint16_t) SSATW(d->sl[i]);
                r->w[i + 4] = (uint16_t) SSATW(s->sl[i]);
            }
            break;
        case SSE2_PCMPGTB:
            for (int i = 0; i < 16; i++)
                r->b[i] = ((int8_t) d->b[i] > (int8_t) s->b[i]) ? 0xff : 0;
            break;
        case SSE2_PCMPGTW:
            for (int i = 0; i < 8; i++)
                r->w[i] = ((int16_t) d->w[i] > (int16_t) s->w[i]) ? 0xffff : 0;
            break;
        case SSE2_PCMPGTD:
            for (int i = 0; i < 4; i++)
                r->l[i] = (d->sl[i] > s->sl[i]) ? 0xffffffff : 0;
            break;
        case SSE2_PCMPEQB:
            for (int i = 0; i < 16; i++)
                r->b[i] = (d->b[i] == s->b[i]) ? 0xff : 0;
            break;
        case SSE2_PCMPEQW:
            for (int i = 0; i < 8; i++)
                r->w[i] = (d->w[i] == s->w[i]) ? 0xffff : 0;
            break;
        case SSE2_PCMPEQD:
            for (int i = 0; i < 4; i++)
                r->l[i] = (d->l[i] == s->l[i]) ? 0xffffffff : 0;
            break;
        case SSE2_PADDB:
            for (int i = 0; i < 16; i++)
                r->b[i] = d->b[i] + s->b[i];
            break;
        case SSE2_PADDW:
            for (int i = 0; i < 8; i++)
                r->w[i] = d->w[i] + s->w[i];
            break;
        case SSE2_PADDD:
            for (int i = 0; i < 4; i++)
                r->l[i] = d->l[i] + s->l[i];
            break;
        case SSE2_PADDQ:
            for (int i = 0; i < 2; i++)
                r->q[i] = d->q[i] + s->q[i];
            break;
        case SSE2_PSUBB:
            for (int i = 0; i < 16; i++)
                r->b[i] = d->b[i] - s->b[i];
            break;
        case SSE2_PSUBW:
            for (int i = 0; i < 8; i++)
                r->w[i] = d->w[i] - s->w[i];
            break;
        case SSE2_PSUBD:
            for (int i = 0; i < 4; i++)
                r->l[i] = d->l[i] - s->l[i];
            break;
        case SSE2_PSUBQ:
            for (int i = 0; i < 2; i++)
                r->q[i] = d->q[i] - s->q[i];
            break;
        case SSE2_PADDSB:
            for (int i = 0; i < 16; i++)
                r->b[i] = (uint8_t) SSATB((int8_t) d->b[i] + (int8_t) s->b[i]);
            break;
        case SSE2_PADDSW:
            for (int i = 0; i < 8; i++)
                r->w[i] = (uint16_t) SSATW((int16_t) d->w[i] + (int16_t) s->w[i]);
            break;
        case SSE2_PADDUSB:
            for (int i = 0; i < 16; i++)
                r->b[i] = (uint8_t) USATB(d->b[i] + s->b[i]);
            break;
        case SSE2_PADDUSW:
            for (int i = 0; i < 8; i++)
                r->w[i] = (uint16_t) USATW(d->w[i] + s->w[i]);
            break;
        case SSE2_PSUBSB:
            for (int i = 0; i < 16; i++)
                r->b[i] = (uint8_t) SSATB((int8_t) d->b[i] - (int8_t) s->b[i]);
            break;
        case SSE2_PSUBSW:
            for (int i = 0; i < 8; i++)
                r->w[i] = (uint16_t) SSATW((int16_t) d->w[i] - (int16_t) s->w[i]);
            break;
        case SSE2_PSUBUSB:
            for (int i = 0; i < 16; i++)
                r->b[i] = (uint8_t) USATB((int) d->b[i] - (int) s->b[i]);
            break;
        case SSE2_PSUBUSW:
            for (int i = 0; i < 8; i++)
                r->w[i] = (uint16_t) USATW((int) d->w[i] - (int) s->w[i]);
            break;
        case SSE2_PMULLW:
            for (int i = 0; i < 8; i++)
                r->w[i] = (uint16_t) ((int32_t) (int16_t) d->w[i] * (int32_t) (int16_t) s->w[i]);
            break;
        case SSE2_PMULHW:
            for (int i = 0; i < 8; i++)
                r->w[i] = (uint16_t) (((int32_t) (int16_t) d->w[i] * (int32_t) (int16_t) s->w[i]) >> 16);
            break;
        case SSE2_PMULHUW:
            for (int i = 0; i < 8; i++)
                r->w[i] = (uint16_t) (((uint32_t) d->w[i] * (uint32_t) s->w[i]) >> 16);
            break;
        case SSE2_PMULUDQ:
            for (int i = 0; i < 2; i++)
                r->q[i] = (uint64_t) d->l[2 * i] * (uint64_t) s->l[2 * i];
            break;
        case SSE2_PMADDWD:
            for (int i = 0; i < 4; i++) {
                /* 8000h * 8000h twice is 80000000h, as on the hardware */
                t = (int32_t) ((uint32_t) ((int32_t) (int16_t) d->w[2 * i] * (int32_t) (int16_t) s->w[2 * i]) +
                               (uint32_t) ((int32_t) (int16_t) d->w[2 * i + 1] * (int32_t) (int16_t) s->w[2 * i + 1]));
                r->sl[i] = t;
            }
            break;
        case SSE2_PAVGB:
            for (int i = 0; i < 16; i++)
                r->b[i] = (uint8_t) ((d->b[i] + s->b[i] + 1) >> 1);
            break;
        case SSE2_PAVGW:
            for (int i = 0; i < 8; i++)
                r->w[i] = (uint16_t) ((d->w[i] + s->w[i] + 1) >> 1);
            break;
        case SSE2_PMINUB:
            for (int i = 0; i < 16; i++)
                r->b[i] = (s->b[i] < d->b[i]) ? s->b[i] : d->b[i];
            break;
        case SSE2_PMAXUB:
            for (int i = 0; i < 16; i++)
                r->b[i] = (s->b[i] > d->b[i]) ? s->b[i] : d->b[i];
            break;
        case SSE2_PMINSW:
            for (int i = 0; i < 8; i++)
                r->w[i] = ((int16_t) s->w[i] < (int16_t) d->w[i]) ? s->w[i] : d->w[i];
            break;
        case SSE2_PMAXSW:
            for (int i = 0; i < 8; i++)
                r->w[i] = ((int16_t) s->w[i] > (int16_t) d->w[i]) ? s->w[i] : d->w[i];
            break;
        default: /* PSADBW: each half's eight absolute differences summed in its low word */
            for (int h = 0; h < 2; h++) {
                sum = 0;
                for (int i = h * 8; i < (h * 8 + 8); i++)
                    sum += (d->b[i] > s->b[i]) ? (d->b[i] - s->b[i]) : (s->b[i] - d->b[i]);
                r->q[h] = sum;
            }
            break;
    }
}

/* The 128-bit integer instructions of the shape "xmm, xmm/m128" (66 0F,
   the memory operand aligned) */
static int
sse2_int(uint32_t fetchdat, int a32, int kind)
{
    XMM_REG src;
    XMM_REG res;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);
    sse2_int_core(&res, &XMM(cpu_reg), &src, kind);
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(2);
    return 0;
}

SSE2_OPK(PUNPCKLBW_x, sse2_int, SSE2_PUNPCKLBW)
SSE2_OPK(PUNPCKLWD_x, sse2_int, SSE2_PUNPCKLWD)
SSE2_OPK(PUNPCKLDQ_x, sse2_int, SSE2_PUNPCKLDQ)
SSE2_OPK(PUNPCKLQDQ, sse2_int, SSE2_PUNPCKLQDQ)
SSE2_OPK(PUNPCKHBW_x, sse2_int, SSE2_PUNPCKHBW)
SSE2_OPK(PUNPCKHWD_x, sse2_int, SSE2_PUNPCKHWD)
SSE2_OPK(PUNPCKHDQ_x, sse2_int, SSE2_PUNPCKHDQ)
SSE2_OPK(PUNPCKHQDQ, sse2_int, SSE2_PUNPCKHQDQ)
SSE2_OPK(PACKSSWB_x, sse2_int, SSE2_PACKSSWB)
SSE2_OPK(PACKUSWB_x, sse2_int, SSE2_PACKUSWB)
SSE2_OPK(PACKSSDW_x, sse2_int, SSE2_PACKSSDW)
SSE2_OPK(PCMPGTB_x, sse2_int, SSE2_PCMPGTB)
SSE2_OPK(PCMPGTW_x, sse2_int, SSE2_PCMPGTW)
SSE2_OPK(PCMPGTD_x, sse2_int, SSE2_PCMPGTD)
SSE2_OPK(PCMPEQB_x, sse2_int, SSE2_PCMPEQB)
SSE2_OPK(PCMPEQW_x, sse2_int, SSE2_PCMPEQW)
SSE2_OPK(PCMPEQD_x, sse2_int, SSE2_PCMPEQD)
SSE2_OPK(PADDB_x, sse2_int, SSE2_PADDB)
SSE2_OPK(PADDW_x, sse2_int, SSE2_PADDW)
SSE2_OPK(PADDD_x, sse2_int, SSE2_PADDD)
SSE2_OPK(PADDQ_x, sse2_int, SSE2_PADDQ)
SSE2_OPK(PSUBB_x, sse2_int, SSE2_PSUBB)
SSE2_OPK(PSUBW_x, sse2_int, SSE2_PSUBW)
SSE2_OPK(PSUBD_x, sse2_int, SSE2_PSUBD)
SSE2_OPK(PSUBQ_x, sse2_int, SSE2_PSUBQ)
SSE2_OPK(PADDSB_x, sse2_int, SSE2_PADDSB)
SSE2_OPK(PADDSW_x, sse2_int, SSE2_PADDSW)
SSE2_OPK(PADDUSB_x, sse2_int, SSE2_PADDUSB)
SSE2_OPK(PADDUSW_x, sse2_int, SSE2_PADDUSW)
SSE2_OPK(PSUBSB_x, sse2_int, SSE2_PSUBSB)
SSE2_OPK(PSUBSW_x, sse2_int, SSE2_PSUBSW)
SSE2_OPK(PSUBUSB_x, sse2_int, SSE2_PSUBUSB)
SSE2_OPK(PSUBUSW_x, sse2_int, SSE2_PSUBUSW)
SSE2_OPK(PMULLW_x, sse2_int, SSE2_PMULLW)
SSE2_OPK(PMULHW_x, sse2_int, SSE2_PMULHW)
SSE2_OPK(PMULHUW_x, sse2_int, SSE2_PMULHUW)
SSE2_OPK(PMULUDQ_x, sse2_int, SSE2_PMULUDQ)
SSE2_OPK(PMADDWD_x, sse2_int, SSE2_PMADDWD)
SSE2_OPK(PAVGB_x, sse2_int, SSE2_PAVGB)
SSE2_OPK(PAVGW_x, sse2_int, SSE2_PAVGW)
SSE2_OPK(PMINUB_x, sse2_int, SSE2_PMINUB)
SSE2_OPK(PMAXUB_x, sse2_int, SSE2_PMAXUB)
SSE2_OPK(PMINSW_x, sse2_int, SSE2_PMINSW)
SSE2_OPK(PMAXSW_x, sse2_int, SSE2_PMAXSW)
SSE2_OPK(PSADBW_x, sse2_int, SSE2_PSADBW)

/* PADDQ, PSUBQ and PMULUDQ mm, mm/m64 (0F D4, FB, F4): MMX's rules */
static int
sse2_mmx_op(uint32_t fetchdat, int a32, int kind)
{
    MMX_REG  src;
    MMX_REG *dst;

    SSE2_MMX_ENTER();
    SSE_FETCH_EA(a32);
    dst = MMX_GETREGP(cpu_reg);
    MMX_GETSRC();
    switch (kind) {
        case SSE2_PADDQ:
            dst->q += src.q;
            break;
        case SSE2_PSUBQ:
            dst->q -= src.q;
            break;
        default: /* PMULUDQ */
            dst->q = (uint64_t) dst->l[0] * (uint64_t) src.l[0];
            break;
    }
    MMX_SETEXP(cpu_reg);
    CLOCK_CYCLES(1);
    return 0;
}

SSE2_OPK(PADDQ_mm, sse2_mmx_op, SSE2_PADDQ)
SSE2_OPK(PSUBQ_mm, sse2_mmx_op, SSE2_PSUBQ)
SSE2_OPK(PMULUDQ_mm, sse2_mmx_op, SSE2_PMULUDQ)

/* Shifts: by the low quadword of xmm/m128 (66 0F D1-D3, E1-E2, F1-F3) or
   by an immediate (66 0F 71-73); a count past the element's width clears
   it (the arithmetic ones fill it with the sign); PSRLDQ/PSLLDQ shift whole
   bytes, past 15 clearing the register */
enum {
    SSE2_PSRLW = 0,
    SSE2_PSRAW,
    SSE2_PSLLW,
    SSE2_PSRLD,
    SSE2_PSRAD,
    SSE2_PSLLD,
    SSE2_PSRLQ,
    SSE2_PSLLQ,
    SSE2_PSRLDQ,
    SSE2_PSLLDQ
};

static void
sse2_shift_core(XMM_REG *d, int kind, uint64_t cnt)
{
    XMM_REG r;

    switch (kind) {
        case SSE2_PSRLW:
            for (int i = 0; i < 8; i++)
                d->w[i] = (cnt > 15) ? 0 : (uint16_t) (d->w[i] >> cnt);
            break;
        case SSE2_PSRAW:
            for (int i = 0; i < 8; i++)
                d->w[i] = (uint16_t) ((int16_t) d->w[i] >> ((cnt > 15) ? 15 : cnt));
            break;
        case SSE2_PSLLW:
            for (int i = 0; i < 8; i++)
                d->w[i] = (cnt > 15) ? 0 : (uint16_t) (d->w[i] << cnt);
            break;
        case SSE2_PSRLD:
            for (int i = 0; i < 4; i++)
                d->l[i] = (cnt > 31) ? 0 : (d->l[i] >> cnt);
            break;
        case SSE2_PSRAD:
            for (int i = 0; i < 4; i++)
                d->sl[i] = d->sl[i] >> ((cnt > 31) ? 31 : cnt);
            break;
        case SSE2_PSLLD:
            for (int i = 0; i < 4; i++)
                d->l[i] = (cnt > 31) ? 0 : (d->l[i] << cnt);
            break;
        case SSE2_PSRLQ:
            for (int i = 0; i < 2; i++)
                d->q[i] = (cnt > 63) ? 0 : (d->q[i] >> cnt);
            break;
        case SSE2_PSLLQ:
            for (int i = 0; i < 2; i++)
                d->q[i] = (cnt > 63) ? 0 : (d->q[i] << cnt);
            break;
        case SSE2_PSRLDQ:
            for (int i = 0; i < 16; i++)
                r.b[i] = ((i + cnt) < 16) ? d->b[i + cnt] : 0;
            *d = r;
            break;
        default: /* PSLLDQ */
            for (int i = 0; i < 16; i++)
                r.b[i] = ((uint64_t) i >= cnt) ? d->b[i - cnt] : 0;
            *d = r;
            break;
    }
}

static int
sse2_shift(uint32_t fetchdat, int a32, int kind)
{
    XMM_REG src;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_GET128(src, 1);
    sse2_shift_core(&XMM(cpu_reg), kind, src.q[0]);
    CLOCK_CYCLES(2);
    return 0;
}

SSE2_OPK(PSRLW_x, sse2_shift, SSE2_PSRLW)
SSE2_OPK(PSRAW_x, sse2_shift, SSE2_PSRAW)
SSE2_OPK(PSLLW_x, sse2_shift, SSE2_PSLLW)
SSE2_OPK(PSRLD_x, sse2_shift, SSE2_PSRLD)
SSE2_OPK(PSRAD_x, sse2_shift, SSE2_PSRAD)
SSE2_OPK(PSLLD_x, sse2_shift, SSE2_PSLLD)
SSE2_OPK(PSRLQ_x, sse2_shift, SSE2_PSRLQ)
SSE2_OPK(PSLLQ_x, sse2_shift, SSE2_PSLLQ)

/* 66 0F 71/72/73 /r ib: a register operand only; 71 and 72 take /2 (SRL),
   /4 (SRA), /6 (SLL), 73 /2 PSRLQ, /3 PSRLDQ, /6 PSLLQ, /7 PSLLDQ; the
   rest is #UD */
static int
sse2_shift_imm(uint32_t fetchdat, int a32, int group)
{
    static const int8_t kinds[3][8] = {
        { -1, -1, SSE2_PSRLW, -1, SSE2_PSRAW, -1, SSE2_PSLLW, -1 },
        { -1, -1, SSE2_PSRLD, -1, SSE2_PSRAD, -1, SSE2_PSLLD, -1 },
        { -1, -1, SSE2_PSRLQ, SSE2_PSRLDQ, -1, -1, SSE2_PSLLQ, SSE2_PSLLDQ }
    };
    const int kind = kinds[group][(fetchdat >> 3) & 7];
    uint8_t   imm;

    if ((kind < 0) || ((fetchdat & 0xc0) != 0xc0))
        SSE_ILLEGAL();
    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_IMM8(imm);
    sse2_shift_core(&XMM(cpu_rm), kind, imm);
    CLOCK_CYCLES(2);
    return 0;
}

SSE2_OPK(PSxxW_x_imm, sse2_shift_imm, 0)
SSE2_OPK(PSxxD_x_imm, sse2_shift_imm, 1)
SSE2_OPK(PSxxQ_x_imm, sse2_shift_imm, 2)

/* PSHUFD (66 0F 70), PSHUFHW (F3 0F 70), PSHUFLW (F2 0F 70) xmm,
   xmm/m128, imm8 */
static int
sse2_pshuf(uint32_t fetchdat, int a32, int kind)
{
    XMM_REG src;
    XMM_REG res;
    uint8_t imm;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    SSE_IMM8(imm);
    SSE_GET128(src, 1);
    switch (kind) {
        case 0: /* PSHUFD */
            for (int i = 0; i < 4; i++)
                res.l[i] = src.l[(imm >> (i << 1)) & 3];
            break;
        case 1: /* PSHUFHW */
            res.q[0] = src.q[0];
            for (int i = 0; i < 4; i++)
                res.w[i + 4] = src.w[4 + ((imm >> (i << 1)) & 3)];
            break;
        default: /* PSHUFLW */
            res.q[1] = src.q[1];
            for (int i = 0; i < 4; i++)
                res.w[i] = src.w[(imm >> (i << 1)) & 3];
            break;
    }
    XMM(cpu_reg) = res;
    CLOCK_CYCLES(2);
    return 0;
}

SSE2_OPK(PSHUFD, sse2_pshuf, 0)
SSE2_OPK(PSHUFHW, sse2_pshuf, 1)
SSE2_OPK(PSHUFLW, sse2_pshuf, 2)

/* PINSRW xmm, r32/m16, imm8 (66 0F C4) */
static int
sse2_PINSRW_x(uint32_t fetchdat, int a32)
{
    uint16_t v;
    uint8_t  imm;

    SSE2_ENTER();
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
    XMM(cpu_reg).w[imm & 7] = v;
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(PINSRW_x)

/* PEXTRW r32, xmm, imm8 (66 0F C5): a register only */
static int
sse2_PEXTRW_x(uint32_t fetchdat, int a32)
{
    uint8_t imm;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    SSE_IMM8(imm);
    cpu_state.regs[cpu_reg].l = XMM(cpu_rm).w[imm & 7];
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(PEXTRW_x)

/* PMOVMSKB r32, xmm (66 0F D7): the sixteen sign bits; a register only */
static int
sse2_PMOVMSKB_x(uint32_t fetchdat, int a32)
{
    uint32_t m = 0;

    SSE2_ENTER();
    SSE_FETCH_EA(a32);
    if (cpu_mod != 3)
        SSE_ILLEGAL();
    for (int i = 0; i < 16; i++)
        m |= (uint32_t) (XMM(cpu_rm).b[i] >> 7) << i;
    cpu_state.regs[cpu_reg].l = m;
    CLOCK_CYCLES(1);
    return 0;
}
SSE2_OP(PMOVMSKB_x)

/* ---------------------------------------------------------------- 0F AE */

/* LFENCE (0F AE /5) and MFENCE (/6), register forms: loads and stores are
   in order already, but for a store and a later load, which MFENCE orders
   (a host barrier on arm64 while processors run at once: mem_tso.h); CLFLUSH m8 (/7): no cache to flush, but the checks of a
   byte load -- segment limit (an execute-only segment allowed) and the page
   walk, which sets A and not D (SDM 2001 vol. 2, CLFLUSH). Called by
   sse_0fae; -1 for anything else. */
static int
sse2_0fae(void)
{
    if (!cpu_has_feature(CPU_FEATURE_SSE2))
        return -1;

    if (cpu_mod == 3) {
        if ((cpu_reg == 5) || (cpu_reg == 6)) {
            if (cpu_reg == 6)
                mem_tso_fence();
            CLOCK_CYCLES(1);
            return 0;
        }
        return -1;
    }

    if (cpu_reg == 7) {
        x86seg *seg = cpu_state.ea_seg;

        SEG_CHECK_READ(seg);
        if ((msw & 1) && !(cpu_state.eflags & VM_FLAG) && ((seg->access & 10) == 8)) {
            if ((cpu_state.eaaddr < seg->limit_low) || (cpu_state.eaaddr > seg->limit_high)) {
                SEG_LIMIT_FAULT(seg);
                return 1;
            }
        } else {
            CHECK_READ_EA(1);
        }
        if (cr0 & 0x80000000) {
            mmutranslatereal(easeg + cpu_state.eaaddr, 0);
            if (cpu_state.abrt)
                return 1;
        }
        CLOCK_CYCLES(1);
        return 0;
    }
    return -1;
}

/* ---------------------------------------------------------------- prefixes */

/* F2 0F with the Pentium 4: the scalar double forms (x86_opcodes_0f_f2,
   NULL on every other CPU, which keeps F2 0F as the instruction without
   the F2) */
static int
opREPNE_0F(uint32_t fetchdat)
{
    const int opcode = fetchdat & 0xff;

    if (x86_opcodes_0f_f2 && x86_opcodes_0f_f2[opcode | cpu_state.op32]) {
        fopcode = opcode;
        cpu_state.pc++;

        PREFETCH_PREFIX();

        return x86_opcodes_0f_f2[opcode | cpu_state.op32](fetchdat >> 8);
    }
    return x86_opcodes[0x0f | cpu_state.op32](fetchdat);
}
