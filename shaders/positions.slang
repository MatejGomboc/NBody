[[vk::binding(0, 0)]] RWStructuredBuffer<float2> pos;
[[vk::binding(1, 0)]] RWStructuredBuffer<float2> vel;
[[vk::binding(2, 0)]] StructuredBuffer<float2> acc;
[[vk::binding(3, 0)]] cbuffer Params { float dt; float maxPos; float maxVel; uint n; };

[numthreads(128, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= n) return;
    float dt2 = dt * 0.5;
    vel[i] += dt2 * acc[i];
    float s = length(vel[i]);
    if (s > maxVel) vel[i] = (maxVel / s) * vel[i];
    pos[i] += dt * vel[i];
    if (pos[i].x > maxPos) { pos[i].x = maxPos; vel[i].x = -vel[i].x; }
    if (pos[i].x < -maxPos) { pos[i].x = -maxPos; vel[i].x = -vel[i].x; }
    if (pos[i].y > maxPos) { pos[i].y = maxPos; vel[i].y = -vel[i].y; }
    if (pos[i].y < -maxPos) { pos[i].y = -maxPos; vel[i].y = -vel[i].y; }
}
