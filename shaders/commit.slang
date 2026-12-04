// Accepts the converged step: x = x', v = v', a = (v' - v) / dt (predictor of the next step),
// and refreshes the float positions the renderer draws.
#include "common.slang"

[[vk::binding(0, 0)]] RWStructuredBuffer<double2> pos;
[[vk::binding(1, 0)]] RWStructuredBuffer<Vel128> vel;
[[vk::binding(2, 0)]] RWStructuredBuffer<double2> acc;
[[vk::binding(3, 0)]] StructuredBuffer<double2> posIn;
[[vk::binding(5, 0)]] StructuredBuffer<Vel128> velNew;
[[vk::binding(7, 0)]] RWStructuredBuffer<float2> render;
[[vk::binding(9, 0)]] ConstantBuffer<SimParams> P;

[numthreads(WORKGROUP_SIZE, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= P.n)
        return;
    const Vel128 v = vel[i];
    const Vel128 vn = velNew[i];
    acc[i] = double2(i128ToDouble(i128Sub(vn.x, v.x), P.vQuantum), i128ToDouble(i128Sub(vn.y, v.y), P.vQuantum)) / P.dt;
    vel[i] = vn;
    const double2 x = posIn[i];
    pos[i] = x;
    render[i] = float2(x);
}
