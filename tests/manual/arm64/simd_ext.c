// arm64 instructions from after v8.0 (jit/guest-arm64/simd_ext.S): the dot and matrix
// products, SQRDMLAH and SQRDMLSH, complex numbers, FRINT32 and FRINT64, FJCVTZS and
// the flag instructions. AOK had none of them: a program built for a newer CPU, as
// -mcpu=neoverse-n1 is, ended with SIGILL.
//
// Every form runs on the same numbers, half of them random and half the ones that are
// special to it, in each rounding mode, and what it leaves (all of Vd, X9, NZCV and
// FPSR) is hashed and compared with what an Apple M6 makes of this file. Build it
// there with -DPRINT_GOLDEN for the table. The instructions are given as words, for
// assemblers that do not know them all.
//
// Also that AT_HWCAP, AT_HWCAP2, the ID registers and /proc/cpuinfo say so. Run it with
// ISH_ARM64_FORCE_SOFT_CRYPTO=1 as well: that is what a device without them runs.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifndef __APPLE__
#include <sys/auxv.h>
#endif

#include "../test_common.h"

#if defined(__aarch64__)

struct st { uint8_t d[16], n[16], m[16]; uint64_t x, nzcv, fpsr, fpcr; };
typedef void (*case_fn)(struct st *);

#define CASE(i, word) \
    static void case_##i(struct st *s) { \
        __asm__ volatile("mrs x12, fpcr\n ldr x11, [%0, #72]\n msr fpcr, x11\n msr fpsr, xzr\n" \
                         "ldr q5, [%0]\n ldr q17, [%0, #16]\n ldr q29, [%0, #32]\n ldr q13, [%0, #32]\n" \
                         "ldr x10, [%0, #48]\n mov x9, x10\n ldr x11, [%0, #56]\n msr nzcv, x11\n" \
                         ".inst " #word "\n" \
                         "mrs x11, nzcv\n str x11, [%0, #56]\n str x9, [%0, #48]\n str q5, [%0]\n" \
                         "mrs x11, fpsr\n str x11, [%0, #64]\n msr fpcr, x12\n" \
                         :: "r"(s) : "x9", "x10", "x11", "x12", "v5", "v13", "v17", "v29", "cc", "memory"); \
    }
CASE(0, 0x0e9d9625) // sdot v5.2s, v17.8b, v29.8b
CASE(1, 0x0f8de225) // sdot v5.2s, v17.8b, v13.4b[0]
CASE(2, 0x0fbde225) // sdot v5.2s, v17.8b, v29.4b[1]
CASE(3, 0x0f8dea25) // sdot v5.2s, v17.8b, v13.4b[2]
CASE(4, 0x0fbdea25) // sdot v5.2s, v17.8b, v29.4b[3]
CASE(5, 0x4e9d9625) // sdot v5.4s, v17.16b, v29.16b
CASE(6, 0x4f8de225) // sdot v5.4s, v17.16b, v13.4b[0]
CASE(7, 0x4fbde225) // sdot v5.4s, v17.16b, v29.4b[1]
CASE(8, 0x4f8dea25) // sdot v5.4s, v17.16b, v13.4b[2]
CASE(9, 0x4fbdea25) // sdot v5.4s, v17.16b, v29.4b[3]
CASE(10, 0x2e9d9625) // udot v5.2s, v17.8b, v29.8b
CASE(11, 0x2f8de225) // udot v5.2s, v17.8b, v13.4b[0]
CASE(12, 0x2fbde225) // udot v5.2s, v17.8b, v29.4b[1]
CASE(13, 0x2f8dea25) // udot v5.2s, v17.8b, v13.4b[2]
CASE(14, 0x2fbdea25) // udot v5.2s, v17.8b, v29.4b[3]
CASE(15, 0x6e9d9625) // udot v5.4s, v17.16b, v29.16b
CASE(16, 0x6f8de225) // udot v5.4s, v17.16b, v13.4b[0]
CASE(17, 0x6fbde225) // udot v5.4s, v17.16b, v29.4b[1]
CASE(18, 0x6f8dea25) // udot v5.4s, v17.16b, v13.4b[2]
CASE(19, 0x6fbdea25) // udot v5.4s, v17.16b, v29.4b[3]
CASE(20, 0x0e9d9e25) // usdot v5.2s, v17.8b, v29.8b
CASE(21, 0x0f9df225) // usdot v5.2s, v17.8b, v29.4b[0]
CASE(22, 0x0f1df225) // sudot v5.2s, v17.8b, v29.4b[0]
CASE(23, 0x0fbdf225) // usdot v5.2s, v17.8b, v29.4b[1]
CASE(24, 0x0f3df225) // sudot v5.2s, v17.8b, v29.4b[1]
CASE(25, 0x0f9dfa25) // usdot v5.2s, v17.8b, v29.4b[2]
CASE(26, 0x0f1dfa25) // sudot v5.2s, v17.8b, v29.4b[2]
CASE(27, 0x0fbdfa25) // usdot v5.2s, v17.8b, v29.4b[3]
CASE(28, 0x0f3dfa25) // sudot v5.2s, v17.8b, v29.4b[3]
CASE(29, 0x4e9d9e25) // usdot v5.4s, v17.16b, v29.16b
CASE(30, 0x4f9df225) // usdot v5.4s, v17.16b, v29.4b[0]
CASE(31, 0x4f1df225) // sudot v5.4s, v17.16b, v29.4b[0]
CASE(32, 0x4fbdf225) // usdot v5.4s, v17.16b, v29.4b[1]
CASE(33, 0x4f3df225) // sudot v5.4s, v17.16b, v29.4b[1]
CASE(34, 0x4f9dfa25) // usdot v5.4s, v17.16b, v29.4b[2]
CASE(35, 0x4f1dfa25) // sudot v5.4s, v17.16b, v29.4b[2]
CASE(36, 0x4fbdfa25) // usdot v5.4s, v17.16b, v29.4b[3]
CASE(37, 0x4f3dfa25) // sudot v5.4s, v17.16b, v29.4b[3]
CASE(38, 0x4e9da625) // smmla v5.4s, v17.16b, v29.16b
CASE(39, 0x6e9da625) // ummla v5.4s, v17.16b, v29.16b
CASE(40, 0x4e9dae25) // usmmla v5.4s, v17.16b, v29.16b
CASE(41, 0x2e5d8625) // sqrdmlah v5.4h, v17.4h, v29.4h
CASE(42, 0x2f4dd225) // sqrdmlah v5.4h, v17.4h, v13.h[0]
CASE(43, 0x2f5dd225) // sqrdmlah v5.4h, v17.4h, v13.h[1]
CASE(44, 0x2f6dd225) // sqrdmlah v5.4h, v17.4h, v13.h[2]
CASE(45, 0x2f7dd225) // sqrdmlah v5.4h, v17.4h, v13.h[3]
CASE(46, 0x2f4dda25) // sqrdmlah v5.4h, v17.4h, v13.h[4]
CASE(47, 0x2f5dda25) // sqrdmlah v5.4h, v17.4h, v13.h[5]
CASE(48, 0x2f6dda25) // sqrdmlah v5.4h, v17.4h, v13.h[6]
CASE(49, 0x2f7dda25) // sqrdmlah v5.4h, v17.4h, v13.h[7]
CASE(50, 0x6e5d8625) // sqrdmlah v5.8h, v17.8h, v29.8h
CASE(51, 0x6f4dd225) // sqrdmlah v5.8h, v17.8h, v13.h[0]
CASE(52, 0x6f5dd225) // sqrdmlah v5.8h, v17.8h, v13.h[1]
CASE(53, 0x6f6dd225) // sqrdmlah v5.8h, v17.8h, v13.h[2]
CASE(54, 0x6f7dd225) // sqrdmlah v5.8h, v17.8h, v13.h[3]
CASE(55, 0x6f4dda25) // sqrdmlah v5.8h, v17.8h, v13.h[4]
CASE(56, 0x6f5dda25) // sqrdmlah v5.8h, v17.8h, v13.h[5]
CASE(57, 0x6f6dda25) // sqrdmlah v5.8h, v17.8h, v13.h[6]
CASE(58, 0x6f7dda25) // sqrdmlah v5.8h, v17.8h, v13.h[7]
CASE(59, 0x2e9d8625) // sqrdmlah v5.2s, v17.2s, v29.2s
CASE(60, 0x2f9dd225) // sqrdmlah v5.2s, v17.2s, v29.s[0]
CASE(61, 0x2fbdd225) // sqrdmlah v5.2s, v17.2s, v29.s[1]
CASE(62, 0x2f9dda25) // sqrdmlah v5.2s, v17.2s, v29.s[2]
CASE(63, 0x2fbdda25) // sqrdmlah v5.2s, v17.2s, v29.s[3]
CASE(64, 0x6e9d8625) // sqrdmlah v5.4s, v17.4s, v29.4s
CASE(65, 0x6f9dd225) // sqrdmlah v5.4s, v17.4s, v29.s[0]
CASE(66, 0x6fbdd225) // sqrdmlah v5.4s, v17.4s, v29.s[1]
CASE(67, 0x6f9dda25) // sqrdmlah v5.4s, v17.4s, v29.s[2]
CASE(68, 0x6fbdda25) // sqrdmlah v5.4s, v17.4s, v29.s[3]
CASE(69, 0x7e5d8625) // sqrdmlah h5, h17, h29
CASE(70, 0x7f4dd225) // sqrdmlah h5, h17, v13.h[0]
CASE(71, 0x7f7dd225) // sqrdmlah h5, h17, v13.h[3]
CASE(72, 0x7f7dda25) // sqrdmlah h5, h17, v13.h[7]
CASE(73, 0x7e9d8625) // sqrdmlah s5, s17, s29
CASE(74, 0x7f9dd225) // sqrdmlah s5, s17, v29.s[0]
CASE(75, 0x7fbdda25) // sqrdmlah s5, s17, v29.s[3]
CASE(76, 0x2e5d8e25) // sqrdmlsh v5.4h, v17.4h, v29.4h
CASE(77, 0x2f4df225) // sqrdmlsh v5.4h, v17.4h, v13.h[0]
CASE(78, 0x2f5df225) // sqrdmlsh v5.4h, v17.4h, v13.h[1]
CASE(79, 0x2f6df225) // sqrdmlsh v5.4h, v17.4h, v13.h[2]
CASE(80, 0x2f7df225) // sqrdmlsh v5.4h, v17.4h, v13.h[3]
CASE(81, 0x2f4dfa25) // sqrdmlsh v5.4h, v17.4h, v13.h[4]
CASE(82, 0x2f5dfa25) // sqrdmlsh v5.4h, v17.4h, v13.h[5]
CASE(83, 0x2f6dfa25) // sqrdmlsh v5.4h, v17.4h, v13.h[6]
CASE(84, 0x2f7dfa25) // sqrdmlsh v5.4h, v17.4h, v13.h[7]
CASE(85, 0x6e5d8e25) // sqrdmlsh v5.8h, v17.8h, v29.8h
CASE(86, 0x6f4df225) // sqrdmlsh v5.8h, v17.8h, v13.h[0]
CASE(87, 0x6f5df225) // sqrdmlsh v5.8h, v17.8h, v13.h[1]
CASE(88, 0x6f6df225) // sqrdmlsh v5.8h, v17.8h, v13.h[2]
CASE(89, 0x6f7df225) // sqrdmlsh v5.8h, v17.8h, v13.h[3]
CASE(90, 0x6f4dfa25) // sqrdmlsh v5.8h, v17.8h, v13.h[4]
CASE(91, 0x6f5dfa25) // sqrdmlsh v5.8h, v17.8h, v13.h[5]
CASE(92, 0x6f6dfa25) // sqrdmlsh v5.8h, v17.8h, v13.h[6]
CASE(93, 0x6f7dfa25) // sqrdmlsh v5.8h, v17.8h, v13.h[7]
CASE(94, 0x2e9d8e25) // sqrdmlsh v5.2s, v17.2s, v29.2s
CASE(95, 0x2f9df225) // sqrdmlsh v5.2s, v17.2s, v29.s[0]
CASE(96, 0x2fbdf225) // sqrdmlsh v5.2s, v17.2s, v29.s[1]
CASE(97, 0x2f9dfa25) // sqrdmlsh v5.2s, v17.2s, v29.s[2]
CASE(98, 0x2fbdfa25) // sqrdmlsh v5.2s, v17.2s, v29.s[3]
CASE(99, 0x6e9d8e25) // sqrdmlsh v5.4s, v17.4s, v29.4s
CASE(100, 0x6f9df225) // sqrdmlsh v5.4s, v17.4s, v29.s[0]
CASE(101, 0x6fbdf225) // sqrdmlsh v5.4s, v17.4s, v29.s[1]
CASE(102, 0x6f9dfa25) // sqrdmlsh v5.4s, v17.4s, v29.s[2]
CASE(103, 0x6fbdfa25) // sqrdmlsh v5.4s, v17.4s, v29.s[3]
CASE(104, 0x7e5d8e25) // sqrdmlsh h5, h17, h29
CASE(105, 0x7f4df225) // sqrdmlsh h5, h17, v13.h[0]
CASE(106, 0x7f7df225) // sqrdmlsh h5, h17, v13.h[3]
CASE(107, 0x7f7dfa25) // sqrdmlsh h5, h17, v13.h[7]
CASE(108, 0x7e9d8e25) // sqrdmlsh s5, s17, s29
CASE(109, 0x7f9df225) // sqrdmlsh s5, s17, v29.s[0]
CASE(110, 0x7fbdfa25) // sqrdmlsh s5, s17, v29.s[3]
CASE(111, 0x2e9dc625) // fcmla v5.2s, v17.2s, v29.2s, #0
CASE(112, 0x2e9dce25) // fcmla v5.2s, v17.2s, v29.2s, #90
CASE(113, 0x2e9dd625) // fcmla v5.2s, v17.2s, v29.2s, #180
CASE(114, 0x2e9dde25) // fcmla v5.2s, v17.2s, v29.2s, #270
CASE(115, 0x2e9de625) // fcadd v5.2s, v17.2s, v29.2s, #90
CASE(116, 0x2e9df625) // fcadd v5.2s, v17.2s, v29.2s, #270
CASE(117, 0x6e9dc625) // fcmla v5.4s, v17.4s, v29.4s, #0
CASE(118, 0x6e9dce25) // fcmla v5.4s, v17.4s, v29.4s, #90
CASE(119, 0x6e9dd625) // fcmla v5.4s, v17.4s, v29.4s, #180
CASE(120, 0x6e9dde25) // fcmla v5.4s, v17.4s, v29.4s, #270
CASE(121, 0x6e9de625) // fcadd v5.4s, v17.4s, v29.4s, #90
CASE(122, 0x6e9df625) // fcadd v5.4s, v17.4s, v29.4s, #270
CASE(123, 0x6eddc625) // fcmla v5.2d, v17.2d, v29.2d, #0
CASE(124, 0x6eddce25) // fcmla v5.2d, v17.2d, v29.2d, #90
CASE(125, 0x6eddd625) // fcmla v5.2d, v17.2d, v29.2d, #180
CASE(126, 0x6eddde25) // fcmla v5.2d, v17.2d, v29.2d, #270
CASE(127, 0x6edde625) // fcadd v5.2d, v17.2d, v29.2d, #90
CASE(128, 0x6eddf625) // fcadd v5.2d, v17.2d, v29.2d, #270
CASE(129, 0x6f9d1225) // fcmla v5.4s, v17.4s, v29.s[0], #0
CASE(130, 0x6f9d3225) // fcmla v5.4s, v17.4s, v29.s[0], #90
CASE(131, 0x6f9d5225) // fcmla v5.4s, v17.4s, v29.s[0], #180
CASE(132, 0x6f9d7225) // fcmla v5.4s, v17.4s, v29.s[0], #270
CASE(133, 0x6f9d1a25) // fcmla v5.4s, v17.4s, v29.s[1], #0
CASE(134, 0x6f9d3a25) // fcmla v5.4s, v17.4s, v29.s[1], #90
CASE(135, 0x6f9d5a25) // fcmla v5.4s, v17.4s, v29.s[1], #180
CASE(136, 0x6f9d7a25) // fcmla v5.4s, v17.4s, v29.s[1], #270
CASE(137, 0x0e21ea25) // frint32z v5.2s, v17.2s
CASE(138, 0x4e21ea25) // frint32z v5.4s, v17.4s
CASE(139, 0x4e61ea25) // frint32z v5.2d, v17.2d
CASE(140, 0x1e284225) // frint32z s5, s17
CASE(141, 0x1e684225) // frint32z d5, d17
CASE(142, 0x2e21ea25) // frint32x v5.2s, v17.2s
CASE(143, 0x6e21ea25) // frint32x v5.4s, v17.4s
CASE(144, 0x6e61ea25) // frint32x v5.2d, v17.2d
CASE(145, 0x1e28c225) // frint32x s5, s17
CASE(146, 0x1e68c225) // frint32x d5, d17
CASE(147, 0x0e21fa25) // frint64z v5.2s, v17.2s
CASE(148, 0x4e21fa25) // frint64z v5.4s, v17.4s
CASE(149, 0x4e61fa25) // frint64z v5.2d, v17.2d
CASE(150, 0x1e294225) // frint64z s5, s17
CASE(151, 0x1e694225) // frint64z d5, d17
CASE(152, 0x2e21fa25) // frint64x v5.2s, v17.2s
CASE(153, 0x6e21fa25) // frint64x v5.4s, v17.4s
CASE(154, 0x6e61fa25) // frint64x v5.2d, v17.2d
CASE(155, 0x1e29c225) // frint64x s5, s17
CASE(156, 0x1e69c225) // frint64x d5, d17
CASE(157, 0x1e7e0229) // fjcvtzs w9, d17
CASE(158, 0x1e7e023f) // fjcvtzs wzr, d17
CASE(159, 0xd500401f) // cfinv
CASE(160, 0xd500403f) // xaflag
CASE(161, 0xd500405f) // axflag
CASE(162, 0xba00054f) // rmif x10, #0, #15
CASE(163, 0xba00054a) // rmif x10, #0, #10
CASE(164, 0xba000545) // rmif x10, #0, #5
CASE(165, 0xba00854f) // rmif x10, #1, #15
CASE(166, 0xba00854a) // rmif x10, #1, #10
CASE(167, 0xba008545) // rmif x10, #1, #5
CASE(168, 0xba0e054f) // rmif x10, #28, #15
CASE(169, 0xba0e054a) // rmif x10, #28, #10
CASE(170, 0xba0e0545) // rmif x10, #28, #5
CASE(171, 0xba0f854f) // rmif x10, #31, #15
CASE(172, 0xba0f854a) // rmif x10, #31, #10
CASE(173, 0xba0f8545) // rmif x10, #31, #5
CASE(174, 0xba1f854f) // rmif x10, #63, #15
CASE(175, 0xba1f854a) // rmif x10, #63, #10
CASE(176, 0xba1f8545) // rmif x10, #63, #5
CASE(177, 0xba0187e6) // rmif xzr, #3, #6
CASE(178, 0x3a00094d) // setf8 w10
CASE(179, 0x3a00494d) // setf16 w10
CASE(180, 0x3a000bed) // setf8 wzr
CASE(181, 0x3a004bed) // setf16 wzr

static const struct { case_fn fn; const char *name; uint64_t want; } cases[] = {
    {case_0, "sdot v5.2s, v17.8b, v29.8b", 0x18508ea6acdb81bbull},
    {case_1, "sdot v5.2s, v17.8b, v13.4b[0]", 0xd52f38bb5d6698baull},
    {case_2, "sdot v5.2s, v17.8b, v29.4b[1]", 0x9959723303c43f47ull},
    {case_3, "sdot v5.2s, v17.8b, v13.4b[2]", 0xca47c06208ce496full},
    {case_4, "sdot v5.2s, v17.8b, v29.4b[3]", 0xb1250d1ead5a68e9ull},
    {case_5, "sdot v5.4s, v17.16b, v29.16b", 0x123d37adbdce348cull},
    {case_6, "sdot v5.4s, v17.16b, v13.4b[0]", 0x451f2b1011e207e1ull},
    {case_7, "sdot v5.4s, v17.16b, v29.4b[1]", 0x58a231d815a532cfull},
    {case_8, "sdot v5.4s, v17.16b, v13.4b[2]", 0x952894a2df70a22aull},
    {case_9, "sdot v5.4s, v17.16b, v29.4b[3]", 0xb21fbdfbf8ad1c2cull},
    {case_10, "udot v5.2s, v17.8b, v29.8b", 0x06d12d09d989a23aull},
    {case_11, "udot v5.2s, v17.8b, v13.4b[0]", 0xbc64983bdbc91127ull},
    {case_12, "udot v5.2s, v17.8b, v29.4b[1]", 0x5808a9457597268full},
    {case_13, "udot v5.2s, v17.8b, v13.4b[2]", 0xde6fea055c09ec80ull},
    {case_14, "udot v5.2s, v17.8b, v29.4b[3]", 0xe56ed79f4e0cf382ull},
    {case_15, "udot v5.4s, v17.16b, v29.16b", 0xd062353fa70cfbb3ull},
    {case_16, "udot v5.4s, v17.16b, v13.4b[0]", 0xd32e43537dbe3c32ull},
    {case_17, "udot v5.4s, v17.16b, v29.4b[1]", 0xa6dcdf7ab5f9e17cull},
    {case_18, "udot v5.4s, v17.16b, v13.4b[2]", 0xb32156ba1672edebull},
    {case_19, "udot v5.4s, v17.16b, v29.4b[3]", 0xddc39185a749e6c0ull},
    {case_20, "usdot v5.2s, v17.8b, v29.8b", 0xf1d42c4712ef5d03ull},
    {case_21, "usdot v5.2s, v17.8b, v29.4b[0]", 0x75a455b7179c29f1ull},
    {case_22, "sudot v5.2s, v17.8b, v29.4b[0]", 0x3f82020faa840933ull},
    {case_23, "usdot v5.2s, v17.8b, v29.4b[1]", 0x51395ae13e07c3b7ull},
    {case_24, "sudot v5.2s, v17.8b, v29.4b[1]", 0x2ac1d6fa80c9ff8full},
    {case_25, "usdot v5.2s, v17.8b, v29.4b[2]", 0xd7338c025239bc08ull},
    {case_26, "sudot v5.2s, v17.8b, v29.4b[2]", 0xd12e96b7f60a7ae5ull},
    {case_27, "usdot v5.2s, v17.8b, v29.4b[3]", 0xf5f57298eaa7535full},
    {case_28, "sudot v5.2s, v17.8b, v29.4b[3]", 0xe6fc07db66f38b7full},
    {case_29, "usdot v5.4s, v17.16b, v29.16b", 0x1fb57ad5f29dbdc7ull},
    {case_30, "usdot v5.4s, v17.16b, v29.4b[0]", 0xfbda0924472732f7ull},
    {case_31, "sudot v5.4s, v17.16b, v29.4b[0]", 0x792b4db2cc17f920ull},
    {case_32, "usdot v5.4s, v17.16b, v29.4b[1]", 0xf928d80286d05a11ull},
    {case_33, "sudot v5.4s, v17.16b, v29.4b[1]", 0x171d7801c0bf655dull},
    {case_34, "usdot v5.4s, v17.16b, v29.4b[2]", 0xacb15fa97bf77747ull},
    {case_35, "sudot v5.4s, v17.16b, v29.4b[2]", 0xd16c25eaa8ffb235ull},
    {case_36, "usdot v5.4s, v17.16b, v29.4b[3]", 0x199be8e341551f9cull},
    {case_37, "sudot v5.4s, v17.16b, v29.4b[3]", 0xe2190d5517af961bull},
    {case_38, "smmla v5.4s, v17.16b, v29.16b", 0x730c44da319b78d7ull},
    {case_39, "ummla v5.4s, v17.16b, v29.16b", 0xa70312f3fd745befull},
    {case_40, "usmmla v5.4s, v17.16b, v29.16b", 0xd9c680a195b2328aull},
    {case_41, "sqrdmlah v5.4h, v17.4h, v29.4h", 0xb336114e3ce2f94full},
    {case_42, "sqrdmlah v5.4h, v17.4h, v13.h[0]", 0xf8a13a2bcee8d9c6ull},
    {case_43, "sqrdmlah v5.4h, v17.4h, v13.h[1]", 0x7feab8344abbe7ddull},
    {case_44, "sqrdmlah v5.4h, v17.4h, v13.h[2]", 0x5b6ad60e248281f0ull},
    {case_45, "sqrdmlah v5.4h, v17.4h, v13.h[3]", 0xa87138bf7d8e6e29ull},
    {case_46, "sqrdmlah v5.4h, v17.4h, v13.h[4]", 0xa889d57bcf36c2ccull},
    {case_47, "sqrdmlah v5.4h, v17.4h, v13.h[5]", 0x7fad8e929e240230ull},
    {case_48, "sqrdmlah v5.4h, v17.4h, v13.h[6]", 0x1ffebc0fc64e4f97ull},
    {case_49, "sqrdmlah v5.4h, v17.4h, v13.h[7]", 0x4b4c4a45280a6e5aull},
    {case_50, "sqrdmlah v5.8h, v17.8h, v29.8h", 0xb27b26df2f113130ull},
    {case_51, "sqrdmlah v5.8h, v17.8h, v13.h[0]", 0x810f6ae75381d99cull},
    {case_52, "sqrdmlah v5.8h, v17.8h, v13.h[1]", 0xd10f1773dc332599ull},
    {case_53, "sqrdmlah v5.8h, v17.8h, v13.h[2]", 0xe36fe4961a5e69deull},
    {case_54, "sqrdmlah v5.8h, v17.8h, v13.h[3]", 0xb37b5e2d44c0b957ull},
    {case_55, "sqrdmlah v5.8h, v17.8h, v13.h[4]", 0x0a4b209548424ab9ull},
    {case_56, "sqrdmlah v5.8h, v17.8h, v13.h[5]", 0x3014901c6e9658c4ull},
    {case_57, "sqrdmlah v5.8h, v17.8h, v13.h[6]", 0x804ccf8e43ea0863ull},
    {case_58, "sqrdmlah v5.8h, v17.8h, v13.h[7]", 0x3446e21016f161f0ull},
    {case_59, "sqrdmlah v5.2s, v17.2s, v29.2s", 0xd73c9f6a9ee74f61ull},
    {case_60, "sqrdmlah v5.2s, v17.2s, v29.s[0]", 0xfcfb7c3e0965a768ull},
    {case_61, "sqrdmlah v5.2s, v17.2s, v29.s[1]", 0xa84a252fd930939full},
    {case_62, "sqrdmlah v5.2s, v17.2s, v29.s[2]", 0x06746e3b8187c92aull},
    {case_63, "sqrdmlah v5.2s, v17.2s, v29.s[3]", 0x3c7ac8dc75537cc1ull},
    {case_64, "sqrdmlah v5.4s, v17.4s, v29.4s", 0xceedb29b9622df0full},
    {case_65, "sqrdmlah v5.4s, v17.4s, v29.s[0]", 0x6999c7b01b2e332eull},
    {case_66, "sqrdmlah v5.4s, v17.4s, v29.s[1]", 0x9f529f38a7efa420ull},
    {case_67, "sqrdmlah v5.4s, v17.4s, v29.s[2]", 0x0ce4e26b48ca3950ull},
    {case_68, "sqrdmlah v5.4s, v17.4s, v29.s[3]", 0x86aa58bb1cb5c82eull},
    {case_69, "sqrdmlah h5, h17, h29", 0xba0f6a5cc4e893bdull},
    {case_70, "sqrdmlah h5, h17, v13.h[0]", 0xac54151647d9b705ull},
    {case_71, "sqrdmlah h5, h17, v13.h[3]", 0xe39e395f2e18056aull},
    {case_72, "sqrdmlah h5, h17, v13.h[7]", 0x176ddfc5745c6f60ull},
    {case_73, "sqrdmlah s5, s17, s29", 0x1862b9b6bf52b07dull},
    {case_74, "sqrdmlah s5, s17, v29.s[0]", 0xe8bb86e5fb89e059ull},
    {case_75, "sqrdmlah s5, s17, v29.s[3]", 0xfd846abd9f180d28ull},
    {case_76, "sqrdmlsh v5.4h, v17.4h, v29.4h", 0xcd46398a21e2170aull},
    {case_77, "sqrdmlsh v5.4h, v17.4h, v13.h[0]", 0x2827f5997e141176ull},
    {case_78, "sqrdmlsh v5.4h, v17.4h, v13.h[1]", 0x3d60a34b6bffcd38ull},
    {case_79, "sqrdmlsh v5.4h, v17.4h, v13.h[2]", 0x137defdc5de56d5eull},
    {case_80, "sqrdmlsh v5.4h, v17.4h, v13.h[3]", 0x97eaa87f3e83521aull},
    {case_81, "sqrdmlsh v5.4h, v17.4h, v13.h[4]", 0x27196ab426d21168ull},
    {case_82, "sqrdmlsh v5.4h, v17.4h, v13.h[5]", 0xc53fc3dcb02f4717ull},
    {case_83, "sqrdmlsh v5.4h, v17.4h, v13.h[6]", 0xf66331bdfa85fb80ull},
    {case_84, "sqrdmlsh v5.4h, v17.4h, v13.h[7]", 0x180d491777bcef75ull},
    {case_85, "sqrdmlsh v5.8h, v17.8h, v29.8h", 0xd5f129da6341c827ull},
    {case_86, "sqrdmlsh v5.8h, v17.8h, v13.h[0]", 0xf44e71815ebec764ull},
    {case_87, "sqrdmlsh v5.8h, v17.8h, v13.h[1]", 0x74992db0d31e9a35ull},
    {case_88, "sqrdmlsh v5.8h, v17.8h, v13.h[2]", 0xf357afb34e2fb915ull},
    {case_89, "sqrdmlsh v5.8h, v17.8h, v13.h[3]", 0xa00dc024aaaf4818ull},
    {case_90, "sqrdmlsh v5.8h, v17.8h, v13.h[4]", 0x0bc94f8303105ffeull},
    {case_91, "sqrdmlsh v5.8h, v17.8h, v13.h[5]", 0xa82cdea0c6e101eaull},
    {case_92, "sqrdmlsh v5.8h, v17.8h, v13.h[6]", 0x50f827f66330127full},
    {case_93, "sqrdmlsh v5.8h, v17.8h, v13.h[7]", 0x78d84e88644bae42ull},
    {case_94, "sqrdmlsh v5.2s, v17.2s, v29.2s", 0x6376605155319a4dull},
    {case_95, "sqrdmlsh v5.2s, v17.2s, v29.s[0]", 0xf1b65f1dc19f4987ull},
    {case_96, "sqrdmlsh v5.2s, v17.2s, v29.s[1]", 0x7569623a24800ee1ull},
    {case_97, "sqrdmlsh v5.2s, v17.2s, v29.s[2]", 0xb5738111922c0377ull},
    {case_98, "sqrdmlsh v5.2s, v17.2s, v29.s[3]", 0xdbf0a1c28332014bull},
    {case_99, "sqrdmlsh v5.4s, v17.4s, v29.4s", 0x7ee8e92ca81f536dull},
    {case_100, "sqrdmlsh v5.4s, v17.4s, v29.s[0]", 0xa7a1f9e9c0dff559ull},
    {case_101, "sqrdmlsh v5.4s, v17.4s, v29.s[1]", 0xb1b8e8b2db4612e8ull},
    {case_102, "sqrdmlsh v5.4s, v17.4s, v29.s[2]", 0x716016ca6edd3bb0ull},
    {case_103, "sqrdmlsh v5.4s, v17.4s, v29.s[3]", 0x5bcc58ac56a8058full},
    {case_104, "sqrdmlsh h5, h17, h29", 0x387ee17e54a805d3ull},
    {case_105, "sqrdmlsh h5, h17, v13.h[0]", 0x5b2ca7b395bcb92aull},
    {case_106, "sqrdmlsh h5, h17, v13.h[3]", 0xcb819982cd10eaecull},
    {case_107, "sqrdmlsh h5, h17, v13.h[7]", 0xe82142a2b7f5b8a5ull},
    {case_108, "sqrdmlsh s5, s17, s29", 0x7a1c4462e677c001ull},
    {case_109, "sqrdmlsh s5, s17, v29.s[0]", 0x8ca0d7d802ecb392ull},
    {case_110, "sqrdmlsh s5, s17, v29.s[3]", 0x1031de3e2ce69483ull},
    {case_111, "fcmla v5.2s, v17.2s, v29.2s, #0", 0x79600b464f4f9047ull},
    {case_112, "fcmla v5.2s, v17.2s, v29.2s, #90", 0x9f628c11b4427029ull},
    {case_113, "fcmla v5.2s, v17.2s, v29.2s, #180", 0xd5ed1aa8f3db3094ull},
    {case_114, "fcmla v5.2s, v17.2s, v29.2s, #270", 0x89a12ee674cf90f5ull},
    {case_115, "fcadd v5.2s, v17.2s, v29.2s, #90", 0x5c7dd467124545edull},
    {case_116, "fcadd v5.2s, v17.2s, v29.2s, #270", 0x6a270634cac6b980ull},
    {case_117, "fcmla v5.4s, v17.4s, v29.4s, #0", 0xe1a77c58baeda3c6ull},
    {case_118, "fcmla v5.4s, v17.4s, v29.4s, #90", 0xbd7430068c783b20ull},
    {case_119, "fcmla v5.4s, v17.4s, v29.4s, #180", 0x2cd083e9eb177a3eull},
    {case_120, "fcmla v5.4s, v17.4s, v29.4s, #270", 0x6760737cdca081b3ull},
    {case_121, "fcadd v5.4s, v17.4s, v29.4s, #90", 0xe1e4b3a41034bb51ull},
    {case_122, "fcadd v5.4s, v17.4s, v29.4s, #270", 0x41410e986a7cc93eull},
    {case_123, "fcmla v5.2d, v17.2d, v29.2d, #0", 0x904d71db832ccaacull},
    {case_124, "fcmla v5.2d, v17.2d, v29.2d, #90", 0x21c6ba7f6024dc2eull},
    {case_125, "fcmla v5.2d, v17.2d, v29.2d, #180", 0x014a71fd49f5968full},
    {case_126, "fcmla v5.2d, v17.2d, v29.2d, #270", 0x626803fa4f24341eull},
    {case_127, "fcadd v5.2d, v17.2d, v29.2d, #90", 0xe782d524adc46152ull},
    {case_128, "fcadd v5.2d, v17.2d, v29.2d, #270", 0xb0aec695fd743046ull},
    {case_129, "fcmla v5.4s, v17.4s, v29.s[0], #0", 0x227714cc013ded9eull},
    {case_130, "fcmla v5.4s, v17.4s, v29.s[0], #90", 0xe56b9cd545309989ull},
    {case_131, "fcmla v5.4s, v17.4s, v29.s[0], #180", 0xfa0fbd427d2e7d5aull},
    {case_132, "fcmla v5.4s, v17.4s, v29.s[0], #270", 0xc680fd7002a184dbull},
    {case_133, "fcmla v5.4s, v17.4s, v29.s[1], #0", 0xecebe5cc2f88d5e3ull},
    {case_134, "fcmla v5.4s, v17.4s, v29.s[1], #90", 0xb0973ffcdedc2ff4ull},
    {case_135, "fcmla v5.4s, v17.4s, v29.s[1], #180", 0x9d0097b478c02613ull},
    {case_136, "fcmla v5.4s, v17.4s, v29.s[1], #270", 0xc03b52836054a552ull},
    {case_137, "frint32z v5.2s, v17.2s", 0x7b1a5c6bda5da89dull},
    {case_138, "frint32z v5.4s, v17.4s", 0x28f96975e3a148b7ull},
    {case_139, "frint32z v5.2d, v17.2d", 0x65a3ac550eadb648ull},
    {case_140, "frint32z s5, s17", 0xf570d2ecec6aebe6ull},
    {case_141, "frint32z d5, d17", 0xc5728f2dcb9ee622ull},
    {case_142, "frint32x v5.2s, v17.2s", 0x8dcd0c2ccec5cebfull},
    {case_143, "frint32x v5.4s, v17.4s", 0xcd808a216a2453a2ull},
    {case_144, "frint32x v5.2d, v17.2d", 0x6eae0c83e346a15cull},
    {case_145, "frint32x s5, s17", 0x0682ca6c45e7ce2full},
    {case_146, "frint32x d5, d17", 0xb26274003164a222ull},
    {case_147, "frint64z v5.2s, v17.2s", 0x3ee40c22006d5964ull},
    {case_148, "frint64z v5.4s, v17.4s", 0x5741eda4f20444eeull},
    {case_149, "frint64z v5.2d, v17.2d", 0xdb5ea9afa45515c3ull},
    {case_150, "frint64z s5, s17", 0x735e6569bec24624ull},
    {case_151, "frint64z d5, d17", 0xb9eae7940f2a06e3ull},
    {case_152, "frint64x v5.2s, v17.2s", 0x7d4d46143ca5c301ull},
    {case_153, "frint64x v5.4s, v17.4s", 0x61ff8affd405a101ull},
    {case_154, "frint64x v5.2d, v17.2d", 0x296faf8671e38443ull},
    {case_155, "frint64x s5, s17", 0x8388ac03435a3bdbull},
    {case_156, "frint64x d5, d17", 0x53e74763cc08167full},
    {case_157, "fjcvtzs w9, d17", 0x76cf617f71d45540ull},
    {case_158, "fjcvtzs wzr, d17", 0x73a9c31eacfb0693ull},
    {case_159, "cfinv", 0xcc5dd541316ea153ull},
    {case_160, "xaflag", 0xd7f05c8ee17a0611ull},
    {case_161, "axflag", 0xd3db8f8d3ad252e8ull},
    {case_162, "rmif x10, #0, #15", 0x64a1bf7974e71a12ull},
    {case_163, "rmif x10, #0, #10", 0x542e6ca6fcf39899ull},
    {case_164, "rmif x10, #0, #5", 0xc2a1d155cb1643a8ull},
    {case_165, "rmif x10, #1, #15", 0xf3e5fed52f9d5394ull},
    {case_166, "rmif x10, #1, #10", 0xb5279b220bb70a2bull},
    {case_167, "rmif x10, #1, #5", 0xec18d62848fa0bb9ull},
    {case_168, "rmif x10, #28, #15", 0x6ac0136da6425feeull},
    {case_169, "rmif x10, #28, #10", 0x758965cb37947a44ull},
    {case_170, "rmif x10, #28, #5", 0x7a9a3c4a7d149e44ull},
    {case_171, "rmif x10, #31, #15", 0xc3e75eceb9ad33d7ull},
    {case_172, "rmif x10, #31, #10", 0x2bb9a21c107c3ad8ull},
    {case_173, "rmif x10, #31, #5", 0x85568b3d9eac8ba0ull},
    {case_174, "rmif x10, #63, #15", 0x936663a8ca365dc7ull},
    {case_175, "rmif x10, #63, #10", 0x879b92e08a07d1b4ull},
    {case_176, "rmif x10, #63, #5", 0x6e71a20ac70d7c49ull},
    {case_177, "rmif xzr, #3, #6", 0x891f3416b1bafe59ull},
    {case_178, "setf8 w10", 0x246ad14c8bdd398cull},
    {case_179, "setf16 w10", 0x7c2a4f2c2a0d491dull},
    {case_180, "setf8 wzr", 0xaab899da4814dad6ull},
    {case_181, "setf16 wzr", 0x051a115c9015fb0dull},
};
#define CASES (sizeof(cases) / sizeof(cases[0]))

static uint64_t seed;
static uint64_t rnd(void) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed * 0x2545f4914f6cdd1dull;
}

static const uint64_t doubles[] = {
    0, 0x8000000000000000, 0x3fe0000000000000, 0xbff8000000000000, 0x4004000000000000,
    0x41dfffffffc00000, 0x41dfffffffe00000, 0x41e0000000000000, 0xc1e0000000000000, 0xc1e0000000100000,
    0xc1e0000000200000, 0x41f0000000000000, 0x41f0000012345678, 0xc3412345678abcde, 0x4330000000000001,
    0x43dfffffffffffff, 0x43e0000000000000, 0xc3e0000000000000, 0xc3e0000000000001, 0x43efffffffffffff,
    0x4540000000000001, 0xc7e0000000000000, 0x7ff0000000000000, 0xfff0000000000000, 0x7ff8000000000000,
    0xfff8000000001234, 0x7ff0000000000001, 1, 0x800fffffffffffff, 0x7fefffffffffffff, 0x40091eb851eb851f,
    0xbfefffffffffffff,
};
static const uint32_t floats[] = {
    0, 0x80000000, 0x3f000000, 0xbfc00000, 0x40200000, 0x4effffff, 0x4f000000, 0xcf000000, 0xcf000001,
    0x5effffff, 0x5f000000, 0xdf000000, 0xdf000001, 0x7f800000, 0xff800000, 0x7fc00000, 0xffc01234,
    0x7f800001, 1, 0x807fffff, 0x7f7fffff, 0x4048f5c3, 0xbf7fffff, 0x4b000001,
};

// Sixteen bytes: random, integers at the ends of their range, doubles or floats.
static void numbers(uint8_t *to, int kind) {
    static const uint16_t ends[] = {0x8000, 0x7fff, 0xffff, 0, 1, 0x4000, 0xc000, 0x80ff, 0x807f};
    uint64_t v[2] = {rnd(), rnd()};
    memcpy(to, v, 16);
    if (kind == 1)
        for (int i = 0; i < 8; i++)
            memcpy(to + i * 2, &ends[rnd() % 9], 2);
    if (kind == 2)
        for (int i = 0; i < 2; i++)
            memcpy(to + i * 8, &doubles[rnd() % (sizeof(doubles) / 8)], 8);
    if (kind == 3)
        for (int i = 0; i < 4; i++)
            memcpy(to + i * 4, &floats[rnd() % (sizeof(floats) / 4)], 4);
}

static uint64_t run(unsigned c) {
    uint64_t hash = 0xcbf29ce484222325ull;
    seed = 0x9e3779b97f4a7c15ull + c;
    for (int i = 0; i < 1600; i++) {
        struct st s;
        numbers(s.d, i % 4);
        numbers(s.n, i % 4);
        numbers(s.m, i % 4);
        s.x = rnd();
        if (i & 8)
            s.x &= rnd() & 0x8080c001;
        s.nzcv = (rnd() & 15) << 28;
        s.fpsr = 0;
        s.fpcr = (uint64_t) (i / 4 % 4) << 22;
        cases[c].fn(&s);
        s.fpsr &= 0x0800001f;
        for (unsigned b = 0; b < sizeof(s); b++)
            hash = (hash ^ ((const uint8_t *) &s)[b]) * 0x100000001b3ull;
    }
    return hash;
}

#ifndef PRINT_GOLDEN
static void features(void) {
    unsigned long want = 1ul << 12 | 1ul << 13 | 1ul << 14 | 1ul << 20 | 1ul << 27;
    unsigned long want2 = 1ul << 7 | 1ul << 8 | 1ul << 13;
    unsigned long hwcap = getauxval(16), hwcap2 = getauxval(26);
    test_check((hwcap & want) == want, "AT_HWCAP %#lx has %#lx", hwcap, want);
    test_check((hwcap2 & want2) == want2, "AT_HWCAP2 %#lx has %#lx", hwcap2, want2);
    if (hwcap & 1ul << 11) {
        uint64_t isar0, isar1;
        __asm__("mrs %0, S3_0_C0_C6_0" : "=r"(isar0)); // ID_AA64ISAR0_EL1
        __asm__("mrs %0, S3_0_C0_C6_1" : "=r"(isar1)); // ID_AA64ISAR1_EL1
        test_check((isar0 >> 28 & 15) >= 1 && (isar0 >> 44 & 15) >= 1 && (isar0 >> 52 & 15) >= 2,
                "ID_AA64ISAR0_EL1 %#llx: RDM, DP and TS", (unsigned long long) isar0);
        test_check((isar1 >> 12 & 15) >= 1 && (isar1 >> 16 & 15) >= 1 && (isar1 >> 32 & 15) >= 1 && (isar1 >> 52 & 15) >= 1,
                "ID_AA64ISAR1_EL1 %#llx: JSCVT, FCMA, FRINTTS and I8MM", (unsigned long long) isar1);
    }
    char line[1024];
    int found = 0;
    FILE *f = fopen("/proc/cpuinfo", "r");
    while (f != NULL && !found && fgets(line, sizeof(line), f) != NULL) {
        if (strncmp(line, "Features", 8) != 0)
            continue;
        found = 1;
        static const char *const names[] = {" asimdrdm", " jscvt", " fcma", " asimddp", " flagm", " flagm2", " frint", " i8mm"};
        line[strcspn(line, "\n")] = ' ';
        for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            const char *at = strstr(line, names[i]);
            while (at != NULL && at[strlen(names[i])] != ' ')
                at = strstr(at + 1, names[i]);
            test_check(at != NULL, "/proc/cpuinfo lists%s", names[i]);
        }
    }
    if (f != NULL)
        fclose(f);
    test_check(found, "/proc/cpuinfo has a Features line");
}
#endif

int main(int argc, char **argv) {
#ifdef PRINT_GOLDEN
    (void) argc, (void) argv;
    for (unsigned c = 0; c < CASES; c++)
        printf("0x%016llxull\n", (unsigned long long) run(c));
    return 0;
#else
    test_init(argc, argv);
    features();
    for (unsigned c = 0; c < CASES; c++) {
        uint64_t got = run(c);
        test_check(got == cases[c].want, "%s: %#llx, not %#llx", cases[c].name, (unsigned long long) got,
                (unsigned long long) cases[c].want);
    }
    return finish_suite("simd_ext");
#endif
}
#else
int main(int argc, char **argv) {
    test_init(argc, argv);
    printf("simd_ext: SKIP (arm64 only)\n");
    return 0;
}
#endif
