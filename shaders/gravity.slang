[[vk::binding(0, 0)]] StructuredBuffer<float2> pos;
[[vk::binding(2, 0)]] RWStructuredBuffer<float2> acc;
[[vk::binding(3, 0)]] cbuffer Params { float attr; float rad; uint n; float pad; };

[numthreads(64, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= n) return;
    float2 a = float2(0.0, 0.0);
    for (uint j = 0u; j < n; ++j) {
        if (j == id.x) continue;
        float2 d = pos[j] - pos[id.x];
        float dist = length(d);
        if (dist > rad) a += (attr / (dist * dist * dist)) * d;
    }
    acc[id.x] = a;
}
