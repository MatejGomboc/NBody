[[vk::binding(0, 0)]] RWStructuredBuffer<float2> pos;
[[vk::binding(1, 0)]] RWStructuredBuffer<float2> vel;
[[vk::binding(2, 0)]] StructuredBuffer<float2> acc;
[[vk::binding(3, 0)]] cbuffer Params { float dt; float maxPos; float maxVel; uint n; };

[numthreads(64, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= n) return;
    float dt2 = dt * 0.5;
    vel[id.x] += dt2 * acc[id.x];
    float s = length(vel[id.x]);
    if (s > maxVel) vel[id.x] = (maxVel / s) * vel[id.x];
    pos[id.x] += dt * vel[id.x];
    if (pos[id.x].x > maxPos) { pos[id.x].x = maxPos; vel[id.x].x = -vel[id.x].x; }
    if (pos[id.x].x < -maxPos) { pos[id.x].x = -maxPos; vel[id.x].x = -vel[id.x].x; }
    if (pos[id.x].y > maxPos) { pos[id.x].y = maxPos; vel[id.x].y = -vel[id.x].y; }
    if (pos[id.x].y < -maxPos) { pos[id.x].y = -maxPos; vel[id.x].y = -vel[id.x].y; }
}
