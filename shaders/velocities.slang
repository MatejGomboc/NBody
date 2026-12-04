[[vk::binding(1, 0)]] RWStructuredBuffer<float2> vel;
[[vk::binding(2, 0)]] StructuredBuffer<float2> acc;
[[vk::binding(3, 0)]] cbuffer Params { float dt; float maxVel; uint n; float pad; };

[numthreads(64, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= n) return;
    vel[id.x] += (dt * 0.5) * acc[id.x];
    float s = length(vel[id.x]);
    if (s > maxVel) vel[id.x] = (maxVel / s) * vel[id.x];
}
