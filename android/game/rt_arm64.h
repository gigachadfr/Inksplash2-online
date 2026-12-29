// rt_arm64.h : the generated code on an ARM processor (build_game.sh puts it before everything: -include).
// The game was made for ARMv8. runtime/rt.h imitates that processor's arithmetic (which NaN wins, saturating conversions, CRC,
// barriers) for a PC; here one instruction does each of them, with the same result by definition. It is apart from rt.h
// because a change there makes every PC player compile the whole game again.
#pragma once
#ifdef __aarch64__
#define dmb_light dmb_light_pc
#define fixnan fixnan_pc
#define fixnan1 fixnan1_pc
#define faddS faddS_pc
#define fsubS fsubS_pc
#define fmulS fmulS_pc
#define fdivS fdivS_pc
#define fnmulS fnmulS_pc
#define fmlaS fmlaS_pc
#define fmlaA fmlaA_pc
#define fsqrtA fsqrtA_pc
#define fmaxA fmaxA_pc
#define fminA fminA_pc
#define fmaxnmA fmaxnmA_pc
#define fminnmA fminnmA_pc
#define fcvtzT fcvtzT_pc
#define vfop vfop_pc
#define crc32b crc32b_pc
#define crc32h crc32h_pc
#define crc32w crc32w_pc
#define crc32x crc32x_pc
#define crc32cb crc32cb_pc
#define crc32ch crc32ch_pc
#define crc32cw crc32cw_pc
#define crc32cx crc32cx_pc
#include "rt.h"
#undef dmb_light
#undef fixnan
#undef fixnan1
#undef faddS
#undef fsubS
#undef fmulS
#undef fdivS
#undef fnmulS
#undef fmlaS
#undef fmlaA
#undef fsqrtA
#undef fmaxA
#undef fminA
#undef fmaxnmA
#undef fminnmA
#undef fcvtzT
#undef vfop
#undef crc32b
#undef crc32h
#undef crc32w
#undef crc32x
#undef crc32cb
#undef crc32ch
#undef crc32cw
#undef crc32cx

// dmb ishld / ishst: on a PC the processor keeps that order by itself; not here
RT_INLINE void dmb_light() { __asm__ volatile("dmb ish" ::: "memory"); }

// (the operands stay in the order the game wrote them: with two NaNs the first one wins)
template <class F> RT_INLINE F fixnan(F r, F, F) { return r; }
template <class F> RT_INLINE F fixnan1(F r, F) { return r; }
#define A64_2(NAME, OP) template <class F> RT_INLINE F NAME(F a, F b) { F r; \
    if constexpr (sizeof(F) == 4) __asm__(OP " %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b)); else __asm__(OP " %d0, %d1, %d2" : "=w"(r) : "w"(a), "w"(b)); return r; }
A64_2(fmaxA, "fmax") A64_2(fminA, "fmin") A64_2(fmaxnmA, "fmaxnm") A64_2(fminnmA, "fminnm") A64_2(fnmulS, "fnmul")
#undef A64_2
template <class F> RT_INLINE F faddS(F a, F b) { return a + b; }
template <class F> RT_INLINE F fsubS(F a, F b) { return a - b; }
template <class F> RT_INLINE F fmulS(F a, F b) { return a * b; }
template <class F> RT_INLINE F fdivS(F a, F b) { return a / b; }
template <class F> RT_INLINE F fmlaA(F acc, F a, F b) { return std::fma(a, b, acc); }
template <class F> RT_INLINE F fmlaS(F acc, F a, F b) { return std::fma(a, b, acc); }
template <class F> RT_INLINE F fsqrtA(F a) { return sizeof(F) == 4 ? (F)__builtin_sqrtf((float)a) : (F)__builtin_sqrt((double)a); }
// float -> integer, toward zero, saturating, NaN -> 0 (in C, out of range is undefined: the instruction itself is asked for)
template <class I, class F> RT_INLINE I fcvtzT(F a) {
    static_assert(sizeof(I) == 4 || sizeof(I) == 8, "fcvtz");
    constexpr bool s = std::is_signed_v<I>;
    I r;
#define A64_CVT(R, V) do { if constexpr (s) __asm__("fcvtzs %" R "0, %" V "1" : "=r"(r) : "w"(a)); else __asm__("fcvtzu %" R "0, %" V "1" : "=r"(r) : "w"(a)); } while (0)
    if constexpr (sizeof(I) == 4 && sizeof(F) == 4) A64_CVT("w", "s");
    else if constexpr (sizeof(I) == 4) A64_CVT("w", "d");
    else if constexpr (sizeof(F) == 4) A64_CVT("x", "s");
    else A64_CVT("x", "d");
#undef A64_CVT
    return r;
}
template <int OP, int CNT, class F> RT_INLINE V128 vfop(const V128& a, const V128& b, const V128& acc) {
    using V = std::conditional_t<sizeof(F) == 4, vf32x4, vf64x2>;
    V x, y, r;
    memcpy(&x, &a, 16); memcpy(&y, &b, 16);
    if constexpr (OP == 0) r = x + y;
    else if constexpr (OP == 1) r = x - y;
    else if constexpr (OP == 2) r = x * y;
    else if constexpr (OP == 3) r = x / y;
    else {   // (written out: the compiler would swap the factors, and fmls negates the first)
        memcpy(&r, &acc, 16);
        if constexpr (sizeof(F) == 4) { if constexpr (OP == 4) __asm__("fmla %0.4s, %1.4s, %2.4s" : "+w"(r) : "w"(x), "w"(y)); else __asm__("fmls %0.4s, %1.4s, %2.4s" : "+w"(r) : "w"(x), "w"(y)); }
        else { if constexpr (OP == 4) __asm__("fmla %0.2d, %1.2d, %2.2d" : "+w"(r) : "w"(x), "w"(y)); else __asm__("fmls %0.2d, %1.2d, %2.2d" : "+w"(r) : "w"(x), "w"(y)); }
    }
    V128 o; memcpy(&o, &r, 16);
    if constexpr (CNT * sizeof(F) == 8) o.d[1] = 0;
    return o;
}
RT_INLINE u32 crc32b(u32 a, u32 v) { return __builtin_arm_crc32b(a, (u8)v); }
RT_INLINE u32 crc32h(u32 a, u32 v) { return __builtin_arm_crc32h(a, (u16)v); }
RT_INLINE u32 crc32w(u32 a, u32 v) { return __builtin_arm_crc32w(a, v); }
RT_INLINE u32 crc32x(u32 a, u64 v) { return __builtin_arm_crc32d(a, v); }
RT_INLINE u32 crc32cb(u32 a, u32 v) { return __builtin_arm_crc32cb(a, (u8)v); }
RT_INLINE u32 crc32ch(u32 a, u32 v) { return __builtin_arm_crc32ch(a, (u16)v); }
RT_INLINE u32 crc32cw(u32 a, u32 v) { return __builtin_arm_crc32cw(a, v); }
RT_INLINE u32 crc32cx(u32 a, u64 v) { return __builtin_arm_crc32cd(a, v); }
#endif
