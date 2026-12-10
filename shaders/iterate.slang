// One fixed-point iteration of the energy- and momentum-conserving discrete-gradient step
// (Greenspan / LaBudde-Greenspan) for the Plummer-softened potential V(r) = -G / sqrt(r^2 + eps^2):
//
//   v'_i = v_i + dt * sum_j F_ij,   x'_i = x_i + dt (v_i + v'_i) / 2,
//   F_ij = -(V(r'_ij) - V(r_ij)) / (r'_ij - r_ij) * (d'_ij + d_ij) / (r'_ij + r_ij)
//        = -G (d_ij + d'_ij) / ((s + s') s s'),   d_ij = x_i - x_j,  s = sqrt(|d_ij|^2 + eps^2).
//
// The closed form has no cancellation. At the fixed point the scheme conserves the total energy
// exactly (in exact arithmetic) and linear and angular momentum. posIn holds the current guess of x';
// this pass writes the next guess to posOut and v' to velNew.
#include "common.slang"

[[vk::binding(0, 0)]] StructuredBuffer<double2> pos;
[[vk::binding(1, 0)]] StructuredBuffer<Vel128> vel;
[[vk::binding(3, 0)]] StructuredBuffer<double2> posIn;
[[vk::binding(4, 0)]] RWStructuredBuffer<double2> posOut;
[[vk::binding(5, 0)]] RWStructuredBuffer<Vel128> velNew;
[[vk::binding(6, 0)]] RWStructuredBuffer<double> residual;
[[vk::binding(9, 0)]] ConstantBuffer<SimParams> P;
[[vk::binding(10, 0)]] RWStructuredBuffer<uint> flags;
[[vk::binding(11, 0)]] ConstantBuffer<IterParams> I;

groupshared double2 tileX[WORKGROUP_SIZE];
groupshared double2 tileXn[WORKGROUP_SIZE];

[numthreads(WORKGROUP_SIZE, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID)
{
    const uint n = P.n;
    const uint i = id.x;
    // The previous iteration moved nothing beyond rounding level: the solution has converged, so only pass it on.
    // (A uniform branch: every invocation reads the same flag.)
    if (I.k > 0 && flags[I.k - 1] == 0) {
        if (i < n)
            posOut[i] = posIn[i];
        return;
    }
    const bool active = i < n;
    const double2 xi = active ? pos[i] : double2(0.0, 0.0);
    const double2 xni = active ? posIn[i] : double2(0.0, 0.0);
    const double eps2 = P.eps2;
    const double c = -P.G * P.dt * P.vScale; // impulse in fixed-point units per unit of the pair term
    I128 ax = { 0ull, 0ull };
    I128 ay = { 0ull, 0ull };
    double fmax = 0.0;

    for (uint base = 0; base < n; base += WORKGROUP_SIZE) {
        const uint j = base + lid.x;
        tileX[lid.x] = j < n ? pos[j] : double2(0.0, 0.0);
        tileXn[lid.x] = j < n ? posIn[j] : double2(0.0, 0.0);
        GroupMemoryBarrierWithGroupSync();
        const uint count = min(WORKGROUP_SIZE, n - base);
        if (active) {
            double2 sumHi = double2(0.0, 0.0);
            double2 sumLo = double2(0.0, 0.0);
            for (uint k = 0; k < count; ++k) {
                // The i == j term is exactly zero (d = d' = 0, eps > 0), so it needs no branch.
                const double2 d = xi - tileX[k];
                const double2 dn = xni - tileXn[k];
                const double s = sqrt(dot(d, d) + eps2);
                const double sn = sqrt(dot(dn, dn) + eps2);
                const double w = c / ((s + sn) * s * sn);
                const double2 f = w * (d + dn);
                const double2 h = (f + P.splitHiA) - P.splitHiB;
                sumHi += h;
                sumLo += ((f - h) + P.splitLoA) - P.splitLoB;
                fmax = max(fmax, max(abs(f.x), abs(f.y)));
            }
            ax = i128Add(ax, i128Add(i128FromDouble(sumHi.x, 1.0), i128FromDouble(sumLo.x, 1.0)));
            ay = i128Add(ay, i128Add(i128FromDouble(sumHi.y, 1.0), i128FromDouble(sumLo.y, 1.0)));
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (!active)
        return;
    if (fmax >= SPLIT_MAX)
        InterlockedOr(flags[OVERFLOW_FLAG], 1u);
    // The fixed halo: the same discrete-gradient term with the halo centre at the origin, x_j = x'_j = 0.
    if (P.haloGM > 0.0) {
        const double s = sqrt(dot(xi, xi) + P.haloA2);
        const double sn = sqrt(dot(xni, xni) + P.haloA2);
        const double2 f = (-P.haloGM * P.dt * P.vScale / ((s + sn) * s * sn)) * (xi + xni);
        ax = i128Add(ax, i128FromDouble(f.x, 1.0));
        ay = i128Add(ay, i128FromDouble(f.y, 1.0));
    }
    const Vel128 v = vel[i];
    Vel128 vn;
    vn.x = i128Add(v.x, ax);
    vn.y = i128Add(v.y, ay);
    velNew[i] = vn;
    // (v + v') / 2 summed exactly in fixed point, converted once.
    const double2 vmid = 0.5 * double2(i128ToDouble(i128Add(v.x, vn.x), P.vQuantum), i128ToDouble(i128Add(v.y, vn.y), P.vQuantum));
    const double2 xn = xi + P.dt * vmid;
    posOut[i] = xn;
    const double2 r = abs(xn - xni);
    residual[i] = max(r.x, r.y);
    // Converged when no coordinate moved by more than 2^-50 of its size (a few units in the last place):
    // rounding can leave the iteration flipping between neighbouring doubles for ever.
    if (any(abs(xn - xni) > 8.8817841970012523e-16 * abs(xn)))
        InterlockedOr(flags[I.k], 1u);
}
