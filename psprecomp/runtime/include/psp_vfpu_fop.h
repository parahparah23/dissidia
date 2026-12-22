// Pinned-operand-order float add / multiply for the VFPU paths.
//
// a + b and a * b are commutative for every value except two NaNs: then the result is one operand's NaN, chosen by
// operand ORDER (x86 addss/mulss: the first source; arm64 fadd/fmul: the first operand, a signalling NaN taking
// priority). Compilers may swap the operands of float add / multiply differently between compiled copies, which changes
// NaN results. So the interpreter (vfpu_ppsspp InterpreterVFPU.cpp), psp_vfpu_fast.h and vn:: (recomp.h; copied in
// crates/psp-emitter/src/vfpu_native.h, keep identical) all compute through these, with the order fixed by asm.
#pragma once

namespace psp_fop {

#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
static inline float fadd(float a, float b) { float r; __asm__("fadd %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b)); return r; }
static inline float fmul(float a, float b) { float r; __asm__("fmul %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b)); return r; }
#elif (defined(__x86_64__) || defined(__i386__)) && defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
static inline float fadd(float a, float b) { __asm__("addss %1, %0" : "+x"(a) : "x"(b)); return a; }
static inline float fmul(float a, float b) { __asm__("mulss %1, %0" : "+x"(a) : "x"(b)); return a; }
#else
static inline float fadd(float a, float b) { return a + b; }
static inline float fmul(float a, float b) { return a * b; }
#endif

}  // namespace psp_fop
