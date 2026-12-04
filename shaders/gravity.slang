[[vk::binding(0, 0)]] StructuredBuffer<float2> pos;
[[vk::binding(2, 0)]] RWStructuredBuffer<float2> acc;
[[vk::binding(3, 0)]] cbuffer Params { float attr; float rad; uint n; float pad; };

[numthreads(128, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= n) return;
    float2 p = pos[i];
    float2 a = float2(0.0, 0.0);
    for (uint j = 0u; j < n; ++j) {
        if (j == i) continue;
        float2 d = pos[j] - p;
        float dist = length(d);
        if (dist > rad) a += (attr / (dist * dist * dist)) * d;
    }
    acc[i] = a;
}
