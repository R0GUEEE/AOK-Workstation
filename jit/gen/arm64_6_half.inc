// Part of jit/gen.c, which #includes it here: gen_step_arm64's family for
// half-precision arithmetic (jit/guest-arm64/simd_half.S). It comes before the FP and
// AdvSIMD families, whose arms refuse these encodings.
//
// Every gadget comes as the host's own instruction and as one made of v8.0's:
// HALF() takes the one this host runs.

#define HALF_EACH_3(_) \
    _(fadd) _(fsub) _(fmul) _(fdiv) _(fmulx) _(fmax) _(fmin) _(fmaxnm) _(fminnm) _(fabd) \
    _(fcmeq) _(fcmge) _(fcmgt) _(facge) _(facgt) _(frecps) _(frsqrts) \
    _(faddp) _(fmaxp) _(fminp) _(fmaxnmp) _(fminnmp) \
    _(fsqrt) _(frintn) _(frintp) _(frintm) _(frintz) _(frinta) _(frintx) _(frinti) \
    _(frecpe) _(frsqrte) _(scvtf) _(ucvtf) \
    _(fcvtns) _(fcvtnu) _(fcvtps) _(fcvtpu) _(fcvtms) _(fcvtmu) _(fcvtzs) _(fcvtzu) _(fcvtas) _(fcvtau) \
    _(fcmeq0) _(fcmge0) _(fcmgt0) _(fcmle0) _(fcmlt0)
#define HALF_EACH_VECTOR(_) \
    _(fmul_e) _(fmulx_e) _(fmla) _(fmls) _(fmla_e) _(fmls_e) _(fcadd90) _(fcadd270) \
    _(fcmla0) _(fcmla90) _(fcmla180) _(fcmla270) _(fcmla0_e) _(fcmla90_e) _(fcmla180_e) _(fcmla270_e) \
    _(fmaxv) _(fminv) _(fmaxnmv) _(fminnmv)
#define HALF_EACH_ONE(_) \
    _(fnmul_h) _(fmadd) _(fmsub) _(fnmadd) _(fnmsub) \
    _(fcmp) _(fcmpe) _(fcmp0) _(fcmpe0) _(fccmp) _(fccmpe) \
    _(scvtf_w) _(scvtf_x) _(ucvtf_w) _(ucvtf_x) \
    _(fcvtns_w) _(fcvtnu_w) _(fcvtps_w) _(fcvtpu_w) _(fcvtms_w) _(fcvtmu_w) _(fcvtzs_w) _(fcvtzu_w) \
    _(fcvtas_w) _(fcvtau_w) _(fcvtns_x) _(fcvtnu_x) _(fcvtps_x) _(fcvtpu_x) _(fcvtms_x) _(fcvtmu_x) \
    _(fcvtzs_x) _(fcvtzu_x) _(fcvtas_x) _(fcvtau_x)

#define HALF_DECLARE(name) extern void gadget_arm64_half_##name(void), gadget_arm64_half_##name##_n(void);
#define HALF_DECLARE_VECTOR(name) HALF_DECLARE(name##_4h) HALF_DECLARE(name##_8h)
#define HALF_DECLARE_3(name) HALF_DECLARE(name##_h) HALF_DECLARE_VECTOR(name)
HALF_EACH_3(HALF_DECLARE_3)
HALF_EACH_VECTOR(HALF_DECLARE_VECTOR)
HALF_EACH_ONE(HALF_DECLARE)
extern void gadget_arm64_half_fabs_h(void), gadget_arm64_half_fabs_4h(void), gadget_arm64_half_fabs_8h(void);
extern void gadget_arm64_half_fneg_h(void), gadget_arm64_half_fneg_4h(void), gadget_arm64_half_fneg_8h(void);
extern void gadget_arm64_half_fmov_h(void), gadget_arm64_half_frecpx_h(void), gadget_arm64_half_fcsel(void);
extern void gadget_arm64_half_fmov_to(void), gadget_arm64_half_fmov_from(void);

// A gadget by whether the host has the instruction, and one by arrangement as well:
// four halves, eight, or the scalar.
typedef ext_gadget half_one[2];
enum { HALF_4H, HALF_8H, HALF_H };
typedef half_one half_forms[3];
#define H1(name) {gadget_arm64_half_##name, gadget_arm64_half_##name##_n}
#define HV(name) {H1(name##_4h), H1(name##_8h)}
#define H3(name) {H1(name##_4h), H1(name##_8h), H1(name##_h)}
#define HALF(name) (arm64_host_has_half ? gadget_arm64_half_##name##_n : gadget_arm64_half_##name)

static uint64_t half_single_power(int power) {
    return (uint64_t) (127 + power) << 23;
}
static uint64_t half_double_power(int power) {
    return (uint64_t) (1023 + power) << 52;
}

// The scalar floating-point instructions whose type field, bits 23:22, is 11.
static int gen_arm64_half_scalar(struct gen_state *state, uint32_t insn) {
    bool native = arm64_host_has_half;
    unsigned rm = (insn >> 16) & 0x1f;
    unsigned rn = (insn >> 5) & 0x1f;
    unsigned rd = insn & 0x1f;

    // To and from a general register, with a fixed point (bit 21 clear) or without.
    if ((insn & 0x7f200000) == 0x1e000000 || (insn & 0x7f20fc00) == 0x1e200000) {
        static const half_one to[10][2] = { // opcode 0 and 1 by rmode, then 4 and 5
            {H1(fcvtns_w), H1(fcvtns_x)}, {H1(fcvtnu_w), H1(fcvtnu_x)},
            {H1(fcvtps_w), H1(fcvtps_x)}, {H1(fcvtpu_w), H1(fcvtpu_x)},
            {H1(fcvtms_w), H1(fcvtms_x)}, {H1(fcvtmu_w), H1(fcvtmu_x)},
            {H1(fcvtzs_w), H1(fcvtzs_x)}, {H1(fcvtzu_w), H1(fcvtzu_x)},
            {H1(fcvtas_w), H1(fcvtas_x)}, {H1(fcvtau_w), H1(fcvtau_x)},
        };
        static const half_one from[2][2] = {{H1(scvtf_w), H1(scvtf_x)}, {H1(ucvtf_w), H1(ucvtf_x)}};
        bool fixed = !((insn >> 21) & 1);
        unsigned sf = insn >> 31;
        unsigned rmode = (insn >> 19) & 3, opcode = (insn >> 16) & 7;
        unsigned scale = (insn >> 10) & 0x3f;
        int fbits = fixed ? 64 - (int) scale : 0;
        if (fixed && !sf && scale < 32)
            return gen_arm64_undefined(state);
        // The host's own takes the number of bits as part of the instruction.
        native = native && !fixed;
        if (rmode == 0 && (opcode == 2 || opcode == 3)) {
            gen(state, (unsigned long) from[opcode & 1][sf][native]);
            gen(state, arm64_v_off(rd, 0));
            gen(state, rn);
            gen(state, half_double_power(-fbits));
            return 1;
        }
        if (!fixed && rmode == 0 && (opcode == 6 || opcode == 7)) {
            gen(state, (unsigned long) (opcode == 6 ? gadget_arm64_half_fmov_to : gadget_arm64_half_fmov_from));
            gen(state, opcode == 6 ? rd : arm64_v_off(rd, 0));
            gen(state, opcode == 6 ? arm64_v_off(rn, 0) : rn);
            return 1;
        }
        unsigned which;
        if (opcode < 2 && (!fixed || rmode == 3))
            which = rmode * 2 + opcode;
        else if (!fixed && rmode == 0 && (opcode == 4 || opcode == 5))
            which = 4 + opcode;
        else
            return gen_arm64_undefined(state);
        gen(state, (unsigned long) to[which][sf][native]);
        gen(state, rd);
        gen(state, arm64_v_off(rn, 0));
        gen(state, half_single_power(fbits));
        return 1;
    }
    if (insn >> 31)
        return ARM64_NOT_MINE;

    // One operand. FCVT, from a half, is the FP family's.
    if ((insn & 0xff207c00) == 0x1e204000) {
        static const half_one one[16] = {
            [3] = H1(fsqrt_h), [8] = H1(frintn_h), [9] = H1(frintp_h), [10] = H1(frintm_h),
            [11] = H1(frintz_h), [12] = H1(frinta_h), [14] = H1(frintx_h), [15] = H1(frinti_h),
        };
        unsigned opcode = (insn >> 15) & 0x3f;
        if (opcode == 4 || opcode == 5)
            return ARM64_NOT_MINE;
        ext_gadget gadget = opcode == 0 ? gadget_arm64_half_fmov_h :
                opcode == 1 ? gadget_arm64_half_fabs_h :
                opcode == 2 ? gadget_arm64_half_fneg_h :
                opcode < 16 ? one[opcode][native] : NULL;
        if (gadget == NULL)
            return gen_arm64_undefined(state);
        gen(state, (unsigned long) gadget);
        gen(state, arm64_v_off(rd, 0));
        gen(state, arm64_v_off(rn, 0));
        gen(state, half_single_power(0));
        return 1;
    }

    // Two.
    if ((insn & 0xff200c00) == 0x1e200800) {
        static const half_one two[16] = {
            H1(fmul_h), H1(fdiv_h), H1(fadd_h), H1(fsub_h), H1(fmax_h), H1(fmin_h),
            H1(fmaxnm_h), H1(fminnm_h), H1(fnmul_h),
        };
        return gen_arm64_ext3(state, insn, two[(insn >> 12) & 0xf][native], rd, rn, rm, 0);
    }

    // FCMP and FCMPE.
    if ((insn & 0xff203c00) == 0x1e202000) {
        if (insn & 7)
            return gen_arm64_undefined(state);
        bool signalling = insn & 0x10;
        gen(state, (unsigned long) (insn & 8 ? (signalling ? HALF(fcmpe0) : HALF(fcmp0)) :
                (signalling ? HALF(fcmpe) : HALF(fcmp))));
        gen(state, arm64_v_off(rn, 0));
        gen(state, arm64_v_off(rm, 0));
        return 1;
    }

    // FCCMP and FCCMPE, and FCSEL.
    if ((insn & 0xff200c00) == 0x1e200400) {
        gen(state, (unsigned long) gen_arm64_cond_gadget((insn >> 12) & 0xf));
        gen(state, (unsigned long) (insn & 0x10 ? HALF(fccmpe) : HALF(fccmp)));
        gen(state, arm64_v_off(rn, 0));
        gen(state, arm64_v_off(rm, 0));
        gen(state, (uint64_t) (insn & 0xf) << 28);
        return 1;
    }
    if ((insn & 0xff200c00) == 0x1e200c00) {
        gen(state, (unsigned long) gen_arm64_cond_gadget((insn >> 12) & 0xf));
        gen(state, (unsigned long) gadget_arm64_half_fcsel);
        gen(state, arm64_v_off(rd, 0));
        gen(state, arm64_v_off(rn, 0));
        gen(state, arm64_v_off(rm, 0));
        return 1;
    }

    // Three.
    if ((insn & 0xff000000) == 0x1f000000) {
        static const half_one three[4] = {H1(fmadd), H1(fmsub), H1(fnmadd), H1(fnmsub)};
        gen(state, (unsigned long) three[((insn >> 20) & 2) | ((insn >> 15) & 1)][native]);
        gen(state, arm64_v_off(rd, 0));
        gen(state, arm64_v_off(rn, 0));
        gen(state, arm64_v_off(rm, 0));
        gen(state, arm64_v_off((insn >> 10) & 0x1f, 0));
        return 1;
    }
    return ARM64_NOT_MINE;
}

// FMOV's 8 bits as a half: a sign, an exponent from 2^-3 to 2^4, four bits of fraction.
static uint64_t half_immediate(unsigned imm8) {
    return (uint64_t) (imm8 & 0x80) << 8 | (imm8 & 0x40 ? 0x3000 : 0x4000) | (imm8 & 0x3f) << 6;
}

static int gen_arm64_half(struct gen_state *state, uint32_t insn) {
    extern void gadget_arm64_vconst(void);
    bool native = arm64_host_has_half;
    unsigned q = (insn >> 30) & 1;
    unsigned u = (insn >> 29) & 1;
    unsigned a = (insn >> 23) & 1;
    unsigned rm = (insn >> 16) & 0x1f;
    unsigned rn = (insn >> 5) & 0x1f;
    unsigned rd = insn & 0x1f;

    // FMOV of a number: scalar, then every element.
    if ((insn & 0xffe01fe0) == 0x1ee01000) {
        gen(state, (unsigned long) gadget_arm64_vconst);
        gen(state, rd);
        gen(state, half_immediate((insn >> 13) & 0xff));
        gen(state, 0);
        return 1;
    }
    if ((insn & 0xbff8fc00) == 0x0f00fc00) {
        uint64_t all = half_immediate(((insn >> 11) & 0xe0) | rn) * 0x0001000100010001ull;
        gen(state, (unsigned long) gadget_arm64_vconst);
        gen(state, rd);
        gen(state, all);
        gen(state, q ? all : 0);
        return 1;
    }
    if ((insn & 0x7ec00000) == 0x1ec00000)
        return gen_arm64_half_scalar(state, insn);

    // Three of a kind, vector and scalar: by a, then the opcode's three bits.
    bool scalar = (insn & 0xdf60c400) == 0x5e400400;
    if (scalar || (insn & 0x9f60c400) == 0x0e400400) {
        static const half_forms same[2][16] = { // by U
            {H3(fmaxnm), HV(fmla), H3(fadd), H3(fmulx), H3(fcmeq), {{0}}, H3(fmax), H3(frecps),
             H3(fminnm), HV(fmls), H3(fsub), {{0}}, {{0}}, {{0}}, H3(fmin), H3(frsqrts)},
            {H3(fmaxnmp), {{0}}, H3(faddp), H3(fmul), H3(fcmge), H3(facge), H3(fmaxp), H3(fdiv),
             H3(fminnmp), {{0}}, H3(fabd), {{0}}, H3(fcmgt), H3(facgt), H3(fminp), {{0}}},
        };
        // The ones that have a scalar form in this encoding.
        static const uint16_t scalars[2] = {1 << 3 | 1 << 4 | 1 << 7 | 1 << 15, 1 << 4 | 1 << 5 | 1 << 10 | 1 << 12 | 1 << 13};
        unsigned opcode = a * 8 + ((insn >> 11) & 7);
        ext_gadget gadget = same[u][opcode][scalar ? HALF_H : q][native];
        if (scalar && !(scalars[u] & (1 << opcode)))
            gadget = NULL;
        return gen_arm64_ext3(state, insn, gadget, rd, rn, rm, 0);
    }

    // One operand, vector and scalar.
    scalar = (insn & 0xdf7e0c00) == 0x5e780800;
    if (scalar || (insn & 0x9f7e0c00) == 0x0e780800) {
        static const half_forms misc[2][2][20] = { // by U, a and the opcode less 12
            {{[12] = H3(frintn), H3(frintm), H3(fcvtns), H3(fcvtms), H3(fcvtas), H3(scvtf)},
             {H3(fcmgt0), H3(fcmeq0), H3(fcmlt0), [12] = H3(frintp), H3(frintz), H3(fcvtps), H3(fcvtzs), {{0}}, H3(frecpe)}},
            {{[12] = H3(frinta), H3(frintx), H3(fcvtnu), H3(fcvtmu), H3(fcvtau), H3(ucvtf)},
             {H3(fcmge0), H3(fcmle0), [13] = H3(frinti), H3(fcvtpu), H3(fcvtzu), {{0}}, H3(frsqrte), {{0}}, H3(fsqrt)}},
        };
        static const ext_gadget sign[2][2] = {
            {gadget_arm64_half_fabs_4h, gadget_arm64_half_fabs_8h},
            {gadget_arm64_half_fneg_4h, gadget_arm64_half_fneg_8h},
        };
        unsigned opcode = (insn >> 12) & 0x1f;
        ext_gadget gadget = NULL;
        if (opcode >= 12)
            gadget = misc[u][a][opcode - 12][scalar ? HALF_H : q][native];
        if (a && opcode == 15 && !scalar)
            gadget = sign[u][q];
        // FRINT and FSQRT of a scalar are not here, and FRECPX is of nothing else.
        if (scalar && (opcode == 24 || opcode == 25 || opcode == 31))
            gadget = !u && a && opcode == 31 ? gadget_arm64_half_frecpx_h : NULL;
        if (gadget == NULL)
            return gen_arm64_undefined(state);
        gen(state, (unsigned long) gadget);
        gen(state, arm64_v_off(rd, 0));
        gen(state, arm64_v_off(rn, 0));
        gen(state, half_single_power(0));
        return 1;
    }

    // Across the elements, and the scalar pairwise ones, which are of Vn alone.
    if ((insn & 0xbf7e0c00) == 0x0e300800) {
        static const half_forms across[2][2] = {{HV(fmaxnmv), HV(fmaxv)}, {HV(fminnmv), HV(fminv)}};
        unsigned opcode = (insn >> 12) & 0x1f;
        if (opcode != 12 && opcode != 15)
            return ARM64_NOT_MINE;
        return gen_arm64_ext3(state, insn, across[a][opcode == 15][q][native], rd, rn, 0, 0);
    }
    if ((insn & 0xff7e0c00) == 0x5e300800) {
        static const half_one pair[2][4] = {
            {H1(fmaxnmp_h), H1(faddp_h), {0}, H1(fmaxp_h)}, {H1(fminnmp_h), {0}, {0}, H1(fminp_h)},
        };
        unsigned opcode = (insn >> 12) & 0x1f;
        if (opcode < 12 || opcode > 15)
            return ARM64_NOT_MINE;
        return gen_arm64_ext3(state, insn, pair[a][opcode - 12][native], rd, rn, rn, 0);
    }

    // To and from fixed point.
    scalar = (insn & 0xdff00400) == 0x5f100400;
    if (scalar || (insn & 0x9ff00400) == 0x0f100400) {
        unsigned opcode = (insn >> 11) & 0x1f;
        if (opcode != 0x1c && opcode != 0x1f)
            return ARM64_NOT_MINE;
        static const half_forms fixed[2][2] = {{H3(scvtf), H3(ucvtf)}, {H3(fcvtzs), H3(fcvtzu)}};
        int fbits = 32 - (int) ((insn >> 16) & 0x1f);
        bool to = opcode == 0x1f;
        // The host's own takes the number of bits as part of the instruction.
        gen(state, (unsigned long) fixed[to][u][scalar ? HALF_H : q][0]);
        gen(state, arm64_v_off(rd, 0));
        gen(state, arm64_v_off(rn, 0));
        gen(state, half_single_power(to ? fbits : -fbits));
        return 1;
    }

    // By element.
    scalar = (insn & 0xdfc00400) == 0x5f000000;
    if (scalar || (insn & 0x9fc00400) == 0x0f000000) {
        unsigned opcode = (insn >> 12) & 0xf;
        unsigned h = (insn >> 11) & 1, l = (insn >> 21) & 1, m = (insn >> 20) & 1;
        unsigned byte = (h * 4 + l * 2 + m) * 2;
        rm &= 0xf;
        if (opcode == 9) {
            static const half_forms by[2] = {HV(fmul_e), HV(fmulx_e)};
            static const half_one one[2] = {H1(fmul_h), H1(fmulx_h)};
            return gen_arm64_ext3(state, insn, scalar ? one[u][native] : by[u][q][native], rd, rn, rm, byte);
        }
        if (u || (opcode != 1 && opcode != 5))
            return ARM64_NOT_MINE;
        if (!scalar) {
            static const half_forms by[2] = {HV(fmla_e), HV(fmls_e)};
            return gen_arm64_ext3(state, insn, by[opcode == 5][q][native], rd, rn, rm, byte);
        }
        gen(state, (unsigned long) (opcode == 5 ? HALF(fmsub) : HALF(fmadd)));
        gen(state, arm64_v_off(rd, 0));
        gen(state, arm64_v_off(rn, 0));
        gen(state, arm64_v_off(rm, byte));
        gen(state, arm64_v_off(rd, 0));
        return 1;
    }

    // Complex numbers: whole vectors, and by one pair.
    if ((insn & 0xbfe0e400) == 0x2e40c400) {
        static const half_forms rotated[4] = {HV(fcmla0), HV(fcmla90), HV(fcmla180), HV(fcmla270)};
        return gen_arm64_ext3(state, insn, rotated[(insn >> 11) & 3][q][native], rd, rn, rm, 0);
    }
    if ((insn & 0xbfe0ec00) == 0x2e40e400) {
        static const half_forms rotated[2] = {HV(fcadd90), HV(fcadd270)};
        return gen_arm64_ext3(state, insn, rotated[(insn >> 12) & 1][q][native], rd, rn, rm, 0);
    }
    if ((insn & 0xbfc09400) == 0x2f401000) {
        static const half_forms rotated[4] = {HV(fcmla0_e), HV(fcmla90_e), HV(fcmla180_e), HV(fcmla270_e)};
        unsigned h = (insn >> 11) & 1, l = (insn >> 21) & 1;
        if (h && !q)
            return gen_arm64_undefined(state);
        return gen_arm64_ext3(state, insn, rotated[(insn >> 13) & 3][q][native], rd, rn, rm, (h * 2 + l) * 4);
    }
    return ARM64_NOT_MINE;
}
#undef HALF
#undef H3
#undef HV
#undef H1
#undef HALF_DECLARE_3
#undef HALF_DECLARE_VECTOR
#undef HALF_DECLARE
#undef HALF_EACH_ONE
#undef HALF_EACH_VECTOR
#undef HALF_EACH_3
