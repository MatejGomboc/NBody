#ifndef FIXEDPOINT_H
#define FIXEDPOINT_H

#include <cmath>
#include <cstdint>

// Host mirror of the 128-bit fixed-point helpers in shaders/common.slang.
// GPU layout per component: { uint64 lo; uint64 hi; } (two's complement), i.e. little-endian __int128.

using i128 = __int128;

struct Vel128 {
    uint64_t xlo, xhi, ylo, yhi;
};
static_assert(sizeof(Vel128) == 32);

namespace FixedPoint {

inline constexpr double TWO_POW_64 = 18446744073709551616.0;

inline i128 make(uint64_t lo, uint64_t hi)
{
    return static_cast<i128>((static_cast<unsigned __int128>(hi) << 64) | lo);
}

inline uint64_t lo(i128 v) { return static_cast<uint64_t>(static_cast<unsigned __int128>(v)); }
inline uint64_t hi(i128 v) { return static_cast<uint64_t>(static_cast<unsigned __int128>(v) >> 64); }

// f * scale truncated towards zero; odd-symmetric (same rule as the shaders).
inline i128 fromDouble(double f, double scale)
{
    const double y = std::fabs(f) * scale;
    const double h = std::floor(y / TWO_POW_64);
    const double l = y - h * TWO_POW_64;
    const i128 m = make(static_cast<uint64_t>(l), static_cast<uint64_t>(h));
    return f < 0.0 ? -m : m;
}

inline double toDouble(i128 v, double quantum)
{
    const bool neg = v < 0;
    const unsigned __int128 m = neg ? static_cast<unsigned __int128>(-v) : static_cast<unsigned __int128>(v);
    const double d = (static_cast<double>(static_cast<uint64_t>(m >> 64)) * TWO_POW_64 + static_cast<double>(static_cast<uint64_t>(m))) * quantum;
    return neg ? -d : d;
}

inline Vel128 pack(i128 x, i128 y) { return { lo(x), hi(x), lo(y), hi(y) }; }
inline i128 unpackX(const Vel128& v) { return make(v.xlo, v.xhi); }
inline i128 unpackY(const Vel128& v) { return make(v.ylo, v.yhi); }

}

#endif // FIXEDPOINT_H
