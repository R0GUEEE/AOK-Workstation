// Part of jit/gen.c, which #includes it here: gen_step_arm64's family for what Arm
// added after v8.0 and programs find in AT_HWCAP (jit/guest-arm64/simd_ext.S names it
// all). It comes before the FP and AdvSIMD families, whose arms refuse these
// encodings as unallocated.

#define EXT_DECLARE(name) extern void gadget_arm64_ext_##name(void);
#define EXT_LIST(_) \
    _(sdot_2s) _(sdot_4s) _(sdot_2s_n) _(sdot_4s_n) \
    _(udot_2s) _(udot_4s) _(udot_2s_n) _(udot_4s_n) \
    _(usdot_2s) _(usdot_4s) _(usdot_2s_n) _(usdot_4s_n) \
    _(sdot_e_2s) _(sdot_e_4s) _(sdot_e_2s_n) _(sdot_e_4s_n) \
    _(udot_e_2s) _(udot_e_4s) _(udot_e_2s_n) _(udot_e_4s_n) \
    _(usdot_e_2s) _(usdot_e_4s) _(usdot_e_2s_n) _(usdot_e_4s_n) \
    _(sudot_e_2s) _(sudot_e_4s) _(sudot_e_2s_n) _(sudot_e_4s_n) \
    _(smmla) _(ummla) _(usmmla) _(smmla_n) _(ummla_n) _(usmmla_n) \
    _(sqrdmlah_4h) _(sqrdmlah_8h) _(sqrdmlah_2s) _(sqrdmlah_4s) \
    _(sqrdmlsh_4h) _(sqrdmlsh_8h) _(sqrdmlsh_2s) _(sqrdmlsh_4s) \
    _(sqrdmlah_e_4h) _(sqrdmlah_e_8h) _(sqrdmlah_e_2s) _(sqrdmlah_e_4s) \
    _(sqrdmlsh_e_4h) _(sqrdmlsh_e_8h) _(sqrdmlsh_e_2s) _(sqrdmlsh_e_4s) \
    _(sqrdmlah_h) _(sqrdmlah_s) _(sqrdmlsh_h) _(sqrdmlsh_s) \
    _(fcmla0_2s) _(fcmla0_4s) _(fcmla0_2d) _(fcmla0_e) \
    _(fcmla90_2s) _(fcmla90_4s) _(fcmla90_2d) _(fcmla90_e) \
    _(fcmla180_2s) _(fcmla180_4s) _(fcmla180_2d) _(fcmla180_e) \
    _(fcmla270_2s) _(fcmla270_4s) _(fcmla270_2d) _(fcmla270_e) \
    _(fcadd90_2s) _(fcadd90_4s) _(fcadd90_2d) _(fcadd270_2s) _(fcadd270_4s) _(fcadd270_2d) \
    _(frint32z_s) _(frint32z_d) _(frint32z_2s) _(frint32z_4s) _(frint32z_2d) \
    _(frint32x_s) _(frint32x_d) _(frint32x_2s) _(frint32x_4s) _(frint32x_2d) \
    _(frint64z_s) _(frint64z_d) _(frint64z_2s) _(frint64z_4s) _(frint64z_2d) \
    _(frint64x_s) _(frint64x_d) _(frint64x_2s) _(frint64x_4s) _(frint64x_2d) \
    _(fjcvtzs) _(cfinv) _(xaflag) _(axflag) _(rmif) _(setf) _(flags)
EXT_LIST(EXT_DECLARE)
#define E(name) gadget_arm64_ext_##name

typedef void (*ext_gadget)(void);

static int gen_arm64_ext3(struct gen_state *state, uint32_t insn, ext_gadget gadget,
        unsigned rd, unsigned rn, unsigned rm, unsigned byte) {
    if (gadget == NULL)
        return gen_arm64_undefined(state);
    gen(state, (unsigned long) gadget);
    gen(state, arm64_v_off(rd, 0));
    gen(state, arm64_v_off(rn, 0));
    gen(state, arm64_v_off(rm, byte));
    return 1;
}

static int gen_arm64_extensions(struct gen_state *state, uint32_t insn) {
    unsigned q = (insn >> 30) & 1;
    unsigned u = (insn >> 29) & 1;
    unsigned size = (insn >> 22) & 3;
    unsigned rm = (insn >> 16) & 0x1f;
    unsigned rn = (insn >> 5) & 0x1f;
    unsigned rd = insn & 0x1f;

    // AdvSIMD three-same extra, vector.
    if ((insn & 0x9f208400) == 0x0e008400) {
        unsigned opcode = (insn >> 11) & 0xf;
        ext_gadget gadget = NULL;
        // By arrangement: size * 2 + Q.
        static const ext_gadget rdm[2][8] = {
            {[2] = E(sqrdmlah_4h), E(sqrdmlah_8h), E(sqrdmlah_2s), E(sqrdmlah_4s)},
            {[2] = E(sqrdmlsh_4h), E(sqrdmlsh_8h), E(sqrdmlsh_2s), E(sqrdmlsh_4s)},
        };
        static const ext_gadget fcmla[4][8] = {
            {[4] = E(fcmla0_2s), E(fcmla0_4s), NULL, E(fcmla0_2d)},
            {[4] = E(fcmla90_2s), E(fcmla90_4s), NULL, E(fcmla90_2d)},
            {[4] = E(fcmla180_2s), E(fcmla180_4s), NULL, E(fcmla180_2d)},
            {[4] = E(fcmla270_2s), E(fcmla270_4s), NULL, E(fcmla270_2d)},
        };
        static const ext_gadget fcadd[2][8] = {
            {[4] = E(fcadd90_2s), E(fcadd90_4s), NULL, E(fcadd90_2d)},
            {[4] = E(fcadd270_2s), E(fcadd270_4s), NULL, E(fcadd270_2d)},
        };
        // By whether the host has it, and Q.
        static const ext_gadget dot[2][2][2] = {
            {{E(sdot_2s), E(sdot_4s)}, {E(sdot_2s_n), E(sdot_4s_n)}},
            {{E(udot_2s), E(udot_4s)}, {E(udot_2s_n), E(udot_4s_n)}},
        };
        static const ext_gadget usdot[2][2] = {
            {E(usdot_2s), E(usdot_4s)}, {E(usdot_2s_n), E(usdot_4s_n)},
        };
        if (u && opcode < 2)
            gadget = rdm[opcode][size * 2 + q];
        else if (opcode == 2 && size == 2)
            gadget = dot[u][arm64_host_has_dotprod][q];
        else if (opcode == 3 && !u && size == 2)
            gadget = usdot[arm64_host_has_i8mm][q];
        else if (opcode == 4 && size == 2 && q)
            gadget = u ? (arm64_host_has_i8mm ? E(ummla_n) : E(ummla)) :
                    (arm64_host_has_i8mm ? E(smmla_n) : E(smmla));
        else if (opcode == 5 && !u && size == 2 && q)
            gadget = arm64_host_has_i8mm ? E(usmmla_n) : E(usmmla);
        else if (u && opcode >= 8 && opcode < 12)
            gadget = fcmla[opcode & 3][size * 2 + q];
        else if (u && (opcode == 12 || opcode == 14))
            gadget = fcadd[(opcode >> 1) & 1][size * 2 + q];
        return gen_arm64_ext3(state, insn, gadget, rd, rn, rm, 0);
    }

    // AdvSIMD three-same extra, scalar.
    if ((insn & 0xdf208400) == 0x5e008400) {
        unsigned opcode = (insn >> 11) & 0xf;
        ext_gadget gadget = NULL;
        if (u && opcode < 2 && size == 1)
            gadget = opcode ? E(sqrdmlsh_h) : E(sqrdmlah_h);
        else if (u && opcode < 2 && size == 2)
            gadget = opcode ? E(sqrdmlsh_s) : E(sqrdmlah_s);
        return gen_arm64_ext3(state, insn, gadget, rd, rn, rm, 0);
    }

    // AdvSIMD by element, vector and scalar. What is not one of these is
    // gen_arm64_simd_a's.
    if ((insn & 0x9f000400) == 0x0f000000 || (insn & 0xdf000400) == 0x5f000000) {
        bool scalar = (insn >> 28) & 1;
        unsigned opcode = (insn >> 12) & 0xf;
        unsigned h = (insn >> 11) & 1, l = (insn >> 21) & 1, m = (insn >> 20) & 1;
        unsigned word = ((h << 1) | l) * 4;
        if (u && (opcode == 0xd || opcode == 0xf)) {
            static const ext_gadget rdm[2][4] = {
                {E(sqrdmlah_e_4h), E(sqrdmlah_e_8h), E(sqrdmlah_e_2s), E(sqrdmlah_e_4s)},
                {E(sqrdmlsh_e_4h), E(sqrdmlsh_e_8h), E(sqrdmlsh_e_2s), E(sqrdmlsh_e_4s)},
            };
            static const ext_gadget one[2][2] = {
                {E(sqrdmlah_h), E(sqrdmlah_s)}, {E(sqrdmlsh_h), E(sqrdmlsh_s)},
            };
            if (size != 1 && size != 2)
                return gen_arm64_undefined(state);
            unsigned sub = opcode == 0xf;
            ext_gadget gadget = scalar ? one[sub][size - 1] : rdm[sub][(size - 1) * 2 + q];
            if (size == 1)
                return gen_arm64_ext3(state, insn, gadget, rd, rn, rm & 0xf, word + m * 2);
            return gen_arm64_ext3(state, insn, gadget, rd, rn, rm, word);
        }
        if (scalar)
            return ARM64_NOT_MINE;
        if (opcode == 0xe && size == 2) {
            static const ext_gadget dot[2][2][2] = {
                {{E(sdot_e_2s), E(sdot_e_4s)}, {E(sdot_e_2s_n), E(sdot_e_4s_n)}},
                {{E(udot_e_2s), E(udot_e_4s)}, {E(udot_e_2s_n), E(udot_e_4s_n)}},
            };
            return gen_arm64_ext3(state, insn, dot[u][arm64_host_has_dotprod][q], rd, rn, rm, word);
        }
        if (opcode == 0xf && !u && (size == 0 || size == 2)) {
            static const ext_gadget dot[2][2][2] = {
                {{E(sudot_e_2s), E(sudot_e_4s)}, {E(sudot_e_2s_n), E(sudot_e_4s_n)}},
                {{E(usdot_e_2s), E(usdot_e_4s)}, {E(usdot_e_2s_n), E(usdot_e_4s_n)}},
            };
            return gen_arm64_ext3(state, insn, dot[size >> 1][arm64_host_has_i8mm][q], rd, rn, rm, word);
        }
        if (u && (opcode & 9) == 1 && size == 2) {
            static const ext_gadget fcmla[4] = {
                E(fcmla0_e), E(fcmla90_e), E(fcmla180_e), E(fcmla270_e),
            };
            if (l || !q)
                return gen_arm64_undefined(state);
            return gen_arm64_ext3(state, insn, fcmla[(opcode >> 1) & 3], rd, rn, rm, h * 8);
        }
        return ARM64_NOT_MINE;
    }

    // FRINT32Z, FRINT32X, FRINT64Z and FRINT64X: vector, then scalar.
    static const ext_gadget frint[2][2][5] = { // 64, X
        {{E(frint32z_2s), E(frint32z_4s), E(frint32z_2d), E(frint32z_s), E(frint32z_d)},
         {E(frint32x_2s), E(frint32x_4s), E(frint32x_2d), E(frint32x_s), E(frint32x_d)}},
        {{E(frint64z_2s), E(frint64z_4s), E(frint64z_2d), E(frint64z_s), E(frint64z_d)},
         {E(frint64x_2s), E(frint64x_4s), E(frint64x_2d), E(frint64x_s), E(frint64x_d)}},
    };
    bool frint_vector = (insn & 0x9fbfec00) == 0x0e21e800;
    if (frint_vector || (insn & 0xffbe7c00) == 0x1e284000) {
        bool d = (insn >> 22) & 1;
        if (frint_vector && d && !q)
            return gen_arm64_undefined(state);
        bool wide = (insn >> (frint_vector ? 12 : 16)) & 1;
        bool exact = frint_vector ? u : (insn >> 15) & 1;
        gen(state, (unsigned long) frint[wide][exact][frint_vector ? (d ? 2 : q) : 3 + d]);
        gen(state, arm64_v_off(rd, 0));
        gen(state, arm64_v_off(rn, 0));
        return 1;
    }

    if ((insn & 0xfffffc00) == 0x1e7e0000) {
        gen(state, (unsigned long) E(fjcvtzs));
        gen(state, rd);
        gen(state, arm64_v_off(rn, 0));
        return 1;
    }

    if (insn == 0xd500401f || insn == 0xd500403f || insn == 0xd500405f) {
        gen(state, (unsigned long) (insn == 0xd500401f ? E(cfinv) : insn == 0xd500403f ? E(xaflag) : E(axflag)));
        return 1;
    }
    if ((insn & 0xffe07c10) == 0xba000400) { // RMIF
        uint64_t mask = (uint64_t) (insn & 0xf) << 28;
        if (rn == 31) {
            gen(state, (unsigned long) E(flags));
            gen(state, 0xf0000000 & ~mask);
            gen(state, 0);
            return 1;
        }
        gen(state, (unsigned long) E(rmif));
        gen(state, arm64_x_off(rn));
        gen(state, (insn >> 15) & 0x3f);
        gen(state, mask);
        return 1;
    }
    if ((insn & 0xffffbc1f) == 0x3a00080d) { // SETF8, SETF16
        if (rn == 31) {
            gen(state, (unsigned long) E(flags));
            gen(state, 0x20000000);
            gen(state, 0x40000000);
            return 1;
        }
        gen(state, (unsigned long) E(setf));
        gen(state, arm64_x_off(rn));
        gen(state, insn & 0x4000 ? 16 : 24);
        return 1;
    }
    return ARM64_NOT_MINE;
}
#undef E
#undef EXT_LIST
#undef EXT_DECLARE
