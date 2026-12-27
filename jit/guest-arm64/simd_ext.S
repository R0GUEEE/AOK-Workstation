// AArch64 guest: instructions Arm added after v8.0, for programs built for a newer
// CPU (-mcpu=neoverse-n1, a Raspberry Pi 5) or that look for them in AT_HWCAP.
//
//   FEAT_DotProd  SDOT UDOT             FEAT_RDM      SQRDMLAH SQRDMLSH
//   FEAT_I8MM     USDOT SUDOT [US]MMLA  FEAT_FCMA     FCMLA FCADD
//   FEAT_FRINTTS  FRINT{32,64}{Z,X}     FEAT_JSCVT    FJCVTZS
//   FEAT_FlagM/2  CFINV RMIF SETF{8,16} AXFLAG XAFLAG
//
// All of them run on every host, since AT_HWCAP must not depend on the device: each
// is made of v8.0 instructions, with the host's own where that is a gain and the
// host has it (`_n`, chosen in jit/gen/arm64_5_extensions.inc).
//
// Code stream: [gadget][d_off][n_off][m_off], byte offsets from _cpu as in
// simd_spec3.S; m_off is the element's where there is one. A 64-bit arrangement's
// last instruction zeroes v0's upper half, so all of q0 is stored.

#include "gadgets.h"

.arch_extension dotprod
.arch_extension i8mm

.text

// Vd, Vn and Vm in v0, v1 and v2; x9 is Vd's offset. `elem`: Vm is one element,
// repeated, of the arrangement given.
.macro ext_load elem
    ldp x9, x10, [_ip]
    ldr x11, [_ip, #16]
    ldr q0, [_cpu, x9]
    ldr q1, [_cpu, x10]
.ifb \elem
    ldr q2, [_cpu, x11]
.else
    add x11, _cpu, x11
    ld1r {v2.\elem}, [x11]
.endif
.endm

.macro ext_store
    str q0, [_cpu, x9]
    gret 3
.endm

// -- Dot products: four products of bytes added to each 32-bit element --

// The byte products of one half of v1 and v2, as 16 bits: they fit, whichever is signed.
.macro mul_s half, to, a, b
    smull\half \to\().8h, v1.\a, v2.\b
.endm
.macro mul_u half, to, a, b
    umull\half \to\().8h, v1.\a, v2.\b
.endm
.macro mul_us half, to, a, b   // Vn unsigned, Vm signed
    uxtl\half \to\().8h, v1.\a
    sxtl\half v5.8h, v2.\b
    mul \to\().8h, \to\().8h, v5.8h
.endm
.macro mul_su half, to, a, b
    sxtl\half \to\().8h, v1.\a
    uxtl\half v5.8h, v2.\b
    mul \to\().8h, \to\().8h, v5.8h
.endm


.macro dots name, kind, addlp, native, elem
.gadget \name\()_2s
    ext_load \elem
    mul_\kind , v3, 8b, 8b
    \addlp v3.4s, v3.8h
    addp v3.4s, v3.4s, v3.4s
    add v0.2s, v0.2s, v3.2s
    ext_store
.gadget \name\()_4s
    ext_load \elem
    mul_\kind , v3, 8b, 8b
    mul_\kind 2, v4, 16b, 16b
    \addlp v3.4s, v3.8h
    \addlp v4.4s, v4.8h
    addp v3.4s, v3.4s, v4.4s
    add v0.4s, v0.4s, v3.4s
    ext_store
.gadget \name\()_2s_n
    ext_load \elem
    \native\()2s
    ext_store
.gadget \name\()_4s_n
    ext_load \elem
    \native\()4s
    ext_store
.endm
.macro native_s_2s
    sdot v0.2s, v1.8b, v2.8b
.endm
.macro native_s_4s
    sdot v0.4s, v1.16b, v2.16b
.endm
.macro native_u_2s
    udot v0.2s, v1.8b, v2.8b
.endm
.macro native_u_4s
    udot v0.4s, v1.16b, v2.16b
.endm
.macro native_us_2s
    usdot v0.2s, v1.8b, v2.8b
.endm
.macro native_us_4s
    usdot v0.4s, v1.16b, v2.16b
.endm
.macro native_su_2s
    usdot v0.2s, v2.8b, v1.8b
.endm
.macro native_su_4s
    usdot v0.4s, v2.16b, v1.16b
.endm

dots ext_sdot,   s,  saddlp, native_s_
dots ext_udot,   u,  uaddlp, native_u_
dots ext_usdot,  us, saddlp, native_us_
dots ext_sdot_e,  s,  saddlp, native_s_,  4s
dots ext_udot_e,  u,  uaddlp, native_u_,  4s
dots ext_usdot_e, us, saddlp, native_us_, 4s
dots ext_sudot_e, su, saddlp, native_su_, 4s

// The 2x2 matrix product: each row of Vn (8 bytes) by each of Vm.
.macro mmla name, kind, addlp, insn
.gadget \name
    ext_load
    ext v6.16b, v2.16b, v2.16b, #8
    // Rows 0 and 1 of Vn by the same row of Vm: elements 0 and 3.
    mul_\kind , v3, 8b, 8b
    mul_\kind 2, v4, 16b, 16b
    \addlp v3.4s, v3.8h
    \addlp v4.4s, v4.8h
    addp v7.4s, v3.4s, v4.4s
    // By the other one: elements 1 and 2.
    mov v2.16b, v6.16b
    mul_\kind , v3, 8b, 8b
    mul_\kind 2, v4, 16b, 16b
    \addlp v3.4s, v3.8h
    \addlp v4.4s, v4.8h
    addp v3.4s, v3.4s, v4.4s
    addp v3.4s, v7.4s, v3.4s   // elements 0, 3, 1, 2
    ext v4.16b, v3.16b, v3.16b, #4  // 3, 1, 2, 0
    mov v4.s[0], v3.s[0]
    mov v4.s[3], v3.s[1]
    add v0.4s, v0.4s, v4.4s
    ext_store
.gadget \name\()_n
    ext_load
    \insn v0.4s, v1.16b, v2.16b
    ext_store
.endm
mmla ext_smmla,  s,  saddlp, smmla
mmla ext_ummla,  u,  uaddlp, ummla
mmla ext_usmmla, us, saddlp, usmmla

// -- SQRDMLAH and SQRDMLSH --
//
// (Vd * 2^esize +- 2 * Vn * Vm + 2^(esize-1)) >> esize, saturated once at the end.
// With all of it halved the sum fits twice the width whatever goes in, and SQRSHRN is
// the rounding, the shift and the saturation, FPSR.QC with it.
.macro rdm_body op, arr, wide, shift
    sshll v3.\wide, v0.\arr, #\shift
    \op v3.\wide, v1.\arr, v2.\arr
    sqrshrn v0.\arr, v3.\wide, #\shift
.endm
.macro rdm_body2 op, arr, all, wide, shift
    sshll v3.\wide, v0.\arr, #\shift
    sshll2 v4.\wide, v0.\all, #\shift
    \op v3.\wide, v1.\arr, v2.\arr
    \op\()2 v4.\wide, v1.\all, v2.\all
    sqrshrn v0.\arr, v3.\wide, #\shift
    sqrshrn2 v0.\all, v4.\wide, #\shift
.endm
.macro rdm_vector name, op, load_h, load_s
.gadget \name\()_4h
    \load_h
    rdm_body \op, 4h, 4s, 15
    ext_store
.gadget \name\()_8h
    \load_h
    rdm_body2 \op, 4h, 8h, 4s, 15
    ext_store
.gadget \name\()_2s
    \load_s
    rdm_body \op, 2s, 2d, 31
    ext_store
.gadget \name\()_4s
    \load_s
    rdm_body2 \op, 2s, 4s, 2d, 31
    ext_store
.endm
// One element, the rest nought: nothing of theirs can saturate.
.macro rdm_scalar name, op, reg, arr, wide, shift
.gadget \name\()_\reg
    ldp x9, x10, [_ip]
    ldr x11, [_ip, #16]
    ldr \reg\()0, [_cpu, x9]
    ldr \reg\()1, [_cpu, x10]
    ldr \reg\()2, [_cpu, x11]
    rdm_body \op, \arr, \wide, \shift
    ext_store
.endm
.macro rdm name, op
    rdm_vector \name, \op, ext_load, ext_load
    rdm_vector \name\()_e, \op, "ext_load 8h", "ext_load 4s"
    rdm_scalar \name, \op, h, 4h, 4s, 15
    rdm_scalar \name, \op, s, 2s, 2d, 31
.endm
rdm ext_sqrdmlah, smlal
rdm ext_sqrdmlsh, smlsl

// -- Complex numbers --
//
// A pair of elements is one, its real part first. The sign of an element of Vm goes
// before the sum, as the architecture has it: a NaN's sign says so.
.macro signs which, size   // v5: the sign bit of the even or odd elements, or of all
.ifc \size, s
.ifc \which, even
    mov x12, #0x80000000
.endif
.ifc \which, odd
    mov x12, #0x8000000000000000
.endif
.ifc \which, all
    mov x12, #0x8000000080000000
.endif
    dup v5.2d, x12
.else
    mov x12, #0x8000000000000000
.ifc \which, all
    dup v5.2d, x12
.else
    movi v5.2d, #0
.ifc \which, even
    mov v5.d[0], x12
.else
    mov v5.d[1], x12
.endif
.endif
.endif
.endm
.macro swap_pairs size, arr
.ifc \size, s
    rev64 v2.\arr, v2.\arr
.else
    ext v2.16b, v2.16b, v2.16b, #8
.endif
.endm

.macro fcmla_body rot, size, arr
.if \rot == 0 || \rot == 180
    trn1 v1.\arr, v1.\arr, v1.\arr
.else
    trn2 v1.\arr, v1.\arr, v1.\arr
    swap_pairs \size, \arr
.endif
.if \rot == 90
    signs even, \size
.elseif \rot == 180
    signs all, \size
.elseif \rot == 270
    signs odd, \size
.endif
.if \rot != 0
    eor v2.16b, v2.16b, v5.16b
.endif
    fmla v0.\arr, v1.\arr, v2.\arr
.endm
.macro fcmla rot
.gadget ext_fcmla\rot\()_2s
    ext_load
    fcmla_body \rot, s, 2s
    ext_store
.gadget ext_fcmla\rot\()_4s
    ext_load
    fcmla_body \rot, s, 4s
    ext_store
.gadget ext_fcmla\rot\()_2d
    ext_load
    fcmla_body \rot, d, 2d
    ext_store
.gadget ext_fcmla\rot\()_e
    ext_load 2d
    fcmla_body \rot, s, 4s
    ext_store
.endm
.irp rot, 0, 90, 180, 270
    fcmla \rot
.endr

.macro fcadd name, which, size, arr
.gadget \name\()_\arr
    ext_load
    swap_pairs \size, \arr
    signs \which, \size
    eor v2.16b, v2.16b, v5.16b
    fadd v0.\arr, v1.\arr, v2.\arr
    ext_store
.endm
fcadd ext_fcadd90,  even, s, 2s
fcadd ext_fcadd90,  even, s, 4s
fcadd ext_fcadd90,  even, d, 2d
fcadd ext_fcadd270, odd,  s, 2s
fcadd ext_fcadd270, odd,  s, 4s
fcadd ext_fcadd270, odd,  d, 2d

// -- FRINT32Z, FRINT32X, FRINT64Z and FRINT64X --
//
// Rounded to an integer, and to the most negative one (with Invalid) if it does not
// fit 32 or 64 bits or is not a number. Unlike FRINTZ, Z too says Inexact.
// [gadget][d_off][n_off]
.macro frint_ts name, reg, arr, round, min
.gadget \name
    ldp x9, x10, [_ip]
    ldr \reg\()1, [_cpu, x10]
    \round v0.\arr, v1.\arr
    mov x12, #\min
.ifc \arr, 2d
    dup v3.2d, x12
.else
    dup v3.4s, w12
.endif
    fneg v4.\arr, v3.\arr
    fcmge v5.\arr, v0.\arr, v3.\arr     // Invalid, for a NaN
    fcmgt v6.\arr, v4.\arr, v0.\arr
    and v5.16b, v5.16b, v6.16b          // where it fits
    and v6.16b, v1.16b, v5.16b
    frintx v6.\arr, v6.\arr             // Inexact
    mvn v7.16b, v5.16b                  // a NaN where it does not:
    fcmge v7.\arr, v7.\arr, v7.\arr     // Invalid
.ifc \arr, 2s
    bif v0.8b, v3.8b, v5.8b
.else
    bif v0.16b, v3.16b, v5.16b
.endif
    str q0, [_cpu, x9]
    gret 2
.endm
.macro frint_all name, round, min_s, min_d
    frint_ts \name\()_s,  s, 2s, \round, \min_s
    frint_ts \name\()_d,  d, 2d, \round, \min_d
    frint_ts \name\()_2s, d, 2s, \round, \min_s
    frint_ts \name\()_4s, q, 4s, \round, \min_s
    frint_ts \name\()_2d, q, 2d, \round, \min_d
.endm
frint_all ext_frint32z, frintz, 0xcf000000, 0xc1e0000000000000
frint_all ext_frint32x, frinti, 0xcf000000, 0xc1e0000000000000
frint_all ext_frint64z, frintz, 0xdf000000, 0xc3e0000000000000
frint_all ext_frint64x, frinti, 0xdf000000, 0xc3e0000000000000

// -- FJCVTZS Wd, Dn: JavaScript's ToInt32 --
//
// The double's integer part, its low 32 bits. Z: it was that integer, and not -0.
// FCVTZS says all FPSR has to be told. [gadget][rd][n_off]
.gadget ext_fjcvtzs
    ldp x9, x10, [_ip]
    ldr d0, [_cpu, x10]
    fmov x11, d0
    fcvtzs w12, d0
    scvtf d1, w12
    fmov x13, d1
    cmp x13, x11
    mov w14, #0x40000000
    csel w14, w14, wzr, eq
    str w14, [_cpu, #CPU_nzcv]
    ubfx x13, x11, #52, #11
    cmp x13, #1023 + 31
    b.lo 1f
    // 2^31 or more: from the fraction and the exponent.
    and x14, x11, #0xfffffffffffff
    orr x14, x14, #0x10000000000000
    mov w12, #0
    sub x13, x13, #1075
    cmp x13, #32
    b.ge 1f                    // all above bit 31, or infinite, or not a number
    tbnz x13, #63, 2f
    lsl x12, x14, x13
    b 3f
2:  neg x13, x13
    lsr x12, x14, x13
3:  cmp x11, #0
    cneg w12, w12, lt
1:  cmp x9, #31
    b.eq 4f
    mov w12, w12
    add x10, _cpu, #CPU_x0
    str x12, [x10, x9, lsl #3]
4:  gret 2

// -- Flags --

// [gadget][op]: 0 CFINV, 1 XAFLAG, 2 AXFLAG
.gadget ext_cfinv
    ldr w8, [_cpu, #CPU_nzcv]
    eor w8, w8, #0x20000000
    str w8, [_cpu, #CPU_nzcv]
    gret
.gadget ext_xaflag
    ldr w8, [_cpu, #CPU_nzcv]
    ubfx w9, w8, #29, #1       // C
    ubfx w10, w8, #30, #1      // Z
    orr w11, w9, w10
    eor w12, w11, #1
    lsl w8, w12, #31           // N = !C && !Z
    and w12, w10, w9
    orr w8, w8, w12, lsl #30   // Z = Z && C
    orr w8, w8, w11, lsl #29   // C = C || Z
    bic w12, w10, w9
    orr w8, w8, w12, lsl #28   // V = Z && !C
    str w8, [_cpu, #CPU_nzcv]
    gret
.gadget ext_axflag
    ldr w8, [_cpu, #CPU_nzcv]
    ubfx w9, w8, #28, #1       // V
    ubfx w10, w8, #30, #1
    ubfx w11, w8, #29, #1
    orr w10, w10, w9           // Z = Z || V
    bic w11, w11, w9           // C = C && !V
    lsl w8, w10, #30
    orr w8, w8, w11, lsl #29
    str w8, [_cpu, #CPU_nzcv]
    gret

// [gadget][x_off][rotation][mask, in place]
.gadget ext_rmif
    ldp x9, x10, [_ip]
    ldr x11, [_ip, #16]
    ldr x8, [_cpu, x9]
    ror x8, x8, x10
    lsl w8, w8, #28
    ldr w12, [_cpu, #CPU_nzcv]
    and w8, w8, w11
    bic w12, w12, w11
    orr w8, w8, w12
    str w8, [_cpu, #CPU_nzcv]
    gret 3

// The flags of either for XZR. [gadget][flags kept][flags set]
.gadget ext_flags
    ldp x9, x10, [_ip]
    ldr w8, [_cpu, #CPU_nzcv]
    and w8, w8, w9
    orr w8, w8, w10
    str w8, [_cpu, #CPU_nzcv]
    gret 2

// N and Z of the low byte or halfword, V if the bit above it is not its sign, C kept.
// [gadget][x_off][24 or 16]
.gadget ext_setf
    ldp x9, x10, [_ip]
    ldr w8, [_cpu, x9]
    ldr w12, [_cpu, #CPU_nzcv]
    lsl w8, w8, w10            // bit 31 is the sign ...
    sub w10, w10, #1
    ldr w11, [_cpu, x9]
    lsl w11, w11, w10          // ... and here the bit above it
    eor w11, w11, w11, lsl #1
    and w12, w12, #0x20000000
    lsr w11, w11, #31
    orr w12, w12, w11, lsl #28
    and w11, w8, #0x80000000
    orr w12, w12, w11
    cmp w8, #0
    cset w11, eq
    orr w12, w12, w11, lsl #30
    str w12, [_cpu, #CPU_nzcv]
    gret 2

# vim: ft=gas
