// Per-point contributions to the conserved quantities, in double precision with compensated sums:
// kinetic energy, potential energy (each pair split half-half), angular momentum.
#include "common.slang"

struct Diag {
    double kinetic;
    double potential;
    double angular;
    double pad;
};

[[vk::binding(0, 0)]] StructuredBuffer<double2> pos;
[[vk::binding(1, 0)]] StructuredBuffer<Vel128> vel;
[[vk::binding(8, 0)]] RWStructuredBuffer<Diag> diag;
[[vk::binding(9, 0)]] ConstantBuffer<SimParams> P;

[numthreads(WORKGROUP_SIZE, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    const uint n = P.n;
    if (i >= n)
        return;
    const double2 xi = pos[i];
    double sum = 0.0;
    double comp = 0.0;
    for (uint j = 0; j < n; ++j) {
        if (j == i)
            continue;
        const double2 d = xi - pos[j];
        const double term = -0.5 * P.G / sqrt(dot(d, d) + P.eps2);
        const double t = sum + term;
        comp += abs(sum) >= abs(term) ? (sum - t) + term : (term - t) + sum;
        sum = t;
    }
    const double2 v = velToDouble(vel[i], P.vQuantum);
    Diag r;
    r.kinetic = 0.5 * dot(v, v);
    r.potential = (sum + comp) - P.haloGM / sqrt(dot(xi, xi) + P.haloA2); // halo: the whole term, it does not move
    r.angular = xi.x * v.y - xi.y * v.x;
    r.pad = 0.0;
    diag[i] = r;
}
