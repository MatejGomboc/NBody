// Predictor for the implicit step: x' = x + dt v + dt^2/2 a, with a from the previous step.
#include "common.slang"

[[vk::binding(0, 0)]] StructuredBuffer<double2> pos;
[[vk::binding(1, 0)]] StructuredBuffer<Vel128> vel;
[[vk::binding(2, 0)]] StructuredBuffer<double2> acc;
[[vk::binding(4, 0)]] RWStructuredBuffer<double2> posOut;
[[vk::binding(9, 0)]] ConstantBuffer<SimParams> P;
[[vk::binding(10, 0)]] RWStructuredBuffer<uint> flags;

[numthreads(WORKGROUP_SIZE, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i == 0)
        for (uint k = 0; k < NUM_FLAGS; ++k)
            flags[k] = 0;
    if (i >= P.n)
        return;
    const double dt = P.dt;
    posOut[i] = pos[i] + dt * velToDouble(vel[i], P.vQuantum) + (0.5 * dt * dt) * acc[i];
}
