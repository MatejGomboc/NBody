// Shared declarations of the N-body compute kernels.
//
// State: positions in double precision; velocities in 128-bit two's-complement fixed point
// (v = int128 * vQuantum, vQuantum a power of two). Every pair impulse is quantised to int128 with a
// rounding that is odd-symmetric, q(-f) == -q(f), and the pair impulse itself is exactly antisymmetric
// in IEEE arithmetic, so the integer sum of all impulses of a step is exactly zero: total momentum is
// conserved bit for bit, independent of N and of the order of summation.

static const uint WORKGROUP_SIZE = 128;
static const double TWO_POW_64 = 18446744073709551616.0;
static const double TWO_POW_M64 = 1.0 / 18446744073709551616.0;

// One uniform block for every kernel (std140: the doubles first, then the 32-bit members).
struct SimParams {
    double dt;       // time step
    double G;        // G * mass of one point
    double eps2;     // Plummer softening length squared (> 0)
    double vQuantum; // velocity represented by 1 unit of the fixed-point integer
    double vScale;   // 1 / vQuantum
    // The rounding constants of the exact summation, each twice: (f + a) - b with a == b only known at run
    // time, so no compiler can fold the rounding away (slangc does fold (f + C) - C for a literal C).
    double splitHiA, splitHiB; // 1.5 * 2^98
    double splitLoA, splitLoB; // 1.5 * 2^52
    // Optional fixed halo: a Plummer sphere of G*M = haloGM and core radius sqrt(haloA2) at the origin
    // (0 = none). It acts like one extra, immovable point, so energy and angular momentum stay conserved;
    // linear momentum is then exchanged with the halo and is not.
    double haloGM;
    double haloA2;
    uint n;          // number of points
    uint pad;
};

// Per-iteration constants, selected with a dynamic uniform-buffer offset.
struct IterParams {
    uint k; // index of this fixed-point iteration
};

// flags[k] != 0: iteration k moved some x' (it was not yet at a fixed point). flags[OVERFLOW_FLAG] != 0:
// a pair impulse exceeded the range of the exact two-level summation. All reset by predict.
static const uint MAX_ITERATIONS = 32;
static const uint OVERFLOW_FLAG = MAX_ITERATIONS;
static const uint NUM_FLAGS = MAX_ITERATIONS + 1;

// Exact summation of pair impulses (in fixed-point units) in doubles. Each impulse f is split as
//   h = f rounded to a multiple of 2^46,  l = f - h (exact),  lq = l rounded to an integer,
// both by (x + C) - C, i.e. round-half-to-even, which is odd-symmetric. Up to 128 = 2^7 values of
// |lq| <= 2^45 sum exactly below 2^53, and so do 128 values of |h| <= 2^92 on the 2^46 grid. Per tile
// the two exact sums go into the 128-bit accumulator. Together: each pair contributes exactly
// round-half-even(f), the same integer for i and (negated) for j.
static const double SPLIT_MAX = 4951760157141521099596496896.0;           // 2^92

struct I128 {
    uint64_t lo;
    uint64_t hi;
};

struct Vel128 {
    I128 x;
    I128 y;
};

I128 i128Add(I128 a, I128 b)
{
    I128 r;
    r.lo = a.lo + b.lo;
    r.hi = a.hi + b.hi + (r.lo < a.lo ? 1ull : 0ull);
    return r;
}

I128 i128Neg(I128 a)
{
    I128 r;
    r.lo = ~a.lo + 1ull;
    r.hi = ~a.hi + (r.lo == 0ull ? 1ull : 0ull);
    return r;
}

I128 i128Sub(I128 a, I128 b)
{
    return i128Add(a, i128Neg(b));
}

bool i128IsNegative(I128 a)
{
    return (a.hi >> 63) != 0ull;
}

// Fixed-point value of f * scale, truncated towards zero; exactly odd-symmetric.
I128 i128FromDouble(double f, double scale)
{
    const double y = abs(f) * scale;
    const double h = floor(y * TWO_POW_M64);
    const double l = y - h * TWO_POW_64; // exact: only drops the bits of h
    I128 r;
    r.lo = uint64_t(l);
    r.hi = uint64_t(h);
    return f < 0.0 ? i128Neg(r) : r;
}

double i128ToDouble(I128 a, double quantum)
{
    const bool neg = i128IsNegative(a);
    const I128 m = neg ? i128Neg(a) : a;
    const double d = (double(m.hi) * TWO_POW_64 + double(m.lo)) * quantum;
    return neg ? -d : d;
}

double2 velToDouble(Vel128 v, double quantum)
{
    return double2(i128ToDouble(v.x, quantum), i128ToDouble(v.y, quantum));
}
