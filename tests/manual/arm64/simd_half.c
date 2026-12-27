// arm64 half-precision arithmetic (jit/guest-arm64/simd_half.S), scalar and vector:
// FEAT_FP16, which AT_HWCAP calls fphp and asimdhp. AOK had none of it: _Float16 code
// built for a newer CPU, as -mcpu=neoverse-n1 is, ended with SIGILL.
//
// Every form runs on the same numbers, random and special halves, in each rounding
// mode, with and without FPCR's FZ16, DN, AHP and FZ, and what it leaves (all of Vd, X9,
// NZCV and FPSR) is hashed and compared with what an Apple M6 makes of this file. Build
// it there with -DPRINT_GOLDEN for the table. The instructions are given as words, for
// assemblers that do not know them all.
//
// FCSEL is here for single and double too: it left the rest of the vector register as
// the one it chose had it, where the hardware clears it. So are their fixed-point
// conversions: a number too large for one said Overflow, where it is only Invalid.
//
// Also that AT_HWCAP, ID_AA64PFR0_EL1 and /proc/cpuinfo say so. Run it with
// ISH_ARM64_FORCE_SOFT_CRYPTO=1 as well: that is what a device before the A11 runs.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef __APPLE__
#include <sys/auxv.h>
#endif

#include "../test_common.h"

#if defined(__aarch64__)

struct st { uint8_t d[16], n[16], m[16], a[16]; uint64_t x, nzcv, fpsr, fpcr; };
typedef void (*case_fn)(struct st *);

#define CASE(i, word) \
    static void case_##i(struct st *s) { \
        __asm__ volatile("mrs x12, fpcr\n ldr x11, [%0, #88]\n msr fpcr, x11\n msr fpsr, xzr\n" \
                         "ldr q5, [%0]\n ldr q17, [%0, #16]\n ldr q29, [%0, #32]\n ldr q13, [%0, #32]\n ldr q21, [%0, #48]\n" \
                         "ldr x10, [%0, #64]\n mov x9, x10\n ldr x11, [%0, #72]\n msr nzcv, x11\n" \
                         ".inst " #word "\n" \
                         "mrs x11, nzcv\n str x11, [%0, #72]\n str x9, [%0, #64]\n str q5, [%0]\n" \
                         "mrs x11, fpsr\n str x11, [%0, #80]\n msr fpcr, x12\n" \
                         :: "r"(s) : "x9", "x10", "x11", "x12", "v5", "v13", "v17", "v21", "v29", "cc", "memory"); \
    }
CASE(0, 0x1efd2a25) // fadd h5, h17, h29
CASE(1, 0x1efd3a25) // fsub h5, h17, h29
CASE(2, 0x1efd0a25) // fmul h5, h17, h29
CASE(3, 0x1efd1a25) // fdiv h5, h17, h29
CASE(4, 0x1efd8a25) // fnmul h5, h17, h29
CASE(5, 0x1efd4a25) // fmax h5, h17, h29
CASE(6, 0x1efd5a25) // fmin h5, h17, h29
CASE(7, 0x1efd6a25) // fmaxnm h5, h17, h29
CASE(8, 0x1efd7a25) // fminnm h5, h17, h29
CASE(9, 0x5e5d1e25) // fmulx h5, h17, h29
CASE(10, 0x7edd1625) // fabd h5, h17, h29
CASE(11, 0x5e5d2625) // fcmeq h5, h17, h29
CASE(12, 0x7e5d2625) // fcmge h5, h17, h29
CASE(13, 0x7edd2625) // fcmgt h5, h17, h29
CASE(14, 0x7e5d2e25) // facge h5, h17, h29
CASE(15, 0x7edd2e25) // facgt h5, h17, h29
CASE(16, 0x5e5d3e25) // frecps h5, h17, h29
CASE(17, 0x5edd3e25) // frsqrts h5, h17, h29
CASE(18, 0x0e5d1625) // fadd v5.4h, v17.4h, v29.4h
CASE(19, 0x4e5d1625) // fadd v5.8h, v17.8h, v29.8h
CASE(20, 0x0edd1625) // fsub v5.4h, v17.4h, v29.4h
CASE(21, 0x4edd1625) // fsub v5.8h, v17.8h, v29.8h
CASE(22, 0x2e5d1e25) // fmul v5.4h, v17.4h, v29.4h
CASE(23, 0x6e5d1e25) // fmul v5.8h, v17.8h, v29.8h
CASE(24, 0x2e5d3e25) // fdiv v5.4h, v17.4h, v29.4h
CASE(25, 0x6e5d3e25) // fdiv v5.8h, v17.8h, v29.8h
CASE(26, 0x0e5d3625) // fmax v5.4h, v17.4h, v29.4h
CASE(27, 0x4e5d3625) // fmax v5.8h, v17.8h, v29.8h
CASE(28, 0x0edd3625) // fmin v5.4h, v17.4h, v29.4h
CASE(29, 0x4edd3625) // fmin v5.8h, v17.8h, v29.8h
CASE(30, 0x0e5d0625) // fmaxnm v5.4h, v17.4h, v29.4h
CASE(31, 0x4e5d0625) // fmaxnm v5.8h, v17.8h, v29.8h
CASE(32, 0x0edd0625) // fminnm v5.4h, v17.4h, v29.4h
CASE(33, 0x4edd0625) // fminnm v5.8h, v17.8h, v29.8h
CASE(34, 0x0e5d1e25) // fmulx v5.4h, v17.4h, v29.4h
CASE(35, 0x4e5d1e25) // fmulx v5.8h, v17.8h, v29.8h
CASE(36, 0x2edd1625) // fabd v5.4h, v17.4h, v29.4h
CASE(37, 0x6edd1625) // fabd v5.8h, v17.8h, v29.8h
CASE(38, 0x0e5d2625) // fcmeq v5.4h, v17.4h, v29.4h
CASE(39, 0x4e5d2625) // fcmeq v5.8h, v17.8h, v29.8h
CASE(40, 0x2e5d2625) // fcmge v5.4h, v17.4h, v29.4h
CASE(41, 0x6e5d2625) // fcmge v5.8h, v17.8h, v29.8h
CASE(42, 0x2edd2625) // fcmgt v5.4h, v17.4h, v29.4h
CASE(43, 0x6edd2625) // fcmgt v5.8h, v17.8h, v29.8h
CASE(44, 0x2e5d2e25) // facge v5.4h, v17.4h, v29.4h
CASE(45, 0x6e5d2e25) // facge v5.8h, v17.8h, v29.8h
CASE(46, 0x2edd2e25) // facgt v5.4h, v17.4h, v29.4h
CASE(47, 0x6edd2e25) // facgt v5.8h, v17.8h, v29.8h
CASE(48, 0x0e5d3e25) // frecps v5.4h, v17.4h, v29.4h
CASE(49, 0x4e5d3e25) // frecps v5.8h, v17.8h, v29.8h
CASE(50, 0x0edd3e25) // frsqrts v5.4h, v17.4h, v29.4h
CASE(51, 0x4edd3e25) // frsqrts v5.8h, v17.8h, v29.8h
CASE(52, 0x2e5d1625) // faddp v5.4h, v17.4h, v29.4h
CASE(53, 0x6e5d1625) // faddp v5.8h, v17.8h, v29.8h
CASE(54, 0x2e5d3625) // fmaxp v5.4h, v17.4h, v29.4h
CASE(55, 0x6e5d3625) // fmaxp v5.8h, v17.8h, v29.8h
CASE(56, 0x2edd3625) // fminp v5.4h, v17.4h, v29.4h
CASE(57, 0x6edd3625) // fminp v5.8h, v17.8h, v29.8h
CASE(58, 0x2e5d0625) // fmaxnmp v5.4h, v17.4h, v29.4h
CASE(59, 0x6e5d0625) // fmaxnmp v5.8h, v17.8h, v29.8h
CASE(60, 0x2edd0625) // fminnmp v5.4h, v17.4h, v29.4h
CASE(61, 0x6edd0625) // fminnmp v5.8h, v17.8h, v29.8h
CASE(62, 0x0e5d0e25) // fmla v5.4h, v17.4h, v29.4h
CASE(63, 0x4e5d0e25) // fmla v5.8h, v17.8h, v29.8h
CASE(64, 0x0edd0e25) // fmls v5.4h, v17.4h, v29.4h
CASE(65, 0x4edd0e25) // fmls v5.8h, v17.8h, v29.8h
CASE(66, 0x5e30da25) // faddp h5, v17.2h
CASE(67, 0x5e30fa25) // fmaxp h5, v17.2h
CASE(68, 0x5eb0fa25) // fminp h5, v17.2h
CASE(69, 0x5e30ca25) // fmaxnmp h5, v17.2h
CASE(70, 0x5eb0ca25) // fminnmp h5, v17.2h
CASE(71, 0x0e30fa25) // fmaxv h5, v17.4h
CASE(72, 0x4e30fa25) // fmaxv h5, v17.8h
CASE(73, 0x0eb0fa25) // fminv h5, v17.4h
CASE(74, 0x4eb0fa25) // fminv h5, v17.8h
CASE(75, 0x0e30ca25) // fmaxnmv h5, v17.4h
CASE(76, 0x4e30ca25) // fmaxnmv h5, v17.8h
CASE(77, 0x0eb0ca25) // fminnmv h5, v17.4h
CASE(78, 0x4eb0ca25) // fminnmv h5, v17.8h
CASE(79, 0x1ee1c225) // fsqrt h5, h17
CASE(80, 0x2ef9fa25) // fsqrt v5.4h, v17.4h
CASE(81, 0x6ef9fa25) // fsqrt v5.8h, v17.8h
CASE(82, 0x1ee44225) // frintn h5, h17
CASE(83, 0x0e798a25) // frintn v5.4h, v17.4h
CASE(84, 0x4e798a25) // frintn v5.8h, v17.8h
CASE(85, 0x1ee4c225) // frintp h5, h17
CASE(86, 0x0ef98a25) // frintp v5.4h, v17.4h
CASE(87, 0x4ef98a25) // frintp v5.8h, v17.8h
CASE(88, 0x1ee54225) // frintm h5, h17
CASE(89, 0x0e799a25) // frintm v5.4h, v17.4h
CASE(90, 0x4e799a25) // frintm v5.8h, v17.8h
CASE(91, 0x1ee5c225) // frintz h5, h17
CASE(92, 0x0ef99a25) // frintz v5.4h, v17.4h
CASE(93, 0x4ef99a25) // frintz v5.8h, v17.8h
CASE(94, 0x1ee64225) // frinta h5, h17
CASE(95, 0x2e798a25) // frinta v5.4h, v17.4h
CASE(96, 0x6e798a25) // frinta v5.8h, v17.8h
CASE(97, 0x1ee74225) // frintx h5, h17
CASE(98, 0x2e799a25) // frintx v5.4h, v17.4h
CASE(99, 0x6e799a25) // frintx v5.8h, v17.8h
CASE(100, 0x1ee7c225) // frinti h5, h17
CASE(101, 0x2ef99a25) // frinti v5.4h, v17.4h
CASE(102, 0x6ef99a25) // frinti v5.8h, v17.8h
CASE(103, 0x5ef9da25) // frecpe h5, h17
CASE(104, 0x0ef9da25) // frecpe v5.4h, v17.4h
CASE(105, 0x4ef9da25) // frecpe v5.8h, v17.8h
CASE(106, 0x7ef9da25) // frsqrte h5, h17
CASE(107, 0x2ef9da25) // frsqrte v5.4h, v17.4h
CASE(108, 0x6ef9da25) // frsqrte v5.8h, v17.8h
CASE(109, 0x1ee0c225) // fabs h5, h17
CASE(110, 0x0ef8fa25) // fabs v5.4h, v17.4h
CASE(111, 0x4ef8fa25) // fabs v5.8h, v17.8h
CASE(112, 0x1ee14225) // fneg h5, h17
CASE(113, 0x2ef8fa25) // fneg v5.4h, v17.4h
CASE(114, 0x6ef8fa25) // fneg v5.8h, v17.8h
CASE(115, 0x5e79aa25) // fcvtns h5, h17
CASE(116, 0x0e79aa25) // fcvtns v5.4h, v17.4h
CASE(117, 0x4e79aa25) // fcvtns v5.8h, v17.8h
CASE(118, 0x7e79aa25) // fcvtnu h5, h17
CASE(119, 0x2e79aa25) // fcvtnu v5.4h, v17.4h
CASE(120, 0x6e79aa25) // fcvtnu v5.8h, v17.8h
CASE(121, 0x5ef9aa25) // fcvtps h5, h17
CASE(122, 0x0ef9aa25) // fcvtps v5.4h, v17.4h
CASE(123, 0x4ef9aa25) // fcvtps v5.8h, v17.8h
CASE(124, 0x7ef9aa25) // fcvtpu h5, h17
CASE(125, 0x2ef9aa25) // fcvtpu v5.4h, v17.4h
CASE(126, 0x6ef9aa25) // fcvtpu v5.8h, v17.8h
CASE(127, 0x5e79ba25) // fcvtms h5, h17
CASE(128, 0x0e79ba25) // fcvtms v5.4h, v17.4h
CASE(129, 0x4e79ba25) // fcvtms v5.8h, v17.8h
CASE(130, 0x7e79ba25) // fcvtmu h5, h17
CASE(131, 0x2e79ba25) // fcvtmu v5.4h, v17.4h
CASE(132, 0x6e79ba25) // fcvtmu v5.8h, v17.8h
CASE(133, 0x5ef9ba25) // fcvtzs h5, h17
CASE(134, 0x0ef9ba25) // fcvtzs v5.4h, v17.4h
CASE(135, 0x4ef9ba25) // fcvtzs v5.8h, v17.8h
CASE(136, 0x7ef9ba25) // fcvtzu h5, h17
CASE(137, 0x2ef9ba25) // fcvtzu v5.4h, v17.4h
CASE(138, 0x6ef9ba25) // fcvtzu v5.8h, v17.8h
CASE(139, 0x5e79ca25) // fcvtas h5, h17
CASE(140, 0x0e79ca25) // fcvtas v5.4h, v17.4h
CASE(141, 0x4e79ca25) // fcvtas v5.8h, v17.8h
CASE(142, 0x7e79ca25) // fcvtau h5, h17
CASE(143, 0x2e79ca25) // fcvtau v5.4h, v17.4h
CASE(144, 0x6e79ca25) // fcvtau v5.8h, v17.8h
CASE(145, 0x5e79da25) // scvtf h5, h17
CASE(146, 0x0e79da25) // scvtf v5.4h, v17.4h
CASE(147, 0x4e79da25) // scvtf v5.8h, v17.8h
CASE(148, 0x7e79da25) // ucvtf h5, h17
CASE(149, 0x2e79da25) // ucvtf v5.4h, v17.4h
CASE(150, 0x6e79da25) // ucvtf v5.8h, v17.8h
CASE(151, 0x5ef9fa25) // frecpx h5, h17
CASE(152, 0x1ee04225) // fmov h5, h17
CASE(153, 0x5ef8da25) // fcmeq h5, h17, #0.0
CASE(154, 0x0ef8da25) // fcmeq v5.4h, v17.4h, #0.0
CASE(155, 0x4ef8da25) // fcmeq v5.8h, v17.8h, #0.0
CASE(156, 0x7ef8ca25) // fcmge h5, h17, #0.0
CASE(157, 0x2ef8ca25) // fcmge v5.4h, v17.4h, #0.0
CASE(158, 0x6ef8ca25) // fcmge v5.8h, v17.8h, #0.0
CASE(159, 0x5ef8ca25) // fcmgt h5, h17, #0.0
CASE(160, 0x0ef8ca25) // fcmgt v5.4h, v17.4h, #0.0
CASE(161, 0x4ef8ca25) // fcmgt v5.8h, v17.8h, #0.0
CASE(162, 0x7ef8da25) // fcmle h5, h17, #0.0
CASE(163, 0x2ef8da25) // fcmle v5.4h, v17.4h, #0.0
CASE(164, 0x6ef8da25) // fcmle v5.8h, v17.8h, #0.0
CASE(165, 0x5ef8ea25) // fcmlt h5, h17, #0.0
CASE(166, 0x0ef8ea25) // fcmlt v5.4h, v17.4h, #0.0
CASE(167, 0x4ef8ea25) // fcmlt v5.8h, v17.8h, #0.0
CASE(168, 0x5f0d9225) // fmul h5, h17, v13.h[0]
CASE(169, 0x5f3d9225) // fmul h5, h17, v13.h[3]
CASE(170, 0x5f2d9a25) // fmul h5, h17, v13.h[6]
CASE(171, 0x0f1d9225) // fmul v5.4h, v17.4h, v13.h[1]
CASE(172, 0x0f2d9225) // fmul v5.4h, v17.4h, v13.h[2]
CASE(173, 0x0f3d9a25) // fmul v5.4h, v17.4h, v13.h[7]
CASE(174, 0x4f1d9225) // fmul v5.8h, v17.8h, v13.h[1]
CASE(175, 0x4f2d9225) // fmul v5.8h, v17.8h, v13.h[2]
CASE(176, 0x4f3d9a25) // fmul v5.8h, v17.8h, v13.h[7]
CASE(177, 0x7f0d9225) // fmulx h5, h17, v13.h[0]
CASE(178, 0x7f3d9225) // fmulx h5, h17, v13.h[3]
CASE(179, 0x7f2d9a25) // fmulx h5, h17, v13.h[6]
CASE(180, 0x2f1d9225) // fmulx v5.4h, v17.4h, v13.h[1]
CASE(181, 0x2f2d9225) // fmulx v5.4h, v17.4h, v13.h[2]
CASE(182, 0x2f3d9a25) // fmulx v5.4h, v17.4h, v13.h[7]
CASE(183, 0x6f1d9225) // fmulx v5.8h, v17.8h, v13.h[1]
CASE(184, 0x6f2d9225) // fmulx v5.8h, v17.8h, v13.h[2]
CASE(185, 0x6f3d9a25) // fmulx v5.8h, v17.8h, v13.h[7]
CASE(186, 0x5f0d1225) // fmla h5, h17, v13.h[0]
CASE(187, 0x5f3d1225) // fmla h5, h17, v13.h[3]
CASE(188, 0x5f2d1a25) // fmla h5, h17, v13.h[6]
CASE(189, 0x0f1d1225) // fmla v5.4h, v17.4h, v13.h[1]
CASE(190, 0x0f2d1225) // fmla v5.4h, v17.4h, v13.h[2]
CASE(191, 0x0f3d1a25) // fmla v5.4h, v17.4h, v13.h[7]
CASE(192, 0x4f1d1225) // fmla v5.8h, v17.8h, v13.h[1]
CASE(193, 0x4f2d1225) // fmla v5.8h, v17.8h, v13.h[2]
CASE(194, 0x4f3d1a25) // fmla v5.8h, v17.8h, v13.h[7]
CASE(195, 0x5f0d5225) // fmls h5, h17, v13.h[0]
CASE(196, 0x5f3d5225) // fmls h5, h17, v13.h[3]
CASE(197, 0x5f2d5a25) // fmls h5, h17, v13.h[6]
CASE(198, 0x0f1d5225) // fmls v5.4h, v17.4h, v13.h[1]
CASE(199, 0x0f2d5225) // fmls v5.4h, v17.4h, v13.h[2]
CASE(200, 0x0f3d5a25) // fmls v5.4h, v17.4h, v13.h[7]
CASE(201, 0x4f1d5225) // fmls v5.8h, v17.8h, v13.h[1]
CASE(202, 0x4f2d5225) // fmls v5.8h, v17.8h, v13.h[2]
CASE(203, 0x4f3d5a25) // fmls v5.8h, v17.8h, v13.h[7]
CASE(204, 0x2e5dc625) // fcmla v5.4h, v17.4h, v29.4h, #0
CASE(205, 0x2f5d1225) // fcmla v5.4h, v17.4h, v29.h[0], #0
CASE(206, 0x2f7d1225) // fcmla v5.4h, v17.4h, v29.h[1], #0
CASE(207, 0x2e5dce25) // fcmla v5.4h, v17.4h, v29.4h, #90
CASE(208, 0x2f5d3225) // fcmla v5.4h, v17.4h, v29.h[0], #90
CASE(209, 0x2f7d3225) // fcmla v5.4h, v17.4h, v29.h[1], #90
CASE(210, 0x2e5dd625) // fcmla v5.4h, v17.4h, v29.4h, #180
CASE(211, 0x2f5d5225) // fcmla v5.4h, v17.4h, v29.h[0], #180
CASE(212, 0x2f7d5225) // fcmla v5.4h, v17.4h, v29.h[1], #180
CASE(213, 0x2e5dde25) // fcmla v5.4h, v17.4h, v29.4h, #270
CASE(214, 0x2f5d7225) // fcmla v5.4h, v17.4h, v29.h[0], #270
CASE(215, 0x2f7d7225) // fcmla v5.4h, v17.4h, v29.h[1], #270
CASE(216, 0x2e5de625) // fcadd v5.4h, v17.4h, v29.4h, #90
CASE(217, 0x2e5df625) // fcadd v5.4h, v17.4h, v29.4h, #270
CASE(218, 0x6e5dc625) // fcmla v5.8h, v17.8h, v29.8h, #0
CASE(219, 0x6f5d1225) // fcmla v5.8h, v17.8h, v29.h[0], #0
CASE(220, 0x6f7d1225) // fcmla v5.8h, v17.8h, v29.h[1], #0
CASE(221, 0x6f5d1a25) // fcmla v5.8h, v17.8h, v29.h[2], #0
CASE(222, 0x6f7d1a25) // fcmla v5.8h, v17.8h, v29.h[3], #0
CASE(223, 0x6e5dce25) // fcmla v5.8h, v17.8h, v29.8h, #90
CASE(224, 0x6f5d3225) // fcmla v5.8h, v17.8h, v29.h[0], #90
CASE(225, 0x6f7d3225) // fcmla v5.8h, v17.8h, v29.h[1], #90
CASE(226, 0x6f5d3a25) // fcmla v5.8h, v17.8h, v29.h[2], #90
CASE(227, 0x6f7d3a25) // fcmla v5.8h, v17.8h, v29.h[3], #90
CASE(228, 0x6e5dd625) // fcmla v5.8h, v17.8h, v29.8h, #180
CASE(229, 0x6f5d5225) // fcmla v5.8h, v17.8h, v29.h[0], #180
CASE(230, 0x6f7d5225) // fcmla v5.8h, v17.8h, v29.h[1], #180
CASE(231, 0x6f5d5a25) // fcmla v5.8h, v17.8h, v29.h[2], #180
CASE(232, 0x6f7d5a25) // fcmla v5.8h, v17.8h, v29.h[3], #180
CASE(233, 0x6e5dde25) // fcmla v5.8h, v17.8h, v29.8h, #270
CASE(234, 0x6f5d7225) // fcmla v5.8h, v17.8h, v29.h[0], #270
CASE(235, 0x6f7d7225) // fcmla v5.8h, v17.8h, v29.h[1], #270
CASE(236, 0x6f5d7a25) // fcmla v5.8h, v17.8h, v29.h[2], #270
CASE(237, 0x6f7d7a25) // fcmla v5.8h, v17.8h, v29.h[3], #270
CASE(238, 0x6e5de625) // fcadd v5.8h, v17.8h, v29.8h, #90
CASE(239, 0x6e5df625) // fcadd v5.8h, v17.8h, v29.8h, #270
CASE(240, 0x5f1ffe25) // fcvtzs h5, h17, #1
CASE(241, 0x0f1ffe25) // fcvtzs v5.4h, v17.4h, #1
CASE(242, 0x4f1ffe25) // fcvtzs v5.8h, v17.8h, #1
CASE(243, 0x5f1efe25) // fcvtzs h5, h17, #2
CASE(244, 0x0f1efe25) // fcvtzs v5.4h, v17.4h, #2
CASE(245, 0x4f1efe25) // fcvtzs v5.8h, v17.8h, #2
CASE(246, 0x5f19fe25) // fcvtzs h5, h17, #7
CASE(247, 0x0f19fe25) // fcvtzs v5.4h, v17.4h, #7
CASE(248, 0x4f19fe25) // fcvtzs v5.8h, v17.8h, #7
CASE(249, 0x5f15fe25) // fcvtzs h5, h17, #11
CASE(250, 0x0f15fe25) // fcvtzs v5.4h, v17.4h, #11
CASE(251, 0x4f15fe25) // fcvtzs v5.8h, v17.8h, #11
CASE(252, 0x5f11fe25) // fcvtzs h5, h17, #15
CASE(253, 0x0f11fe25) // fcvtzs v5.4h, v17.4h, #15
CASE(254, 0x4f11fe25) // fcvtzs v5.8h, v17.8h, #15
CASE(255, 0x5f10fe25) // fcvtzs h5, h17, #16
CASE(256, 0x0f10fe25) // fcvtzs v5.4h, v17.4h, #16
CASE(257, 0x4f10fe25) // fcvtzs v5.8h, v17.8h, #16
CASE(258, 0x7f1ffe25) // fcvtzu h5, h17, #1
CASE(259, 0x2f1ffe25) // fcvtzu v5.4h, v17.4h, #1
CASE(260, 0x6f1ffe25) // fcvtzu v5.8h, v17.8h, #1
CASE(261, 0x7f1efe25) // fcvtzu h5, h17, #2
CASE(262, 0x2f1efe25) // fcvtzu v5.4h, v17.4h, #2
CASE(263, 0x6f1efe25) // fcvtzu v5.8h, v17.8h, #2
CASE(264, 0x7f19fe25) // fcvtzu h5, h17, #7
CASE(265, 0x2f19fe25) // fcvtzu v5.4h, v17.4h, #7
CASE(266, 0x6f19fe25) // fcvtzu v5.8h, v17.8h, #7
CASE(267, 0x7f15fe25) // fcvtzu h5, h17, #11
CASE(268, 0x2f15fe25) // fcvtzu v5.4h, v17.4h, #11
CASE(269, 0x6f15fe25) // fcvtzu v5.8h, v17.8h, #11
CASE(270, 0x7f11fe25) // fcvtzu h5, h17, #15
CASE(271, 0x2f11fe25) // fcvtzu v5.4h, v17.4h, #15
CASE(272, 0x6f11fe25) // fcvtzu v5.8h, v17.8h, #15
CASE(273, 0x7f10fe25) // fcvtzu h5, h17, #16
CASE(274, 0x2f10fe25) // fcvtzu v5.4h, v17.4h, #16
CASE(275, 0x6f10fe25) // fcvtzu v5.8h, v17.8h, #16
CASE(276, 0x5f1fe625) // scvtf h5, h17, #1
CASE(277, 0x0f1fe625) // scvtf v5.4h, v17.4h, #1
CASE(278, 0x4f1fe625) // scvtf v5.8h, v17.8h, #1
CASE(279, 0x5f1ee625) // scvtf h5, h17, #2
CASE(280, 0x0f1ee625) // scvtf v5.4h, v17.4h, #2
CASE(281, 0x4f1ee625) // scvtf v5.8h, v17.8h, #2
CASE(282, 0x5f19e625) // scvtf h5, h17, #7
CASE(283, 0x0f19e625) // scvtf v5.4h, v17.4h, #7
CASE(284, 0x4f19e625) // scvtf v5.8h, v17.8h, #7
CASE(285, 0x5f15e625) // scvtf h5, h17, #11
CASE(286, 0x0f15e625) // scvtf v5.4h, v17.4h, #11
CASE(287, 0x4f15e625) // scvtf v5.8h, v17.8h, #11
CASE(288, 0x5f11e625) // scvtf h5, h17, #15
CASE(289, 0x0f11e625) // scvtf v5.4h, v17.4h, #15
CASE(290, 0x4f11e625) // scvtf v5.8h, v17.8h, #15
CASE(291, 0x5f10e625) // scvtf h5, h17, #16
CASE(292, 0x0f10e625) // scvtf v5.4h, v17.4h, #16
CASE(293, 0x4f10e625) // scvtf v5.8h, v17.8h, #16
CASE(294, 0x7f1fe625) // ucvtf h5, h17, #1
CASE(295, 0x2f1fe625) // ucvtf v5.4h, v17.4h, #1
CASE(296, 0x6f1fe625) // ucvtf v5.8h, v17.8h, #1
CASE(297, 0x7f1ee625) // ucvtf h5, h17, #2
CASE(298, 0x2f1ee625) // ucvtf v5.4h, v17.4h, #2
CASE(299, 0x6f1ee625) // ucvtf v5.8h, v17.8h, #2
CASE(300, 0x7f19e625) // ucvtf h5, h17, #7
CASE(301, 0x2f19e625) // ucvtf v5.4h, v17.4h, #7
CASE(302, 0x6f19e625) // ucvtf v5.8h, v17.8h, #7
CASE(303, 0x7f15e625) // ucvtf h5, h17, #11
CASE(304, 0x2f15e625) // ucvtf v5.4h, v17.4h, #11
CASE(305, 0x6f15e625) // ucvtf v5.8h, v17.8h, #11
CASE(306, 0x7f11e625) // ucvtf h5, h17, #15
CASE(307, 0x2f11e625) // ucvtf v5.4h, v17.4h, #15
CASE(308, 0x6f11e625) // ucvtf v5.8h, v17.8h, #15
CASE(309, 0x7f10e625) // ucvtf h5, h17, #16
CASE(310, 0x2f10e625) // ucvtf v5.4h, v17.4h, #16
CASE(311, 0x6f10e625) // ucvtf v5.8h, v17.8h, #16
CASE(312, 0x1fdd5625) // fmadd h5, h17, h29, h21
CASE(313, 0x1fddd625) // fmsub h5, h17, h29, h21
CASE(314, 0x1ffd5625) // fnmadd h5, h17, h29, h21
CASE(315, 0x1ffdd625) // fnmsub h5, h17, h29, h21
CASE(316, 0x1fd114a5) // fmadd h5, h5, h17, h5
CASE(317, 0x4e451625) // fadd v5.8h, v17.8h, v5.8h
CASE(318, 0x6e513ca5) // fdiv v5.8h, v5.8h, v17.8h
CASE(319, 0x1efd2220) // fcmp h17, h29
CASE(320, 0x1efd2230) // fcmpe h17, h29
CASE(321, 0x1ee02228) // fcmp h17, #0.0
CASE(322, 0x1ee02238) // fcmpe h17, #0.0
CASE(323, 0x1efd1625) // fccmp h17, h29, #5, ne
CASE(324, 0x1efd463a) // fccmpe h17, h29, #10, mi
CASE(325, 0x1efdc620) // fccmp h17, h29, #0, gt
CASE(326, 0x1efd663f) // fccmpe h17, h29, #15, vs
CASE(327, 0x1efd1e25) // fcsel h5, h17, h29, ne
CASE(328, 0x1efdae25) // fcsel h5, h17, h29, ge
CASE(329, 0x1e3d1e25) // fcsel s5, s17, s29, ne
CASE(330, 0x1e7d4e25) // fcsel d5, d17, d29, mi
CASE(331, 0x1ee00229) // fcvtns w9, h17
CASE(332, 0x9ee00229) // fcvtns x9, h17
CASE(333, 0x1ee10229) // fcvtnu w9, h17
CASE(334, 0x9ee10229) // fcvtnu x9, h17
CASE(335, 0x1ee80229) // fcvtps w9, h17
CASE(336, 0x9ee80229) // fcvtps x9, h17
CASE(337, 0x1ee90229) // fcvtpu w9, h17
CASE(338, 0x9ee90229) // fcvtpu x9, h17
CASE(339, 0x1ef00229) // fcvtms w9, h17
CASE(340, 0x9ef00229) // fcvtms x9, h17
CASE(341, 0x1ef10229) // fcvtmu w9, h17
CASE(342, 0x9ef10229) // fcvtmu x9, h17
CASE(343, 0x1ef80229) // fcvtzs w9, h17
CASE(344, 0x9ef80229) // fcvtzs x9, h17
CASE(345, 0x1ef90229) // fcvtzu w9, h17
CASE(346, 0x9ef90229) // fcvtzu x9, h17
CASE(347, 0x1ee40229) // fcvtas w9, h17
CASE(348, 0x9ee40229) // fcvtas x9, h17
CASE(349, 0x1ee50229) // fcvtau w9, h17
CASE(350, 0x9ee50229) // fcvtau x9, h17
CASE(351, 0x1ef8023f) // fcvtzs wzr, h17
CASE(352, 0x9ef9023f) // fcvtzu xzr, h17
CASE(353, 0x1ed8fe29) // fcvtzs w9, h17, #1
CASE(354, 0x1ed8de29) // fcvtzs w9, h17, #9
CASE(355, 0x1ed8be29) // fcvtzs w9, h17, #17
CASE(356, 0x1ed88229) // fcvtzs w9, h17, #32
CASE(357, 0x9ed8fe29) // fcvtzs x9, h17, #1
CASE(358, 0x9ed88a29) // fcvtzs x9, h17, #30
CASE(359, 0x9ed84229) // fcvtzs x9, h17, #48
CASE(360, 0x9ed80229) // fcvtzs x9, h17, #64
CASE(361, 0x1ed9fe29) // fcvtzu w9, h17, #1
CASE(362, 0x1ed9de29) // fcvtzu w9, h17, #9
CASE(363, 0x1ed9be29) // fcvtzu w9, h17, #17
CASE(364, 0x1ed98229) // fcvtzu w9, h17, #32
CASE(365, 0x9ed9fe29) // fcvtzu x9, h17, #1
CASE(366, 0x9ed98a29) // fcvtzu x9, h17, #30
CASE(367, 0x9ed94229) // fcvtzu x9, h17, #48
CASE(368, 0x9ed90229) // fcvtzu x9, h17, #64
CASE(369, 0x1ee20145) // scvtf h5, w10
CASE(370, 0x9ee20145) // scvtf h5, x10
CASE(371, 0x1ee203e5) // scvtf h5, wzr
CASE(372, 0x9ee203e5) // scvtf h5, xzr
CASE(373, 0x1ec2fd45) // scvtf h5, w10, #1
CASE(374, 0x1ec2dd45) // scvtf h5, w10, #9
CASE(375, 0x1ec2bd45) // scvtf h5, w10, #17
CASE(376, 0x1ec28145) // scvtf h5, w10, #32
CASE(377, 0x9ec2fd45) // scvtf h5, x10, #1
CASE(378, 0x9ec28945) // scvtf h5, x10, #30
CASE(379, 0x9ec24145) // scvtf h5, x10, #48
CASE(380, 0x9ec23945) // scvtf h5, x10, #50
CASE(381, 0x9ec20145) // scvtf h5, x10, #64
CASE(382, 0x1ee30145) // ucvtf h5, w10
CASE(383, 0x9ee30145) // ucvtf h5, x10
CASE(384, 0x1ee303e5) // ucvtf h5, wzr
CASE(385, 0x9ee303e5) // ucvtf h5, xzr
CASE(386, 0x1ec3fd45) // ucvtf h5, w10, #1
CASE(387, 0x1ec3dd45) // ucvtf h5, w10, #9
CASE(388, 0x1ec3bd45) // ucvtf h5, w10, #17
CASE(389, 0x1ec38145) // ucvtf h5, w10, #32
CASE(390, 0x9ec3fd45) // ucvtf h5, x10, #1
CASE(391, 0x9ec38945) // ucvtf h5, x10, #30
CASE(392, 0x9ec34145) // ucvtf h5, x10, #48
CASE(393, 0x9ec33945) // ucvtf h5, x10, #50
CASE(394, 0x9ec30145) // ucvtf h5, x10, #64
CASE(395, 0x1ee60229) // fmov w9, h17
CASE(396, 0x9ee60229) // fmov x9, h17
CASE(397, 0x1ee6023f) // fmov wzr, h17
CASE(398, 0x1ee70145) // fmov h5, w10
CASE(399, 0x9ee70145) // fmov h5, x10
CASE(400, 0x9ee703e5) // fmov h5, xzr
CASE(401, 0x1eee1005) // fmov h5, #1.0
CASE(402, 0x1ef83005) // fmov h5, #-0.1328125
CASE(403, 0x1ee7f005) // fmov h5, #31.0
CASE(404, 0x0f04fc85) // fmov v5.4h, #-2.5
CASE(405, 0x4f02fd05) // fmov v5.8h, #0.1875
CASE(406, 0x1e18fe29) // fcvtzs w9, s17, #1
CASE(407, 0x1e188a29) // fcvtzs w9, s17, #30
CASE(408, 0x9e180229) // fcvtzs x9, s17, #64
CASE(409, 0x9e58fe29) // fcvtzs x9, d17, #1
CASE(410, 0x9e580229) // fcvtzs x9, d17, #64
CASE(411, 0x1e58b229) // fcvtzs w9, d17, #20
CASE(412, 0x0f3ffe25) // fcvtzs v5.2s, v17.2s, #1
CASE(413, 0x4f20fe25) // fcvtzs v5.4s, v17.4s, #32
CASE(414, 0x4f40fe25) // fcvtzs v5.2d, v17.2d, #64
CASE(415, 0x4f7dfe25) // fcvtzs v5.2d, v17.2d, #3
CASE(416, 0x5f21fe25) // fcvtzs s5, s17, #31
CASE(417, 0x5f58fe25) // fcvtzs d5, d17, #40
CASE(418, 0x1e19fe29) // fcvtzu w9, s17, #1
CASE(419, 0x1e198a29) // fcvtzu w9, s17, #30
CASE(420, 0x9e190229) // fcvtzu x9, s17, #64
CASE(421, 0x9e59fe29) // fcvtzu x9, d17, #1
CASE(422, 0x9e590229) // fcvtzu x9, d17, #64
CASE(423, 0x1e59b229) // fcvtzu w9, d17, #20
CASE(424, 0x2f3ffe25) // fcvtzu v5.2s, v17.2s, #1
CASE(425, 0x6f20fe25) // fcvtzu v5.4s, v17.4s, #32
CASE(426, 0x6f40fe25) // fcvtzu v5.2d, v17.2d, #64
CASE(427, 0x6f7dfe25) // fcvtzu v5.2d, v17.2d, #3
CASE(428, 0x7f21fe25) // fcvtzu s5, s17, #31
CASE(429, 0x7f58fe25) // fcvtzu d5, d17, #40
CASE(430, 0x1e028145) // scvtf s5, w10, #32
CASE(431, 0x9e020145) // scvtf s5, x10, #64
CASE(432, 0x9e427d45) // scvtf d5, x10, #33
CASE(433, 0x4f2fe625) // scvtf v5.4s, v17.4s, #17
CASE(434, 0x4f40e625) // scvtf v5.2d, v17.2d, #64
CASE(435, 0x5f3be625) // scvtf s5, s17, #5
CASE(436, 0x5f40e625) // scvtf d5, d17, #64
CASE(437, 0x1e038145) // ucvtf s5, w10, #32
CASE(438, 0x9e030145) // ucvtf s5, x10, #64
CASE(439, 0x9e437d45) // ucvtf d5, x10, #33
CASE(440, 0x6f2fe625) // ucvtf v5.4s, v17.4s, #17
CASE(441, 0x6f40e625) // ucvtf v5.2d, v17.2d, #64
CASE(442, 0x7f3be625) // ucvtf s5, s17, #5
CASE(443, 0x7f40e625) // ucvtf d5, d17, #64

static const struct { case_fn fn; const char *name; uint64_t want; } cases[] = {
    {case_0, "fadd h5, h17, h29", 0xbd1fc30688baeff6ull},
    {case_1, "fsub h5, h17, h29", 0x3f58ebf8ab548e83ull},
    {case_2, "fmul h5, h17, h29", 0x6e57b58a3358a439ull},
    {case_3, "fdiv h5, h17, h29", 0x46927e00ae6d0bf5ull},
    {case_4, "fnmul h5, h17, h29", 0x2ecfb28487986685ull},
    {case_5, "fmax h5, h17, h29", 0x9b3a92a568a46d33ull},
    {case_6, "fmin h5, h17, h29", 0x62e5a475a5a1e921ull},
    {case_7, "fmaxnm h5, h17, h29", 0xc128ea07e8e393edull},
    {case_8, "fminnm h5, h17, h29", 0xa3296630d9a147d4ull},
    {case_9, "fmulx h5, h17, h29", 0x7134a2597a9cbba9ull},
    {case_10, "fabd h5, h17, h29", 0xd1cbe0fa09580607ull},
    {case_11, "fcmeq h5, h17, h29", 0x1f095f78b6281a7bull},
    {case_12, "fcmge h5, h17, h29", 0x31d43835e194d8ddull},
    {case_13, "fcmgt h5, h17, h29", 0xf2ce303a87d60408ull},
    {case_14, "facge h5, h17, h29", 0x9b67e93051e67dd0ull},
    {case_15, "facgt h5, h17, h29", 0x1cf4310abdfc0bc9ull},
    {case_16, "frecps h5, h17, h29", 0xbf37d4977062d32full},
    {case_17, "frsqrts h5, h17, h29", 0xbf82a717f21faa99ull},
    {case_18, "fadd v5.4h, v17.4h, v29.4h", 0xc77ca02c55b50c0eull},
    {case_19, "fadd v5.8h, v17.8h, v29.8h", 0x94e2309083239aa5ull},
    {case_20, "fsub v5.4h, v17.4h, v29.4h", 0x32f763a5db7ad563ull},
    {case_21, "fsub v5.8h, v17.8h, v29.8h", 0x0feb314b809bed90ull},
    {case_22, "fmul v5.4h, v17.4h, v29.4h", 0x527174d8dac6a915ull},
    {case_23, "fmul v5.8h, v17.8h, v29.8h", 0x9b2f1f1507426cc1ull},
    {case_24, "fdiv v5.4h, v17.4h, v29.4h", 0xcd4e1150a5d2da4bull},
    {case_25, "fdiv v5.8h, v17.8h, v29.8h", 0x9e063ff125d599adull},
    {case_26, "fmax v5.4h, v17.4h, v29.4h", 0x4f36168244d658ceull},
    {case_27, "fmax v5.8h, v17.8h, v29.8h", 0xe23c1d8ba1f93603ull},
    {case_28, "fmin v5.4h, v17.4h, v29.4h", 0x00ab12cc9f1ee95dull},
    {case_29, "fmin v5.8h, v17.8h, v29.8h", 0x6da30b811134be66ull},
    {case_30, "fmaxnm v5.4h, v17.4h, v29.4h", 0xb2ab1845350f2f1eull},
    {case_31, "fmaxnm v5.8h, v17.8h, v29.8h", 0xe9c035495ecced19ull},
    {case_32, "fminnm v5.4h, v17.4h, v29.4h", 0xf3fefe3fbbb3384full},
    {case_33, "fminnm v5.8h, v17.8h, v29.8h", 0x21c45a51df681cf9ull},
    {case_34, "fmulx v5.4h, v17.4h, v29.4h", 0x542dead72e232a2aull},
    {case_35, "fmulx v5.8h, v17.8h, v29.8h", 0x97caadabb84c3dd7ull},
    {case_36, "fabd v5.4h, v17.4h, v29.4h", 0xb106f9dbef3445c9ull},
    {case_37, "fabd v5.8h, v17.8h, v29.8h", 0x81aeb205e693f096ull},
    {case_38, "fcmeq v5.4h, v17.4h, v29.4h", 0xbe18ceedb424e433ull},
    {case_39, "fcmeq v5.8h, v17.8h, v29.8h", 0x6a196227d05d2033ull},
    {case_40, "fcmge v5.4h, v17.4h, v29.4h", 0x3c1040c1a563a198ull},
    {case_41, "fcmge v5.8h, v17.8h, v29.8h", 0xd21f570f83e30883ull},
    {case_42, "fcmgt v5.4h, v17.4h, v29.4h", 0xd28b4df5821c521bull},
    {case_43, "fcmgt v5.8h, v17.8h, v29.8h", 0xa451c8aff7d09417ull},
    {case_44, "facge v5.4h, v17.4h, v29.4h", 0x85f88cc4af02a295ull},
    {case_45, "facge v5.8h, v17.8h, v29.8h", 0xe6bd825d250bcb96ull},
    {case_46, "facgt v5.4h, v17.4h, v29.4h", 0x96a872a958535258ull},
    {case_47, "facgt v5.8h, v17.8h, v29.8h", 0x214610e3d5235fa7ull},
    {case_48, "frecps v5.4h, v17.4h, v29.4h", 0x8a58b031af213355ull},
    {case_49, "frecps v5.8h, v17.8h, v29.8h", 0x21cb690b739b21aeull},
    {case_50, "frsqrts v5.4h, v17.4h, v29.4h", 0x93b038e7a00b02deull},
    {case_51, "frsqrts v5.8h, v17.8h, v29.8h", 0xde567e4c52f987f4ull},
    {case_52, "faddp v5.4h, v17.4h, v29.4h", 0x3d76472d48440ba6ull},
    {case_53, "faddp v5.8h, v17.8h, v29.8h", 0xdb9ae40df123f38aull},
    {case_54, "fmaxp v5.4h, v17.4h, v29.4h", 0x586bfb3451e1f867ull},
    {case_55, "fmaxp v5.8h, v17.8h, v29.8h", 0x25f11323edf1acc8ull},
    {case_56, "fminp v5.4h, v17.4h, v29.4h", 0x4dd400ab8ac9caf5ull},
    {case_57, "fminp v5.8h, v17.8h, v29.8h", 0x39d255f7f3a6f0e5ull},
    {case_58, "fmaxnmp v5.4h, v17.4h, v29.4h", 0x92fc5c52d240c90cull},
    {case_59, "fmaxnmp v5.8h, v17.8h, v29.8h", 0x56fc5df94a343347ull},
    {case_60, "fminnmp v5.4h, v17.4h, v29.4h", 0x9bce8dae5fe859e8ull},
    {case_61, "fminnmp v5.8h, v17.8h, v29.8h", 0xddb8655ae9fe236eull},
    {case_62, "fmla v5.4h, v17.4h, v29.4h", 0xb9c23098b7f65d97ull},
    {case_63, "fmla v5.8h, v17.8h, v29.8h", 0x7dfa2c10ae429432ull},
    {case_64, "fmls v5.4h, v17.4h, v29.4h", 0x5632ee15b4bc2f77ull},
    {case_65, "fmls v5.8h, v17.8h, v29.8h", 0x18b9792e84440c1eull},
    {case_66, "faddp h5, v17.2h", 0x4aa825718e4b0ec6ull},
    {case_67, "fmaxp h5, v17.2h", 0xb129dcc9276a9390ull},
    {case_68, "fminp h5, v17.2h", 0xa8170d79fc9fe499ull},
    {case_69, "fmaxnmp h5, v17.2h", 0x3d19b2489ee6c1f3ull},
    {case_70, "fminnmp h5, v17.2h", 0x7c76cb68d999a87cull},
    {case_71, "fmaxv h5, v17.4h", 0x0b1aaad198d235a0ull},
    {case_72, "fmaxv h5, v17.8h", 0x513f0ddd83fff022ull},
    {case_73, "fminv h5, v17.4h", 0x1810cdd8a4c3a26eull},
    {case_74, "fminv h5, v17.8h", 0xba0eb5dc45944d1aull},
    {case_75, "fmaxnmv h5, v17.4h", 0x3ba4d81837cc2376ull},
    {case_76, "fmaxnmv h5, v17.8h", 0x2e159c6b12c0b5bfull},
    {case_77, "fminnmv h5, v17.4h", 0xd7cf8d671ab55deaull},
    {case_78, "fminnmv h5, v17.8h", 0x4ad7c8ed52c5a018ull},
    {case_79, "fsqrt h5, h17", 0x0e39bdcf078cb5c5ull},
    {case_80, "fsqrt v5.4h, v17.4h", 0xfd21d2a9edc4ee5aull},
    {case_81, "fsqrt v5.8h, v17.8h", 0x601eff947edae5c3ull},
    {case_82, "frintn h5, h17", 0xbf261abb120a5f5bull},
    {case_83, "frintn v5.4h, v17.4h", 0x0570ac358aeb7a18ull},
    {case_84, "frintn v5.8h, v17.8h", 0x2ff82183f4b2d43dull},
    {case_85, "frintp h5, h17", 0x2e7ece2ecb1f2a40ull},
    {case_86, "frintp v5.4h, v17.4h", 0xb73977e7f3e2cb39ull},
    {case_87, "frintp v5.8h, v17.8h", 0x5eb18196608348fdull},
    {case_88, "frintm h5, h17", 0x978931dbfbd9e7bfull},
    {case_89, "frintm v5.4h, v17.4h", 0x4bde6c4101ff6d56ull},
    {case_90, "frintm v5.8h, v17.8h", 0x2c681742503009adull},
    {case_91, "frintz h5, h17", 0x635065b24da8e3e1ull},
    {case_92, "frintz v5.4h, v17.4h", 0x9bfb85b7fe05e608ull},
    {case_93, "frintz v5.8h, v17.8h", 0xbb71c116218cd4b4ull},
    {case_94, "frinta h5, h17", 0xc241e006fa545211ull},
    {case_95, "frinta v5.4h, v17.4h", 0x0686ad8241c8846cull},
    {case_96, "frinta v5.8h, v17.8h", 0x8a1dd480198e57fdull},
    {case_97, "frintx h5, h17", 0x18ba5629d15127ceull},
    {case_98, "frintx v5.4h, v17.4h", 0x001fb9db0ead397dull},
    {case_99, "frintx v5.8h, v17.8h", 0xa6e5755820a3a789ull},
    {case_100, "frinti h5, h17", 0x4f636ae1ee51cf79ull},
    {case_101, "frinti v5.4h, v17.4h", 0x49707d68581d3f1bull},
    {case_102, "frinti v5.8h, v17.8h", 0x67330e074f9caf97ull},
    {case_103, "frecpe h5, h17", 0x8a4349db9042d781ull},
    {case_104, "frecpe v5.4h, v17.4h", 0x9f8ba534fd0fb15full},
    {case_105, "frecpe v5.8h, v17.8h", 0x455a6423d943a4f3ull},
    {case_106, "frsqrte h5, h17", 0xb1fa559058fecb00ull},
    {case_107, "frsqrte v5.4h, v17.4h", 0x4812c045ef3db94dull},
    {case_108, "frsqrte v5.8h, v17.8h", 0x7bca9a8c9f22bf7dull},
    {case_109, "fabs h5, h17", 0x1cb32b4b6fc1502bull},
    {case_110, "fabs v5.4h, v17.4h", 0xe0ef78d8656122f3ull},
    {case_111, "fabs v5.8h, v17.8h", 0x96a1649bb553920full},
    {case_112, "fneg h5, h17", 0xd654d1b64de39cb2ull},
    {case_113, "fneg v5.4h, v17.4h", 0x29f93f81ad4ca749ull},
    {case_114, "fneg v5.8h, v17.8h", 0xfa8e6ef74ffb06ddull},
    {case_115, "fcvtns h5, h17", 0xe34c81aecbffb8bfull},
    {case_116, "fcvtns v5.4h, v17.4h", 0xe9f42ac73c57e333ull},
    {case_117, "fcvtns v5.8h, v17.8h", 0x2cca44231354e903ull},
    {case_118, "fcvtnu h5, h17", 0x69cd2c41fa246f94ull},
    {case_119, "fcvtnu v5.4h, v17.4h", 0xb8825ac2de4ddc5eull},
    {case_120, "fcvtnu v5.8h, v17.8h", 0x6d7ce81dfcc39fd9ull},
    {case_121, "fcvtps h5, h17", 0xf1afba3c0509b1f9ull},
    {case_122, "fcvtps v5.4h, v17.4h", 0xf23d608318e1bacaull},
    {case_123, "fcvtps v5.8h, v17.8h", 0xb74c024d8465b657ull},
    {case_124, "fcvtpu h5, h17", 0x6979dd9d60c849adull},
    {case_125, "fcvtpu v5.4h, v17.4h", 0xbb2898d23857afc8ull},
    {case_126, "fcvtpu v5.8h, v17.8h", 0x8e179ed6b5d00b40ull},
    {case_127, "fcvtms h5, h17", 0x10ad04197b6174daull},
    {case_128, "fcvtms v5.4h, v17.4h", 0xfaf251632202c44dull},
    {case_129, "fcvtms v5.8h, v17.8h", 0x353f97408dcdea8aull},
    {case_130, "fcvtmu h5, h17", 0xad01cacd85eec378ull},
    {case_131, "fcvtmu v5.4h, v17.4h", 0x6a6d8211c3425ecaull},
    {case_132, "fcvtmu v5.8h, v17.8h", 0x124deec3c469c9ffull},
    {case_133, "fcvtzs h5, h17", 0xe2c7d56171d683cbull},
    {case_134, "fcvtzs v5.4h, v17.4h", 0x62689b8adc7a0cdbull},
    {case_135, "fcvtzs v5.8h, v17.8h", 0x600c6db5edd4a2d5ull},
    {case_136, "fcvtzu h5, h17", 0x5862aa4fad0a2c9eull},
    {case_137, "fcvtzu v5.4h, v17.4h", 0x52ed140508d0d02full},
    {case_138, "fcvtzu v5.8h, v17.8h", 0x97988888442d33bfull},
    {case_139, "fcvtas h5, h17", 0x934d6a8e72cf3c5eull},
    {case_140, "fcvtas v5.4h, v17.4h", 0x7f309de45f98525eull},
    {case_141, "fcvtas v5.8h, v17.8h", 0x09e32853551de87cull},
    {case_142, "fcvtau h5, h17", 0x18b5fe07a3cfb9d5ull},
    {case_143, "fcvtau v5.4h, v17.4h", 0xf781a68c6e85789dull},
    {case_144, "fcvtau v5.8h, v17.8h", 0x7ad7f2a662bb1ce9ull},
    {case_145, "scvtf h5, h17", 0x906326327b2fe78eull},
    {case_146, "scvtf v5.4h, v17.4h", 0x5490c11a5debf33full},
    {case_147, "scvtf v5.8h, v17.8h", 0x260c518d0497a856ull},
    {case_148, "ucvtf h5, h17", 0xfe516aeec92b15b4ull},
    {case_149, "ucvtf v5.4h, v17.4h", 0xe102e5e9f42a7ba0ull},
    {case_150, "ucvtf v5.8h, v17.8h", 0x6f293d3b2b86c053ull},
    {case_151, "frecpx h5, h17", 0x367b0ec71ffed2ebull},
    {case_152, "fmov h5, h17", 0xe0157a5ccf8e775dull},
    {case_153, "fcmeq h5, h17, #0.0", 0x2463f414d09868c7ull},
    {case_154, "fcmeq v5.4h, v17.4h, #0.0", 0x880dcfa23fff9c09ull},
    {case_155, "fcmeq v5.8h, v17.8h, #0.0", 0xdfac393c7fa98792ull},
    {case_156, "fcmge h5, h17, #0.0", 0x747578ed507ef009ull},
    {case_157, "fcmge v5.4h, v17.4h, #0.0", 0x521c1c293200c365ull},
    {case_158, "fcmge v5.8h, v17.8h, #0.0", 0x30a1de38509a2f90ull},
    {case_159, "fcmgt h5, h17, #0.0", 0xbcbdaecb4cae4ed6ull},
    {case_160, "fcmgt v5.4h, v17.4h, #0.0", 0xbd5bed1651f69141ull},
    {case_161, "fcmgt v5.8h, v17.8h, #0.0", 0x41153e66f53a8888ull},
    {case_162, "fcmle h5, h17, #0.0", 0xd01a73ce615dcf4cull},
    {case_163, "fcmle v5.4h, v17.4h, #0.0", 0x859fe48c1e189077ull},
    {case_164, "fcmle v5.8h, v17.8h, #0.0", 0x5c0bedf9aa0c9280ull},
    {case_165, "fcmlt h5, h17, #0.0", 0x74135ac4294b408dull},
    {case_166, "fcmlt v5.4h, v17.4h, #0.0", 0x98b55118629f8246ull},
    {case_167, "fcmlt v5.8h, v17.8h, #0.0", 0x128732b515506014ull},
    {case_168, "fmul h5, h17, v13.h[0]", 0x3e186cbde35078acull},
    {case_169, "fmul h5, h17, v13.h[3]", 0x05f684451f9acec3ull},
    {case_170, "fmul h5, h17, v13.h[6]", 0x62359996c6f6cfcaull},
    {case_171, "fmul v5.4h, v17.4h, v13.h[1]", 0xdf4c2e932f6bc21dull},
    {case_172, "fmul v5.4h, v17.4h, v13.h[2]", 0x71615ebc96e27c2dull},
    {case_173, "fmul v5.4h, v17.4h, v13.h[7]", 0x65c4c0433ee4e0b3ull},
    {case_174, "fmul v5.8h, v17.8h, v13.h[1]", 0xd4a4dc7678f3e1fdull},
    {case_175, "fmul v5.8h, v17.8h, v13.h[2]", 0xcabae25cc1adc63bull},
    {case_176, "fmul v5.8h, v17.8h, v13.h[7]", 0xf50c04f7ab95acc9ull},
    {case_177, "fmulx h5, h17, v13.h[0]", 0x8b675aef4785ad04ull},
    {case_178, "fmulx h5, h17, v13.h[3]", 0xb46f3f552554f048ull},
    {case_179, "fmulx h5, h17, v13.h[6]", 0x87793c4913f9784aull},
    {case_180, "fmulx v5.4h, v17.4h, v13.h[1]", 0x1fd2574fd0177631ull},
    {case_181, "fmulx v5.4h, v17.4h, v13.h[2]", 0x4cfc4d4b3dff92ffull},
    {case_182, "fmulx v5.4h, v17.4h, v13.h[7]", 0x6095354d9a6e59b1ull},
    {case_183, "fmulx v5.8h, v17.8h, v13.h[1]", 0xf73e286cdab950f4ull},
    {case_184, "fmulx v5.8h, v17.8h, v13.h[2]", 0x20a53e10c3339897ull},
    {case_185, "fmulx v5.8h, v17.8h, v13.h[7]", 0x5bf0760990e994a8ull},
    {case_186, "fmla h5, h17, v13.h[0]", 0x3393227cf6bf9365ull},
    {case_187, "fmla h5, h17, v13.h[3]", 0x99a9b555b90223b6ull},
    {case_188, "fmla h5, h17, v13.h[6]", 0x118c010bdbf05d91ull},
    {case_189, "fmla v5.4h, v17.4h, v13.h[1]", 0x877473da636b4512ull},
    {case_190, "fmla v5.4h, v17.4h, v13.h[2]", 0xcf674852cf19a5f3ull},
    {case_191, "fmla v5.4h, v17.4h, v13.h[7]", 0x7934e69d9df5b13full},
    {case_192, "fmla v5.8h, v17.8h, v13.h[1]", 0x693410fef8ecfe32ull},
    {case_193, "fmla v5.8h, v17.8h, v13.h[2]", 0xe3b2defb601e3c49ull},
    {case_194, "fmla v5.8h, v17.8h, v13.h[7]", 0xb502c3c31bb66790ull},
    {case_195, "fmls h5, h17, v13.h[0]", 0x9ce6d64d10681073ull},
    {case_196, "fmls h5, h17, v13.h[3]", 0x4d12dc70c99f72ebull},
    {case_197, "fmls h5, h17, v13.h[6]", 0x2d737b47bb102abdull},
    {case_198, "fmls v5.4h, v17.4h, v13.h[1]", 0xf8fd383235d2e715ull},
    {case_199, "fmls v5.4h, v17.4h, v13.h[2]", 0x6431c0a1d7b2e721ull},
    {case_200, "fmls v5.4h, v17.4h, v13.h[7]", 0x5d5e1dfec185a75dull},
    {case_201, "fmls v5.8h, v17.8h, v13.h[1]", 0xbd4373566ae197e1ull},
    {case_202, "fmls v5.8h, v17.8h, v13.h[2]", 0xebefae04e2e13c9cull},
    {case_203, "fmls v5.8h, v17.8h, v13.h[7]", 0xdf77a49f2b8b4db2ull},
    {case_204, "fcmla v5.4h, v17.4h, v29.4h, #0", 0x34f6b42dbf7adbfbull},
    {case_205, "fcmla v5.4h, v17.4h, v29.h[0], #0", 0x73e05967a4532360ull},
    {case_206, "fcmla v5.4h, v17.4h, v29.h[1], #0", 0x4f5dac9dbfe23f45ull},
    {case_207, "fcmla v5.4h, v17.4h, v29.4h, #90", 0xfea4a879f032db17ull},
    {case_208, "fcmla v5.4h, v17.4h, v29.h[0], #90", 0x02c0571813c16ad5ull},
    {case_209, "fcmla v5.4h, v17.4h, v29.h[1], #90", 0xebfe9dc2f294056bull},
    {case_210, "fcmla v5.4h, v17.4h, v29.4h, #180", 0x8b471eecf34e327eull},
    {case_211, "fcmla v5.4h, v17.4h, v29.h[0], #180", 0x78d3fa7d90a76ab4ull},
    {case_212, "fcmla v5.4h, v17.4h, v29.h[1], #180", 0x7918857b729b0681ull},
    {case_213, "fcmla v5.4h, v17.4h, v29.4h, #270", 0x3dc822d090074c08ull},
    {case_214, "fcmla v5.4h, v17.4h, v29.h[0], #270", 0xb9befd95e66e24b1ull},
    {case_215, "fcmla v5.4h, v17.4h, v29.h[1], #270", 0x4eb2fe59c6f6e444ull},
    {case_216, "fcadd v5.4h, v17.4h, v29.4h, #90", 0x4ee08f0b8f4feb7bull},
    {case_217, "fcadd v5.4h, v17.4h, v29.4h, #270", 0x5780424542117a2dull},
    {case_218, "fcmla v5.8h, v17.8h, v29.8h, #0", 0x6c1a38e9e247c7ebull},
    {case_219, "fcmla v5.8h, v17.8h, v29.h[0], #0", 0x65cabce67d4d9bd7ull},
    {case_220, "fcmla v5.8h, v17.8h, v29.h[1], #0", 0x7a91c5a474588ef4ull},
    {case_221, "fcmla v5.8h, v17.8h, v29.h[2], #0", 0xacdfbe50a62bdd88ull},
    {case_222, "fcmla v5.8h, v17.8h, v29.h[3], #0", 0x3b47cc39baa9c05aull},
    {case_223, "fcmla v5.8h, v17.8h, v29.8h, #90", 0x4491f8efe41fc7d7ull},
    {case_224, "fcmla v5.8h, v17.8h, v29.h[0], #90", 0x375a58ec1614988bull},
    {case_225, "fcmla v5.8h, v17.8h, v29.h[1], #90", 0xb9e4221f2ffdaac2ull},
    {case_226, "fcmla v5.8h, v17.8h, v29.h[2], #90", 0x8f1be06badf47341ull},
    {case_227, "fcmla v5.8h, v17.8h, v29.h[3], #90", 0x312cbc9fa62fc31dull},
    {case_228, "fcmla v5.8h, v17.8h, v29.8h, #180", 0x15d35c29b85a715dull},
    {case_229, "fcmla v5.8h, v17.8h, v29.h[0], #180", 0xef6b2c625a25cf4aull},
    {case_230, "fcmla v5.8h, v17.8h, v29.h[1], #180", 0x21bb14ca1bcdfd98ull},
    {case_231, "fcmla v5.8h, v17.8h, v29.h[2], #180", 0xb3f58a07cc157eb8ull},
    {case_232, "fcmla v5.8h, v17.8h, v29.h[3], #180", 0xd7b5bf33036c6562ull},
    {case_233, "fcmla v5.8h, v17.8h, v29.8h, #270", 0xd2ca545a62618bf8ull},
    {case_234, "fcmla v5.8h, v17.8h, v29.h[0], #270", 0x2d378048f9ebbfc7ull},
    {case_235, "fcmla v5.8h, v17.8h, v29.h[1], #270", 0x06ddb27440749be8ull},
    {case_236, "fcmla v5.8h, v17.8h, v29.h[2], #270", 0xb4cbefd34134a6d6ull},
    {case_237, "fcmla v5.8h, v17.8h, v29.h[3], #270", 0x076aa1327d82589full},
    {case_238, "fcadd v5.8h, v17.8h, v29.8h, #90", 0x9237fc67c8f67637ull},
    {case_239, "fcadd v5.8h, v17.8h, v29.8h, #270", 0x93bffbea267d4964ull},
    {case_240, "fcvtzs h5, h17, #1", 0x0576cd12a7a8ea5dull},
    {case_241, "fcvtzs v5.4h, v17.4h, #1", 0xb9467c8eed3fce80ull},
    {case_242, "fcvtzs v5.8h, v17.8h, #1", 0x4f8f8540c2629b0full},
    {case_243, "fcvtzs h5, h17, #2", 0x607c742d47b61eebull},
    {case_244, "fcvtzs v5.4h, v17.4h, #2", 0xf49065851abd3835ull},
    {case_245, "fcvtzs v5.8h, v17.8h, #2", 0x334ab5336cb712b5ull},
    {case_246, "fcvtzs h5, h17, #7", 0xfc83d71574f588efull},
    {case_247, "fcvtzs v5.4h, v17.4h, #7", 0xa023d2070bc4b510ull},
    {case_248, "fcvtzs v5.8h, v17.8h, #7", 0x9b463800c24f5c8dull},
    {case_249, "fcvtzs h5, h17, #11", 0x3f198f956281b822ull},
    {case_250, "fcvtzs v5.4h, v17.4h, #11", 0x8ce369089bc93ab9ull},
    {case_251, "fcvtzs v5.8h, v17.8h, #11", 0xf33888dcaaf0241aull},
    {case_252, "fcvtzs h5, h17, #15", 0xbc8c5158b2453493ull},
    {case_253, "fcvtzs v5.4h, v17.4h, #15", 0xd954d0cac04c9663ull},
    {case_254, "fcvtzs v5.8h, v17.8h, #15", 0xde85490893a1fa2aull},
    {case_255, "fcvtzs h5, h17, #16", 0x54a6c7d35f67f7c3ull},
    {case_256, "fcvtzs v5.4h, v17.4h, #16", 0x3fa2d59f26269a0dull},
    {case_257, "fcvtzs v5.8h, v17.8h, #16", 0x5474b10243ce0236ull},
    {case_258, "fcvtzu h5, h17, #1", 0x56f45e1b6f2e2cddull},
    {case_259, "fcvtzu v5.4h, v17.4h, #1", 0x97272ed6236982fdull},
    {case_260, "fcvtzu v5.8h, v17.8h, #1", 0x3318c5bf928b4749ull},
    {case_261, "fcvtzu h5, h17, #2", 0xed465f0a89c21790ull},
    {case_262, "fcvtzu v5.4h, v17.4h, #2", 0x36047d1983d292bbull},
    {case_263, "fcvtzu v5.8h, v17.8h, #2", 0x4fdd1caae259aac3ull},
    {case_264, "fcvtzu h5, h17, #7", 0x3e87483cf367b071ull},
    {case_265, "fcvtzu v5.4h, v17.4h, #7", 0x964a0f4560a5bbedull},
    {case_266, "fcvtzu v5.8h, v17.8h, #7", 0xaa154fb70f9d9a82ull},
    {case_267, "fcvtzu h5, h17, #11", 0x8c3913333a51b83cull},
    {case_268, "fcvtzu v5.4h, v17.4h, #11", 0xf42109438b9119dcull},
    {case_269, "fcvtzu v5.8h, v17.8h, #11", 0x98fa1150dcfab944ull},
    {case_270, "fcvtzu h5, h17, #15", 0x8b19dda6219bcb25ull},
    {case_271, "fcvtzu v5.4h, v17.4h, #15", 0xb405380d792ead85ull},
    {case_272, "fcvtzu v5.8h, v17.8h, #15", 0x59eef9181fca3472ull},
    {case_273, "fcvtzu h5, h17, #16", 0x6619567c4cc29a08ull},
    {case_274, "fcvtzu v5.4h, v17.4h, #16", 0xb05b5ad2322cf026ull},
    {case_275, "fcvtzu v5.8h, v17.8h, #16", 0x0999ca1c31b4791dull},
    {case_276, "scvtf h5, h17, #1", 0xd6b2ed8be1b8cfe9ull},
    {case_277, "scvtf v5.4h, v17.4h, #1", 0xe370e06b5155bf9bull},
    {case_278, "scvtf v5.8h, v17.8h, #1", 0x77d20aa8fa5bd5bdull},
    {case_279, "scvtf h5, h17, #2", 0x8b8f3acb9f2ada95ull},
    {case_280, "scvtf v5.4h, v17.4h, #2", 0xa5f1f2032e1a60f2ull},
    {case_281, "scvtf v5.8h, v17.8h, #2", 0xf35cdc129b562c51ull},
    {case_282, "scvtf h5, h17, #7", 0xaf015d75a0bc030aull},
    {case_283, "scvtf v5.4h, v17.4h, #7", 0x7e4ca16597219981ull},
    {case_284, "scvtf v5.8h, v17.8h, #7", 0xc85efbc569ad44bbull},
    {case_285, "scvtf h5, h17, #11", 0x209578ba0dadc064ull},
    {case_286, "scvtf v5.4h, v17.4h, #11", 0x441607cd169917aaull},
    {case_287, "scvtf v5.8h, v17.8h, #11", 0x35466e03165eb951ull},
    {case_288, "scvtf h5, h17, #15", 0x774b9d88e2c9e61dull},
    {case_289, "scvtf v5.4h, v17.4h, #15", 0x118ed224492b3edaull},
    {case_290, "scvtf v5.8h, v17.8h, #15", 0x90d13ca73cf99e4aull},
    {case_291, "scvtf h5, h17, #16", 0x8fbf0a79e4d42d30ull},
    {case_292, "scvtf v5.4h, v17.4h, #16", 0x6662156407a2a91dull},
    {case_293, "scvtf v5.8h, v17.8h, #16", 0x017a58b7f07995d5ull},
    {case_294, "ucvtf h5, h17, #1", 0x1c1d213e08db56adull},
    {case_295, "ucvtf v5.4h, v17.4h, #1", 0xbac000f460428b06ull},
    {case_296, "ucvtf v5.8h, v17.8h, #1", 0xaa20206a5c2d3329ull},
    {case_297, "ucvtf h5, h17, #2", 0x3b72f072238e6b00ull},
    {case_298, "ucvtf v5.4h, v17.4h, #2", 0x33ea22bc134b4633ull},
    {case_299, "ucvtf v5.8h, v17.8h, #2", 0xd6d96cab0072a43full},
    {case_300, "ucvtf h5, h17, #7", 0x718a331d6240c0fcull},
    {case_301, "ucvtf v5.4h, v17.4h, #7", 0x0a57ce45ac79aabcull},
    {case_302, "ucvtf v5.8h, v17.8h, #7", 0x72be73ae77142ff5ull},
    {case_303, "ucvtf h5, h17, #11", 0xdb2d7ed45f35664dull},
    {case_304, "ucvtf v5.4h, v17.4h, #11", 0x7c84fbdbd3841c29ull},
    {case_305, "ucvtf v5.8h, v17.8h, #11", 0xb6f7094039d74a1bull},
    {case_306, "ucvtf h5, h17, #15", 0x4c12482e01fa18b1ull},
    {case_307, "ucvtf v5.4h, v17.4h, #15", 0x0f83e48969ddac8full},
    {case_308, "ucvtf v5.8h, v17.8h, #15", 0x5366feb6468775c0ull},
    {case_309, "ucvtf h5, h17, #16", 0xa2cb20e041f073e5ull},
    {case_310, "ucvtf v5.4h, v17.4h, #16", 0xf08e911c6e302a4full},
    {case_311, "ucvtf v5.8h, v17.8h, #16", 0xedc39d9ba8fa98cfull},
    {case_312, "fmadd h5, h17, h29, h21", 0x4d7a3db8a1fcfef5ull},
    {case_313, "fmsub h5, h17, h29, h21", 0x4d7061d4f9811addull},
    {case_314, "fnmadd h5, h17, h29, h21", 0x390ea12a2c42de9eull},
    {case_315, "fnmsub h5, h17, h29, h21", 0xe1742bbb77af3c5aull},
    {case_316, "fmadd h5, h5, h17, h5", 0xe7a8aa26454d6b31ull},
    {case_317, "fadd v5.8h, v17.8h, v5.8h", 0x8e1e1a7d5f7b8b63ull},
    {case_318, "fdiv v5.8h, v5.8h, v17.8h", 0x711402d1b4a2a84aull},
    {case_319, "fcmp h17, h29", 0xba122fb82a34d1a2ull},
    {case_320, "fcmpe h17, h29", 0x0bc3978c662e4520ull},
    {case_321, "fcmp h17, #0.0", 0x4ffd27d3fb0a005bull},
    {case_322, "fcmpe h17, #0.0", 0xd3d09d7cac0c05e3ull},
    {case_323, "fccmp h17, h29, #5, ne", 0x62114ea5d6512c7cull},
    {case_324, "fccmpe h17, h29, #10, mi", 0xd0aff75c9975b064ull},
    {case_325, "fccmp h17, h29, #0, gt", 0xfd6cf823da142816ull},
    {case_326, "fccmpe h17, h29, #15, vs", 0xb176c9c4fb9f6501ull},
    {case_327, "fcsel h5, h17, h29, ne", 0x77391de0c67f5a6eull},
    {case_328, "fcsel h5, h17, h29, ge", 0x26a0dc5933387600ull},
    {case_329, "fcsel s5, s17, s29, ne", 0xdd84eca732881abdull},
    {case_330, "fcsel d5, d17, d29, mi", 0x0b83986dd999d6edull},
    {case_331, "fcvtns w9, h17", 0xf74500c715517bf6ull},
    {case_332, "fcvtns x9, h17", 0x41a25c327a7ab0b9ull},
    {case_333, "fcvtnu w9, h17", 0x27215705cd699d21ull},
    {case_334, "fcvtnu x9, h17", 0xda437f60561bd6b9ull},
    {case_335, "fcvtps w9, h17", 0x48ea832989e7acf5ull},
    {case_336, "fcvtps x9, h17", 0x025ee9e80bbb32b1ull},
    {case_337, "fcvtpu w9, h17", 0x108793e7bf8c7d0dull},
    {case_338, "fcvtpu x9, h17", 0xbba2d99598473dddull},
    {case_339, "fcvtms w9, h17", 0x75a52ca1ffc3bb9full},
    {case_340, "fcvtms x9, h17", 0x058339b38244ea6bull},
    {case_341, "fcvtmu w9, h17", 0xacae82afa047748aull},
    {case_342, "fcvtmu x9, h17", 0x3782f48e9bb4fc00ull},
    {case_343, "fcvtzs w9, h17", 0x6d06151f79b85c23ull},
    {case_344, "fcvtzs x9, h17", 0x52051d88d5a36c34ull},
    {case_345, "fcvtzu w9, h17", 0x83f21997ead29b67ull},
    {case_346, "fcvtzu x9, h17", 0x3e7de34ee3b271e4ull},
    {case_347, "fcvtas w9, h17", 0x8d63e0e69cfb7fcfull},
    {case_348, "fcvtas x9, h17", 0x480c5d9ea4a37785ull},
    {case_349, "fcvtau w9, h17", 0xf345f327764e0433ull},
    {case_350, "fcvtau x9, h17", 0x9ba6aebefdbc674eull},
    {case_351, "fcvtzs wzr, h17", 0x20cc9ea2a6fad8e6ull},
    {case_352, "fcvtzu xzr, h17", 0xea6b7a60f38a5180ull},
    {case_353, "fcvtzs w9, h17, #1", 0x29630588134de7efull},
    {case_354, "fcvtzs w9, h17, #9", 0x634efc6331c04cbbull},
    {case_355, "fcvtzs w9, h17, #17", 0x11919f6d6f6ba3acull},
    {case_356, "fcvtzs w9, h17, #32", 0xb965a01c3523eccdull},
    {case_357, "fcvtzs x9, h17, #1", 0x687b6614d06897c9ull},
    {case_358, "fcvtzs x9, h17, #30", 0x38b4a8ed39e37fccull},
    {case_359, "fcvtzs x9, h17, #48", 0xdc11d1af7cd7c91bull},
    {case_360, "fcvtzs x9, h17, #64", 0x0c2143a9ca13a914ull},
    {case_361, "fcvtzu w9, h17, #1", 0x3e1eba9af4102615ull},
    {case_362, "fcvtzu w9, h17, #9", 0x938be18cceb453b9ull},
    {case_363, "fcvtzu w9, h17, #17", 0x20501af58dd7a6a9ull},
    {case_364, "fcvtzu w9, h17, #32", 0x8f9ef0c536493031ull},
    {case_365, "fcvtzu x9, h17, #1", 0xd9bb9fa5c2697b12ull},
    {case_366, "fcvtzu x9, h17, #30", 0x0d7572832b237671ull},
    {case_367, "fcvtzu x9, h17, #48", 0x360647fad87a5026ull},
    {case_368, "fcvtzu x9, h17, #64", 0xd6bf281039d929ebull},
    {case_369, "scvtf h5, w10", 0x5d613a7c4a274da4ull},
    {case_370, "scvtf h5, x10", 0x4bd49c9444bb005dull},
    {case_371, "scvtf h5, wzr", 0x6741ce2882f7267bull},
    {case_372, "scvtf h5, xzr", 0x8c96d11aeac45f79ull},
    {case_373, "scvtf h5, w10, #1", 0x4ac4392eaf3880c3ull},
    {case_374, "scvtf h5, w10, #9", 0x3627d1ed37ec0a7cull},
    {case_375, "scvtf h5, w10, #17", 0xda019524dd750548ull},
    {case_376, "scvtf h5, w10, #32", 0xe260216b7a42f809ull},
    {case_377, "scvtf h5, x10, #1", 0x272b5b596afce52aull},
    {case_378, "scvtf h5, x10, #30", 0x3329e7288b9cc64aull},
    {case_379, "scvtf h5, x10, #48", 0x5156d0c700c5a433ull},
    {case_380, "scvtf h5, x10, #50", 0x1cbf587ec63b7d53ull},
    {case_381, "scvtf h5, x10, #64", 0x7594594a0be28014ull},
    {case_382, "ucvtf h5, w10", 0x751a37cf652d4195ull},
    {case_383, "ucvtf h5, x10", 0x481d4900564f6dabull},
    {case_384, "ucvtf h5, wzr", 0x547b91ad6febceb9ull},
    {case_385, "ucvtf h5, xzr", 0xcb586eb030bc7c03ull},
    {case_386, "ucvtf h5, w10, #1", 0xf706687bf4de5e3bull},
    {case_387, "ucvtf h5, w10, #9", 0x38557258eccfba80ull},
    {case_388, "ucvtf h5, w10, #17", 0xc087b097199ed138ull},
    {case_389, "ucvtf h5, w10, #32", 0x7d030bff5ec4f025ull},
    {case_390, "ucvtf h5, x10, #1", 0xa648e3d4423e1de4ull},
    {case_391, "ucvtf h5, x10, #30", 0x1b9441457b6078cbull},
    {case_392, "ucvtf h5, x10, #48", 0xe627f407b2510bcaull},
    {case_393, "ucvtf h5, x10, #50", 0xda9ac3bc486d08adull},
    {case_394, "ucvtf h5, x10, #64", 0xbbc7affad8f12437ull},
    {case_395, "fmov w9, h17", 0xeaf9eae06006ae79ull},
    {case_396, "fmov x9, h17", 0x27dc32584605e0baull},
    {case_397, "fmov wzr, h17", 0x47f4627017aeb39eull},
    {case_398, "fmov h5, w10", 0x3f8969e7098d3e4dull},
    {case_399, "fmov h5, x10", 0x0614b78f86b3a55eull},
    {case_400, "fmov h5, xzr", 0xb1c1ecd1b34fc162ull},
    {case_401, "fmov h5, #1.0", 0x2eff8c879ed4d206ull},
    {case_402, "fmov h5, #-0.1328125", 0xcfb4e4ace7ffb890ull},
    {case_403, "fmov h5, #31.0", 0xe1742d64f956b72cull},
    {case_404, "fmov v5.4h, #-2.5", 0x5824e1b0c6e3132bull},
    {case_405, "fmov v5.8h, #0.1875", 0x227ba8e6e85b25c7ull},
    {case_406, "fcvtzs w9, s17, #1", 0xf1773d0cbc999068ull},
    {case_407, "fcvtzs w9, s17, #30", 0x89e383c32e45b16aull},
    {case_408, "fcvtzs x9, s17, #64", 0x8c1d33fe41e26c1full},
    {case_409, "fcvtzs x9, d17, #1", 0x9855eb8b7cb3ae6dull},
    {case_410, "fcvtzs x9, d17, #64", 0x4452fdaf7537220cull},
    {case_411, "fcvtzs w9, d17, #20", 0xeb22a2a05da603acull},
    {case_412, "fcvtzs v5.2s, v17.2s, #1", 0x4492fb5109dd0f18ull},
    {case_413, "fcvtzs v5.4s, v17.4s, #32", 0xb219175f47df4d02ull},
    {case_414, "fcvtzs v5.2d, v17.2d, #64", 0x93a52ee98701dbb8ull},
    {case_415, "fcvtzs v5.2d, v17.2d, #3", 0x27b3ae1764547c57ull},
    {case_416, "fcvtzs s5, s17, #31", 0xf64c31f185c4c87full},
    {case_417, "fcvtzs d5, d17, #40", 0x8d50cb9f5d7ea4b3ull},
    {case_418, "fcvtzu w9, s17, #1", 0x2946c980ba35d396ull},
    {case_419, "fcvtzu w9, s17, #30", 0x4a0469819aa474e2ull},
    {case_420, "fcvtzu x9, s17, #64", 0xbe7ada82dea436c7ull},
    {case_421, "fcvtzu x9, d17, #1", 0xb496cf3d084bd564ull},
    {case_422, "fcvtzu x9, d17, #64", 0xc8231eba164f1f91ull},
    {case_423, "fcvtzu w9, d17, #20", 0x405ebe4b73e7a734ull},
    {case_424, "fcvtzu v5.2s, v17.2s, #1", 0xfb95bc494195a069ull},
    {case_425, "fcvtzu v5.4s, v17.4s, #32", 0xcb4c021e1077477bull},
    {case_426, "fcvtzu v5.2d, v17.2d, #64", 0xb11ee96b4a0b7328ull},
    {case_427, "fcvtzu v5.2d, v17.2d, #3", 0xc7c453e3614ae5f8ull},
    {case_428, "fcvtzu s5, s17, #31", 0x935fc91de42080ceull},
    {case_429, "fcvtzu d5, d17, #40", 0x053e14f5e00ec249ull},
    {case_430, "scvtf s5, w10, #32", 0x58a57009851b1499ull},
    {case_431, "scvtf s5, x10, #64", 0x93a38f671172c5d5ull},
    {case_432, "scvtf d5, x10, #33", 0x87920c3c54eccf13ull},
    {case_433, "scvtf v5.4s, v17.4s, #17", 0xb418683e271797c7ull},
    {case_434, "scvtf v5.2d, v17.2d, #64", 0x56c73810e08784a1ull},
    {case_435, "scvtf s5, s17, #5", 0x8ec481a76f48da1aull},
    {case_436, "scvtf d5, d17, #64", 0x648bd6368309e671ull},
    {case_437, "ucvtf s5, w10, #32", 0x8d6fcd095e1c14a5ull},
    {case_438, "ucvtf s5, x10, #64", 0xa63c76e60dc1a473ull},
    {case_439, "ucvtf d5, x10, #33", 0x6d93cf5fd1cdbb1bull},
    {case_440, "ucvtf v5.4s, v17.4s, #17", 0xce2abedc0361b66cull},
    {case_441, "ucvtf v5.2d, v17.2d, #64", 0xb10a36267a64d9c7ull},
    {case_442, "ucvtf s5, s17, #5", 0xc1392a11acac60bdull},
    {case_443, "ucvtf d5, d17, #64", 0x03f6babc812e40fcull},
};
#define CASES (sizeof(cases) / sizeof(cases[0]))

static uint64_t seed;
static uint64_t rnd(void) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed * 0x2545f4914f6cdd1dull;
}

static const uint16_t halves[] = {
    0, 0x8000, 0x3c00, 0xbc00, 0x3800, 0xb800, 0x3e00, 0xbe00, 0x4100, 0x3bff, 0x3c01, 0x1000, 0x9400,
    0x0001, 0x8001, 0x03ff, 0x83ff, 0x0200, 0x0100, 0x00ff, 0x0400, 0x8400, 0x0401, 0x07ff, 0x7bff, 0xfbff,
    0x7800, 0x7400, 0x77ff, 0xf800, 0xf801, 0x7801, 0x7c00, 0xfc00, 0x7e00, 0xfe00, 0x7e55, 0xffff, 0x7c01,
    0xfd23, 0x7dff,
};

// Sixteen bytes: random, special, near one, or small.
static void numbers(uint8_t *to, int kind) {
    for (int i = 0; i < 8; i++) {
        uint16_t v = (uint16_t) (rnd() >> 13);
        if (kind == 1)
            v = halves[(rnd() >> 7) % (sizeof(halves) / 2)];
        if (kind == 2)
            v = (uint16_t) ((v & 0x8fff) | 0x3000 | (v & 0x0800) >> 1);
        if (kind == 3)
            v &= 0x8000 | 0xffff >> (v >> 11 & 7);
        memcpy(to + i * 2, &v, 2);
    }
}

static uint64_t run(unsigned c, int show) {
    uint64_t hash = 0xcbf29ce484222325ull;
    seed = 0x9e3779b97f4a7c15ull + c;
    for (int i = 0; i < 1600; i++) {
        struct st s, was;
        numbers(s.d, i % 4);
        numbers(s.n, i % 4);
        numbers(s.m, i / 3 % 4);
        numbers(s.a, i % 5 % 4);
        s.x = rnd();
        if (i & 8)
            s.x = (uint64_t) ((int64_t) s.x >> (rnd() >> 9 & 63));
        s.nzcv = (rnd() & 15) << 28;
        s.fpsr = 0;
        s.fpcr = (uint64_t) (i / 4 % 4) << 22;
        if (i >= 800)
            s.fpcr |= rnd() & (1u << 19 | 1u << 24 | 1u << 25 | 1u << 26);
        was = s;
        cases[c].fn(&s);
        s.fpsr &= 0x0800009f;
        for (unsigned b = 0; b < sizeof(s); b++)
            hash = (hash ^ ((const uint8_t *) &s)[b]) * 0x100000001b3ull;
        if (show) {
            uint64_t v[10];
            memcpy(v, &was, 64);
            memcpy(v + 8, s.d, 16);
            printf("%d fpcr %08llx n %016llx%016llx m %016llx%016llx d %016llx%016llx a %016llx%016llx x %016llx f %x"
                    " -> %016llx%016llx x %016llx f %x fpsr %02x\n", i, (unsigned long long) s.fpcr,
                    (unsigned long long) v[3], (unsigned long long) v[2], (unsigned long long) v[5], (unsigned long long) v[4],
                    (unsigned long long) v[1], (unsigned long long) v[0], (unsigned long long) v[7], (unsigned long long) v[6],
                    (unsigned long long) was.x, (unsigned) (was.nzcv >> 28), (unsigned long long) v[9], (unsigned long long) v[8],
                    (unsigned long long) s.x, (unsigned) (s.nzcv >> 28), (unsigned) s.fpsr);
        }
    }
    return hash;
}

#ifndef PRINT_GOLDEN
static void features(void) {
    unsigned long want = 1ul << 9 | 1ul << 10;
    unsigned long hwcap = getauxval(16);
    test_check((hwcap & want) == want, "AT_HWCAP %#lx has %#lx", hwcap, want);
    if (hwcap & 1ul << 11) {
        uint64_t pfr0;
        __asm__("mrs %0, S3_0_C0_C4_0" : "=r"(pfr0)); // ID_AA64PFR0_EL1
        test_check((pfr0 >> 16 & 15) == 1 && (pfr0 >> 20 & 15) == 1, "ID_AA64PFR0_EL1 %#llx: FP and AdvSIMD",
                (unsigned long long) pfr0);
    }
    char line[1024];
    int found = 0;
    FILE *f = fopen("/proc/cpuinfo", "r");
    while (f != NULL && !found && fgets(line, sizeof(line), f) != NULL)
        if (strncmp(line, "Features", 8) == 0) {
            found = 1;
            test_check(strstr(line, " fphp ") != NULL && strstr(line, " asimdhp ") != NULL,
                    "/proc/cpuinfo lists fphp and asimdhp");
        }
    if (f != NULL)
        fclose(f);
    test_check(found, "/proc/cpuinfo has a Features line");
}
#endif

// With a case's number, every one of its lines, to compare with another machine's.
int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "--show") == 0) {
        run((unsigned) atoi(argv[2]) % CASES, 1);
        return 0;
    }
#ifdef PRINT_GOLDEN
    for (unsigned c = 0; c < CASES; c++)
        printf("0x%016llxull\n", (unsigned long long) run(c, 0));
    return 0;
#else
    test_init(argc, argv);
    features();
    for (unsigned c = 0; c < CASES; c++) {
        uint64_t got = run(c, 0);
        test_check(got == cases[c].want, "%u, %s: %#llx, not %#llx", c, cases[c].name, (unsigned long long) got,
                (unsigned long long) cases[c].want);
    }
    return finish_suite("simd_half");
#endif
}
#else
int main(int argc, char **argv) {
    test_init(argc, argv);
    printf("simd_half: SKIP (arm64 only)\n");
    return 0;
}
#endif
