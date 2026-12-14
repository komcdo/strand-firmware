// A float that counts its operations, for estimating the engine's cost on the ESP8266 (which has
// no FPU, so every float add, multiply, compare and conversion is a library call).
// Used only by the host build with -DSTRAND_COUNT_OPS. There is deliberately no conversion from
// double, so a stray double literal in the engine fails to compile here.
#pragma once
#include <stdint.h>

namespace strand_count {
struct Ops { uint64_t add, mul, div, cmp, conv, sqrt; };
extern Ops g_ops;

struct CFloat {
    float v;
    CFloat() : v(0.0f) {}
    CFloat(float x) : v(x) {}                                   // a load: free
    CFloat(int x) : v((float)x) { g_ops.conv++; }               // int -> float
    CFloat(unsigned x) : v((float)x) { g_ops.conv++; }
    CFloat(double) = delete;
    CFloat& operator+=(CFloat b) { g_ops.add++; v += b.v; return *this; }
    CFloat& operator-=(CFloat b) { g_ops.add++; v -= b.v; return *this; }
    CFloat& operator*=(CFloat b) { g_ops.mul++; v *= b.v; return *this; }
    CFloat& operator/=(CFloat b) { g_ops.div++; v /= b.v; return *this; }
};
inline CFloat operator+(CFloat a, CFloat b) { g_ops.add++; return CFloat(a.v + b.v); }
inline CFloat operator-(CFloat a, CFloat b) { g_ops.add++; return CFloat(a.v - b.v); }
inline CFloat operator*(CFloat a, CFloat b) { g_ops.mul++; return CFloat(a.v * b.v); }
inline CFloat operator/(CFloat a, CFloat b) { g_ops.div++; return CFloat(a.v / b.v); }
inline CFloat operator-(CFloat a) { return CFloat(-a.v); } // sign flip: integer xor
inline bool operator<(CFloat a, CFloat b) { g_ops.cmp++; return a.v < b.v; }
inline bool operator>(CFloat a, CFloat b) { g_ops.cmp++; return a.v > b.v; }
inline bool operator<=(CFloat a, CFloat b) { g_ops.cmp++; return a.v <= b.v; }
inline bool operator>=(CFloat a, CFloat b) { g_ops.cmp++; return a.v >= b.v; }
inline bool operator==(CFloat a, CFloat b) { g_ops.cmp++; return a.v == b.v; }
inline bool operator!=(CFloat a, CFloat b) { g_ops.cmp++; return a.v != b.v; }
} // namespace strand_count
