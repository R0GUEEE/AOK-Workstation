// AArch64 guest: half-precision arithmetic (FEAT_FP16, AT_HWCAP's fphp and asimdhp),
// scalar and vector. What v8.0 has of half precision, FCVT, FCVTL and FCVTN, is in
// fp.S and simd_misc.S.
//
// AT_HWCAP must not depend on the device, and a host before the A11 has none of these
// instructions. So each comes twice, the host's own (`_n`) and one made of v8.0
// instructions, and jit/gen/arm64_6_half.inc takes the one that runs. The v8.0 ones
// give the same bits and the same FPSR in every rounding mode:
//
//  - Operands are widened to single, the instruction is done there, and the result is
//    narrowed. Rounding twice, to 24 bits and then to 11, is the same as rounding once
//    for + - * / and the square root, since 24 >= 2 * 11 + 2. It is not for the fused
//    ones, whose exact result is longer: those are done in double, where what is not
//    exact lies too far below the half's last bit to matter, and go through single
//    rounded to odd (FCVTXN).
//  - Widening makes a signalling NaN quiet, and which of two NaNs an instruction
//    returns depends on that: the bit is taken off again before the instruction.
//  - FPCR.AHP is for conversions only, and is off while these convert.
//  - FPCR.FZ16 flushes halves and has no meaning for singles: flush_in and flush_out.
//
// Code stream: [gadget][d_off][n_off][m_off], as in simd_ext.S. With one operand the
// third word is a number to multiply by, for the fixed-point conversions.

#include "gadgets.h"

.arch_extension fp16

#define AHP_BIT 26
#define DN_BIT 25
#define FZ16_BIT 19

.text

// Vd, Vn and Vm in v0, v1 and v2; x9 is Vd's offset. `elem`: Vm is one element,
// repeated, of the arrangement given.
.macro half_load elem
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
// One operand in v1, and the third word in x11.
.macro half_load1
    ldp x9, x10, [_ip]
    ldr x11, [_ip, #16]
    ldr q1, [_cpu, x10]
.endm
.macro half_store
    str q0, [_cpu, x9]
    gret 3
.endm

// -- The pieces of the v8.0 ones --
//
// v16-v18 are the operands' signalling-NaN masks, v20-v29 what is widened, v30 and v31
// scratch. w12 is the guest's FPCR and x13 the host's, while AHP is off.

.macro soft_begin
    ldr w12, [_cpu, #CPU_fpcr]
    tbz w12, #AHP_BIT, 1f
    mrs x13, fpcr
    bic x14, x13, #(1 << AHP_BIT)
    msr fpcr, x14
1:
.endm
.macro soft_end
    tbz w12, #AHP_BIT, 1f
    msr fpcr, x13
1:
.endm

// With FZ16, a denormal operand is a zero of its sign.
.macro flush_in v
    tbz w12, #FZ16_BIT, 1f
    mov v31.16b, v\v\().16b
    bic v31.8h, #0x80, lsl #8
    movi v30.8h, #0x04, lsl #8
    cmhi v30.8h, v30.8h, v31.8h
    bic v30.8h, #0x80, lsl #8
    bic v\v\().16b, v\v\().16b, v30.16b
1:
.endm

// 0x0200, the quiet bit, in the lanes of `v` that hold a signalling NaN. With DN the
// widened one is the default NaN, whose fraction is that bit alone, and it takes
// another bit to stay a NaN: FMAXNM of it and a number is a NaN, of a quiet one not.
.macro snans to, v
    mov v31.16b, v\v\().16b
    bic v31.8h, #0x80, lsl #8
    movi v30.8h, #0x7c, lsl #8
    cmhi v30.8h, v31.8h, v30.8h
    movi v\to\().8h, #0x02, lsl #8
    bic v\to\().16b, v\to\().16b, v\v\().16b
    and v\to\().16b, v\to\().16b, v30.16b
    tbz w12, #DN_BIT, 1f
    ushr v30.8h, v\to\().8h, #9
    orr v\to\().16b, v\to\().16b, v30.16b
1:
.endm

// Four halves of `v`, or the scalar one, to singles in `d`. Given their mask, what
// signalled still does; the same mask for the singles stays in v31.
.macro widen form, half, d, v, mask
.ifc \form, h
    fcvt s\d, h\v
.elseif 1
.ifb \half
    fcvtl v\d\().4s, v\v\().4h
.else
    fcvtl2 v\d\().4s, v\v\().8h
.endif
.endif
.ifnb \mask
.ifb \half
    ushll v31.4s, v\mask\().4h, #13
.else
    ushll2 v31.4s, v\mask\().8h, #13
.endif
    eor v\d\().16b, v\d\().16b, v31.16b
.endif
.endm
.macro narrow form, half, d, v
.ifc \form, h
    fcvt h\d, s\v
.elseif 1
.ifb \half
    fcvtn v\d\().4h, v\v\().4s
.else
    fcvtn2 v\d\().8h, v\v\().4s
.endif
.endif
.endm
// Two of those singles, or the scalar one, on to doubles.
.macro widen_d form, pair, d, v, mask
.ifc \form, h
    fcvt d\d, s\v
    ushll v31.2d, v\mask\().2s, #29
.elseif 1
.ifb \pair
    fcvtl v\d\().2d, v\v\().2s
    ushll v31.2d, v\mask\().2s, #29
.else
    fcvtl2 v\d\().2d, v\v\().4s
    ushll2 v31.2d, v\mask\().4s, #29
.endif
.endif
    eor v\d\().16b, v\d\().16b, v31.16b
.endm

// With FZ16, a result below the smallest normal half is a zero of its sign, and
// Underflow. What was flushed, less the sign, stays in v31 (with FZ16 only).
.macro flush_out arr, v
    tbz w12, #FZ16_BIT, 1f
    fabs v30.\arr, v\v\().\arr
.ifc \arr, 4s
    mov w14, #0x38800000
    dup v31.4s, w14
.else
    mov x14, #0x3f10000000000000
    dup v31.2d, x14
.endif
    cmhi v31.\arr, v31.\arr, v30.\arr
    cmtst v30.\arr, v30.\arr, v30.\arr
    and v30.16b, v30.16b, v31.16b
    ushr v31.\arr, v31.\arr, #1
    bic v\v\().16b, v\v\().16b, v31.16b
    umaxv s30, v30.4s
    fmov w14, s30
    cbz w14, 1f
    mrs x14, fpsr
    orr x14, x14, #(1 << 3)
    msr fpsr, x14
1:
.endm
.macro flush_out_s v
    flush_out 4s, \v
.endm
.macro flush_out_d v
    flush_out 2d, \v
.endm

// An instruction on singles or doubles: four, two or, for `h`, one.
.macro on_s3 insn, form, d, a, b
.ifc \form, h
    \insn s\d, s\a, s\b
.else
    \insn v\d\().4s, v\a\().4s, v\b\().4s
.endif
.endm
.macro on_s2 insn, form, d, a
.ifc \form, h
    \insn s\d, s\a
.else
    \insn v\d\().4s, v\a\().4s
.endif
.endm
.macro on_d3 insn, form, d, a, b
.ifc \form, h
    \insn d\d, d\a, d\b
.else
    \insn v\d\().2d, v\a\().2d, v\b\().2d
.endif
.endm
// The host's own, on halves.
.macro on_h3 insn, form, d, a, b
.ifc \form, h
    \insn h\d, h\a, h\b
.else
    \insn v\d\().\form, v\a\().\form, v\b\().\form
.endif
.endm
.macro on_h2 insn, form, d, a
.ifc \form, h
    \insn h\d, h\a
.else
    \insn v\d\().\form, v\a\().\form
.endif
.endm

// -- Two operands, v1 and v2, to v0 --

.macro soft2_half insn, form, half
    widen \form, \half, 20, 1, 16
    widen \form, \half, 21, 2, 17
.ifc \insn, fdiv
    // A quotient that is to be flushed must not say Inexact: divide a zero there.
    tbz w12, #FZ16_BIT, 2f
    mrs x15, fpsr
    on_s3 \insn, \form, 22, 20, 21
    msr fpsr, x15
    flush_out_s 22
    bic v20.16b, v20.16b, v31.16b
2:
.endif
    on_s3 \insn, \form, 22, 20, 21
    flush_out_s 22
    narrow \form, \half, 0, 22
.endm
.macro soft2 insn, form
    soft_begin
    flush_in 1
    flush_in 2
    snans 16, 1
    snans 17, 2
    soft2_half \insn, \form,
.ifc \form, 8h
    soft2_half \insn, \form, 2
.endif
    soft_end
.endm

// Compares: the result is a mask, and which NaN it was does not matter.
.macro softc_half insn, form, half
    widen \form, \half, 20, 1
    widen \form, \half, 21, 2
    on_s3 \insn, \form, 22, 20, 21
.ifb \half
    xtn v0.4h, v22.4s
.else
    xtn2 v0.8h, v22.4s
.endif
.endm
.macro softc insn, form
    soft_begin
    flush_in 1
    flush_in 2
    softc_half \insn, \form,
.ifc \form, 8h
    softc_half \insn, \form, 2
.endif
    soft_end
.endm

// FRECPS and FRSQRTS, fused, in double.
.macro softd_pair insn, form, pair
    widen_d \form, \pair, 27, 20, 24
    widen_d \form, \pair, 28, 21, 25
    on_d3 \insn, \form, 29, 27, 28
    flush_out_d 29
    to_odd \form, \pair, 23, 29
.endm
.macro to_odd form, pair, d, v
.ifc \form, h
    fcvtxn s\d, d\v
.elseif 1
.ifb \pair
    fcvtxn v\d\().2s, v\v\().2d
.else
    fcvtxn2 v\d\().4s, v\v\().2d
.endif
.endif
.endm
.macro softd_half insn, form, half
    widen \form, \half, 20, 1, 16
    mov v24.16b, v31.16b
    widen \form, \half, 21, 2, 17
    mov v25.16b, v31.16b
    softd_pair \insn, \form,
.ifnc \form, h
    softd_pair \insn, \form, 2
.endif
    narrow \form, \half, 0, 23
.endm
.macro softd insn, form
    soft_begin
    flush_in 1
    flush_in 2
    snans 16, 1
    snans 17, 2
    softd_half \insn, \form,
.ifc \form, 8h
    softd_half \insn, \form, 2
.endif
    soft_end
.endm

// `pre` puts the operands where the instruction is to find them.
.macro half2_form name, soft, insn, native, form, elem, pre
.gadget half_\name\()_\form
    half_load \elem
    \pre \form
    \soft \insn, \form
    half_store
.gadget half_\name\()_\form\()_n
    half_load \elem
    \pre \form
    on_h3 \native, \form, 0, 1, 2
    half_store
.endm
.macro no_pre form
.endm
.macro half2 name, soft, insn
.irp form, h, 4h, 8h
    half2_form \name, \soft, \insn, \insn, \form, , no_pre
.endr
.endm
half2 fadd, soft2, fadd
half2 fsub, soft2, fsub
half2 fmul, soft2, fmul
half2 fdiv, soft2, fdiv
half2 fmulx, soft2, fmulx
half2 fmax, soft2, fmax
half2 fmin, soft2, fmin
half2 fmaxnm, soft2, fmaxnm
half2 fminnm, soft2, fminnm
half2 fcmeq, softc, fcmeq
half2 fcmge, softc, fcmge
half2 fcmgt, softc, fcmgt
half2 facge, softc, facge
half2 facgt, softc, facgt
half2 frecps, softd, frecps
half2 frsqrts, softd, frsqrts

// FABD rounds the difference and then drops its sign, FNMUL turns the product's round.
.macro soft_abd insn, form
    soft2 fsub, \form
    bic v0.8h, #0x80, lsl #8
.endm
half2 fabd, soft_abd, fabd
.macro soft_nmul insn, form
    soft2 fmul, \form
    mov w14, #0x8000
    fmov s31, w14
    eor v0.16b, v0.16b, v31.16b
.endm
half2_form fnmul, soft_nmul, fnmul, fnmul, h, , no_pre

half2_form fmul_e, soft2, fmul, fmul, 4h, 8h, no_pre
half2_form fmul_e, soft2, fmul, fmul, 8h, 8h, no_pre
half2_form fmulx_e, soft2, fmulx, fmulx, 4h, 8h, no_pre
half2_form fmulx_e, soft2, fmulx, fmulx, 8h, 8h, no_pre

// Pairwise: the even elements of Vn and Vm by the odd ones. The scalar form has Vn only.
.macro pairs form
.ifc \form, h
    mov h2, v1.h[1]
.else
    uzp1 v3.\form, v1.\form, v2.\form
    uzp2 v2.\form, v1.\form, v2.\form
    mov v1.16b, v3.16b
.endif
.endm
.irp insn, fadd, fmax, fmin, fmaxnm, fminnm
.irp form, h, 4h, 8h
    half2_form \insn\()p, soft2, \insn, \insn, \form, , pairs
.endr
.endr

// Complex addition: Vm's pairs swapped, and one of each pair negated.
.macro cadd90 form
    rev32 v2.8h, v2.8h
    movi v5.4s, #0x80, lsl #8
    eor v2.16b, v2.16b, v5.16b
.endm
.macro cadd270 form
    rev32 v2.8h, v2.8h
    movi v5.4s, #0x80, lsl #24
    eor v2.16b, v2.16b, v5.16b
.endm
.irp rot, 90, 270
    half2_form fcadd\rot, soft2, fadd, fadd, 4h, , cadd\rot
    half2_form fcadd\rot, soft2, fadd, fadd, 8h, , cadd\rot
.endr

// -- Multiply and add: v0 by v1 and v2 --

.macro softf_pair insn, pair
    widen_d 4h, \pair, 27, 20, 24
    widen_d 4h, \pair, 28, 21, 25
    widen_d 4h, \pair, 29, 22, 26
    \insn v29.2d, v27.2d, v28.2d
    flush_out_d 29
    to_odd 4h, \pair, 23, 29
.endm
.macro softf_half insn, form, half
    widen \form, \half, 20, 1, 16
    mov v24.16b, v31.16b
    widen \form, \half, 21, 2, 17
    mov v25.16b, v31.16b
    widen \form, \half, 22, 3, 18
    mov v26.16b, v31.16b
    softf_pair \insn,
    softf_pair \insn, 2
    narrow \form, \half, 0, 23
.endm
.macro softf insn, form
    soft_begin
    mov v3.16b, v0.16b
    flush_in 1
    flush_in 2
    flush_in 3
    snans 16, 1
    snans 17, 2
    snans 18, 3
    softf_half \insn, \form,
.ifc \form, 8h
    softf_half \insn, \form, 2
.endif
    soft_end
.endm
.irp insn, fmla, fmls
.irp form, 4h, 8h
    half2_form \insn, softf, \insn, \insn, \form, , no_pre
    half2_form \insn\()_e, softf, \insn, \insn, \form, 8h, no_pre
.endr
.endr

// Complex: Vn's real parts by Vm, or its imaginary ones by Vm turned a quarter.
.macro cmla0 form
    trn1 v1.8h, v1.8h, v1.8h
.endm
.macro cmla90 form
    trn2 v1.8h, v1.8h, v1.8h
    cadd90 \form
.endm
.macro cmla180 form
    trn1 v1.8h, v1.8h, v1.8h
    movi v5.8h, #0x80, lsl #8
    eor v2.16b, v2.16b, v5.16b
.endm
.macro cmla270 form
    trn2 v1.8h, v1.8h, v1.8h
    cadd270 \form
.endm
.irp rot, 0, 90, 180, 270
.irp form, 4h, 8h
    half2_form fcmla\rot, softf, fmla, fmla, \form, , cmla\rot
    half2_form fcmla\rot\()_e, softf, fmla, fmla, \form, 4s, cmla\rot
.endr
.endr

// FMADD, FMSUB, FNMADD and FNMSUB, and the scalar FMLA and FMLS by element.
// [gadget][d_off][n_off][m_off][a_off]
.macro half_fma insn
.gadget half_\insn
    ldp x9, x10, [_ip]
    ldp x11, x14, [_ip, #16]
    ldr q1, [_cpu, x10]
    ldr q2, [_cpu, x11]
    ldr q3, [_cpu, x14]
    soft_begin
    flush_in 1
    flush_in 2
    flush_in 3
    snans 16, 1
    snans 17, 2
    snans 18, 3
    widen h, , 20, 1, 16
    mov v24.16b, v31.16b
    widen_d h, , 27, 20, 24
    widen h, , 21, 2, 17
    mov v25.16b, v31.16b
    widen_d h, , 28, 21, 25
    widen h, , 22, 3, 18
    mov v26.16b, v31.16b
    widen_d h, , 29, 22, 26
    \insn d29, d27, d28, d29
    flush_out_d 29
    fcvt h0, d29
    soft_end
    str q0, [_cpu, x9]
    gret 4
.gadget half_\insn\()_n
    ldp x9, x10, [_ip]
    ldp x11, x14, [_ip, #16]
    ldr h1, [_cpu, x10]
    ldr h2, [_cpu, x11]
    ldr h3, [_cpu, x14]
    \insn h0, h1, h2, h3
    str q0, [_cpu, x9]
    gret 4
.endm
half_fma fmadd
half_fma fmsub
half_fma fnmadd
half_fma fnmsub

// -- One operand --

.macro soft1_half insn, form, half
    widen \form, \half, 20, 1
    on_s2 \insn, \form, 22, 20
    flush_out_s 22
    narrow \form, \half, 0, 22
.endm
.macro soft1 insn, form
    soft_begin
    flush_in 1
    soft1_half \insn, \form,
.ifc \form, 8h
    soft1_half \insn, \form, 2
.endif
    soft_end
.endm
// (One macro a form: a .irp inside a macro loses the `\()` after an argument.)
.macro half1_form insn, soft, how, form
.gadget half_\insn\()_\form
    half_load1
    \soft \how, \form
    half_store
.gadget half_\insn\()_\form\()_n
    half_load1
    on_h2 \insn, \form, 0, 1
    half_store
.endm
.macro half1 insn, soft, how
.irp form, h, 4h, 8h
    half1_form \insn, \soft, \how, \form
.endr
.endm
.irp insn, fsqrt, frintn, frintp, frintm, frintz, frinta, frintx, frinti, frecpe, frsqrte
    half1 \insn, soft1, \insn
.endr

// To 16-bit integers. The 32-bit result is right but for what does not fit 16 bits:
// as 16.16 fixed point that does not fit 32 either, which saturates and says Invalid.
.macro soft_toint_half insn, form, half
    widen \form, \half, 20, 1
    on_s3 fmul, \form, 20, 20, 19
    on_s2 \insn, \form, 22, 20
.endm
.macro int_signed half
    movi v30.4s, #0x80, lsl #8
    smin v22.4s, v22.4s, v30.4s
    mvni v30.4s, #0x80, lsl #8
    smax v22.4s, v22.4s, v30.4s
    scvtf v22.4s, v22.4s
    fcvtzs v22.4s, v22.4s, #16
.endm
.macro int_unsigned half
    movi v30.4s, #1, lsl #16
    umin v22.4s, v22.4s, v30.4s
    ucvtf v22.4s, v22.4s
    fcvtzu v22.4s, v22.4s, #16
.endm
.macro soft_toint insn, form, clamp
    soft_begin
    flush_in 1
    dup v19.4s, w11
    soft_toint_half \insn, \form,
    \clamp
    shrn v0.4h, v22.4s, #16
.ifc \form, 8h
    soft_toint_half \insn, \form, 2
    \clamp
    shrn2 v0.8h, v22.4s, #16
.endif
    soft_end
.endm
.macro soft_toints insn, form
    soft_toint \insn, \form, int_signed
.endm
.macro soft_tointu insn, form
    soft_toint \insn, \form, int_unsigned
.endm
.irp round, n, p, m, z, a
    half1 fcvt\round\()s, soft_toints, fcvt\round\()s
    half1 fcvt\round\()u, soft_tointu, fcvt\round\()u
.endr

// From 16-bit integers, which are exact as singles, and so is the product.
.macro soft_fromint_half insn, lengthen, form, half
.ifb \half
    \lengthen v20.4s, v1.4h
.else
    \lengthen\()2 v20.4s, v1.8h
.endif
    on_s2 \insn, \form, 20, 20
    on_s3 fmul, \form, 22, 20, 19
    flush_out_s 22
    narrow \form, \half, 0, 22
.endm
.macro soft_fromint insn, lengthen, form
    soft_begin
    dup v19.4s, w11
    soft_fromint_half \insn, \lengthen, \form,
.ifc \form, 8h
    soft_fromint_half \insn, \lengthen, \form, 2
.endif
    soft_end
.endm
.macro soft_froms insn, form
    soft_fromint scvtf, sxtl, \form
.endm
.macro soft_fromu insn, form
    soft_fromint ucvtf, uxtl, \form
.endm
half1 scvtf, soft_froms, scvtf
half1 ucvtf, soft_fromu, ucvtf

// Compares with zero.
.macro half_cmp0_form name, insn, native, a, form
.gadget half_\name\()_\form
    half_load1
    movi v2.16b, #0
.ifc \a, 2
    mov v3.16b, v1.16b
    mov v1.16b, v2.16b
    mov v2.16b, v3.16b
.endif
    softc \insn, \form
    half_store
.gadget half_\name\()_\form\()_n
    half_load1
.ifc \form, h
    \native h0, h1, #0.0
.else
    \native v0.\form, v1.\form, #0.0
.endif
    half_store
.endm
// `a`: whether the number is the instruction's first operand or, 2, its second.
.macro half_cmp0 name, insn, native, a
.irp form, h, 4h, 8h
    half_cmp0_form \name, \insn, \native, \a, \form
.endr
.endm
half_cmp0 fcmeq0, fcmeq, fcmeq, 1
half_cmp0 fcmgt0, fcmgt, fcmgt, 1
half_cmp0 fcmge0, fcmge, fcmge, 1
half_cmp0 fcmlt0, fcmgt, fcmlt, 2
half_cmp0 fcmle0, fcmge, fcmle, 2

// FABS and FNEG change a bit and raise nothing, so there is one of each.
.gadget half_fabs_h
    half_load1
    ldr h0, [_cpu, x10]
    bic v0.8h, #0x80, lsl #8
    half_store
.gadget half_fabs_4h
    half_load1
    ldr d0, [_cpu, x10]
    bic v0.8h, #0x80, lsl #8
    half_store
.gadget half_fabs_8h
    half_load1
    mov v0.16b, v1.16b
    bic v0.8h, #0x80, lsl #8
    half_store
.gadget half_fneg_h
    half_load1
    ldr h0, [_cpu, x10]
    mov w14, #0x8000
    fmov s2, w14
    eor v0.16b, v0.16b, v2.16b
    half_store
.gadget half_fneg_4h
    half_load1
    movi v2.4h, #0x80, lsl #8
    eor v0.8b, v1.8b, v2.8b
    half_store
.gadget half_fneg_8h
    half_load1
    movi v2.8h, #0x80, lsl #8
    eor v0.16b, v1.16b, v2.16b
    half_store
.gadget half_fmov_h
    half_load1
    ldr h0, [_cpu, x10]
    half_store

// FRECPX: the exponent's bits turned over, the fraction gone. Integers, but for a NaN.
.gadget half_frecpx_h
    half_load1
    umov w14, v1.h[0]
    and w15, w14, #0x7fff
    mov w16, #0x7c00
    cmp w15, w16
    b.hi 3f
    and w17, w14, #0x8000
    ands w15, w14, #0x7c00
    eor w15, w15, #0x7c00
    mov w16, #0x7800
    csel w15, w16, w15, eq
    orr w15, w15, w17
    fmov s0, w15
    half_store
3:  soft_begin
    fcvt s0, h1
    fcvt h0, s0
    soft_end
    half_store

// -- The largest or smallest element --

.macro half_across_form name, across, insn, form
.gadget half_\name\()_\form
    half_load1
    soft_begin
    flush_in 1
    snans 16, 1
    widen \form, , 20, 1, 16
    \across s22, v20.4s
.ifc \form, 8h
    widen \form, 2, 21, 1, 16
    \across s23, v21.4s
    \insn s22, s22, s23
.endif
    fcvt h0, s22
    soft_end
    half_store
.gadget half_\name\()_\form\()_n
    half_load1
    \across h0, v1.\form
    half_store
.endm
.macro half_across name, across, insn
.irp form, 4h, 8h
    half_across_form \name, \across, \insn, \form
.endr
.endm
half_across fmaxv, fmaxv, fmax
half_across fminv, fminv, fmin
half_across fmaxnmv, fmaxnmv, fmaxnm
half_across fminnmv, fminnmv, fminnm

// -- Compares that set the flags --
// [gadget][n_off][m_off]; `0`: with zero.

.macro half_fcmp insn, zero
.gadget half_\insn\()\zero
    ldp x9, x10, [_ip]
    ldr q1, [_cpu, x9]
.ifb \zero
    ldr q2, [_cpu, x10]
.else
    movi v2.16b, #0
.endif
    soft_begin
    flush_in 1
    flush_in 2
    fcvt s1, h1
    fcvt s2, h2
    \insn s1, s2
    store_flags
    soft_end
    gret 2
.gadget half_\insn\()\zero\()_n
    ldp x9, x10, [_ip]
    ldr h1, [_cpu, x9]
.ifb \zero
    ldr h2, [_cpu, x10]
    \insn h1, h2
.else
    \insn h1, #0.0
.endif
    store_flags
    gret 2
.endm
half_fcmp fcmp,
half_fcmp fcmp, 0
half_fcmp fcmpe,
half_fcmp fcmpe, 0

// FCCMP and FCCMPE, after a cond_* gadget (dpextra.S), whose answer is in w10.
// [cond gadget][gadget][n_off][m_off][nzcv]
.macro half_fccmp insn, compare
.gadget half_\insn
    cbz w10, 3f
    ldp x9, x10, [_ip]
    ldr q1, [_cpu, x9]
    ldr q2, [_cpu, x10]
    soft_begin
    flush_in 1
    flush_in 2
    fcvt s1, h1
    fcvt s2, h2
    \compare s1, s2
    store_flags
    soft_end
    gret 3
3:  ldr x14, [_ip, #16]
    str w14, [_cpu, #CPU_nzcv]
    gret 3
.gadget half_\insn\()_n
    cbz w10, 3f
    ldp x9, x10, [_ip]
    ldr h1, [_cpu, x9]
    ldr h2, [_cpu, x10]
    \compare h1, h2
    store_flags
    gret 3
3:  ldr x14, [_ip, #16]
    str w14, [_cpu, #CPU_nzcv]
    gret 3
.endm
half_fccmp fccmp, fcmp
half_fccmp fccmpe, fcmpe

// -- General registers --

// To one: [gadget][Rd][n_off][what to multiply by, a single]
.macro half_togpr insn, w, reg
.gadget half_\insn\()_\w
    ldp x9, x10, [_ip]
    ldr x11, [_ip, #16]
    ldr q1, [_cpu, x10]
    soft_begin
    flush_in 1
    fcvt s1, h1
    fmov s2, w11
    fmul s1, s1, s2
    \insn \reg, s1
    soft_end
    cmp x9, #31
    b.eq 3f
    add x9, _cpu, x9, lsl #3
    str x16, [x9, #CPU_x0]
3:  gret 3
.gadget half_\insn\()_\w\()_n
    ldp x9, x10, [_ip]
    ldr h1, [_cpu, x10]
    \insn \reg, h1
    cmp x9, #31
    b.eq 3f
    add x9, _cpu, x9, lsl #3
    str x16, [x9, #CPU_x0]
3:  gret 3
.endm
.irp round, n, p, m, z, a
    half_togpr fcvt\round\()s, w, w16
    half_togpr fcvt\round\()s, x, x16
    half_togpr fcvt\round\()u, w, w16
    half_togpr fcvt\round\()u, x, x16
.endr

// From one: [gadget][d_off][Rn][what to multiply by, a double]
.macro half_rn
    ldp x9, x10, [_ip]
    mov x16, #0
    cmp x10, #31
    b.eq 3f
    add x10, _cpu, x10, lsl #3
    ldr x16, [x10, #CPU_x0]
3:
.endm
// More than a double holds: the lowest bit that stays says whether any below was set.
.macro sticky insn
    mov x14, #(1 << 53)
.ifc \insn, scvtf
    add x15, x16, x14
    lsl x14, x14, #1
    cmp x15, x14
.else
    cmp x16, x14
.endif
    b.lo 3f
    and x14, x16, #~0x7ff
    orr x14, x14, #0x800
    tst x16, #0x7ff
    csel x16, x14, x16, ne
3:
.endm
.macro half_fromgpr insn, w, reg
.gadget half_\insn\()_\w
    half_rn
    ldr x11, [_ip, #16]
    soft_begin
.ifc \w, x
    sticky \insn
.endif
    \insn d1, \reg
    fmov d2, x11
    fmul d1, d1, d2
    flush_out_d 1
    fcvt h0, d1
    soft_end
    half_store
.gadget half_\insn\()_\w\()_n
    half_rn
    \insn h0, \reg
    half_store
.endm
.irp insn, scvtf, ucvtf
    half_fromgpr \insn, w, w16
    half_fromgpr \insn, x, x16
.endr

// FMOV between them: the 16 bits as they are.
.gadget half_fmov_to
    ldp x9, x10, [_ip]
    ldrh w16, [_cpu, x10]
    cmp x9, #31
    b.eq 3f
    add x9, _cpu, x9, lsl #3
    str x16, [x9, #CPU_x0]
3:  gret 2
.gadget half_fmov_from
    half_rn
    and w16, w16, #0xffff
    fmov s0, w16
    str q0, [_cpu, x9]
    gret 2

// FCSEL, after a cond_* gadget: [cond gadget][gadget][d_off][n_off][m_off]
.gadget half_fcsel
    ldp x9, x11, [_ip]
    ldr x13, [_ip, #16]
    cmp w10, #0
    csel x11, x11, x13, ne
    ldr h0, [_cpu, x11]
    half_store

# vim: ft=gas
