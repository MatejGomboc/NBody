[[vk::binding(0, 0)]] StructuredBuffer<float2> pos;
[[vk::binding(1, 0)]] RWStructuredBuffer<float2> vel;
[[vk::binding(2, 0)]] RWStructuredBuffer<float2> acc;
[[vk::binding(3, 0)]] cbuffer Params { float dt; float maxVel; float attr; float rad; uint n; };
[[vk::binding(4, 0)]] RWStructuredBuffer<float> pePartial;

[numthreads(128, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID) {
    uint i = id.x;
    float pe = 0.0;
    float pec = 0.0;
    if (i < n) {
        float2 p = pos[i];
        float2 a = float2(0.0, 0.0);
        for (uint j = 0u; j < n; ++j) {
            if (j == i) continue;
            float2 d = pos[j] - p;
            float dist = length(d);
            if (dist > rad) {
                a += (attr / (dist * dist * dist)) * d;
                float term = -0.5 * attr / dist;
                float t = pe + term;
                pec += (abs(pe) >= abs(term)) ? (pe - t) + term : (term - t) + pe;
                pe = t;
            }
        }
        acc[i] = a;
        vel[i] += (dt * 0.5) * a;
        float s = length(vel[i]);
        if (s > maxVel) vel[i] = (maxVel / s) * vel[i];
    }
    pePartial[gid.x * 128u + id.x] = pe + pec;
}
