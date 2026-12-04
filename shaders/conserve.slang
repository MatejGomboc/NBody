[[vk::binding(0, 0)]] StructuredBuffer<float2> pos;
[[vk::binding(1, 0)]] RWStructuredBuffer<float2> vel;
[[vk::binding(3, 0)]] cbuffer Params { float attr; float rad; float targetEnergy; uint n; };

groupshared float2 spsum[128];
groupshared float sksum[128];
groupshared float smean[2];
groupshared float sscale;

[numthreads(128, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID) {
    float2 psum = float2(0.0, 0.0);
    float2 pcomp = float2(0.0, 0.0);
    float ksum = 0.0;
    float kcomp = 0.0;
    for (uint i = id.x; i < n; i += 128u) {
        float2 v = vel[i];
        float2 t = psum + v;
        pcomp += select(abs(psum) >= abs(v), (psum - t) + v, (v - t) + psum);
        psum = t;
        float k = 0.5 * dot(v, v);
        float tk = ksum + k;
        kcomp += (abs(ksum) >= abs(k)) ? (ksum - tk) + k : (k - tk) + ksum;
        ksum = tk;
    }
    spsum[id.x] = psum + pcomp;
    sksum[id.x] = ksum + kcomp;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 64u; stride > 0u; stride >>= 1u) {
        if (id.x < stride) {
            spsum[id.x] += spsum[id.x + stride];
            sksum[id.x] += sksum[id.x + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (id.x == 0u) {
        float2 mean = spsum[0] / float(n);
        float ke = sksum[0] - float(n) * 0.5 * dot(mean, mean);
        float pe = 0.0;
        float pcomp_pe = 0.0;
        for (uint i = 0u; i < n; ++i) {
            for (uint j = i + 1u; j < n; ++j) {
                float dist = length(pos[j] - pos[i]);
                if (dist > rad) {
                    float term = -attr / dist;
                    float t = pe + term;
                    pcomp_pe += (abs(pe) >= abs(term)) ? (pe - t) + term : (term - t) + pe;
                    pe = t;
                }
            }
        }
        pe += pcomp_pe;
        float target_ke = targetEnergy - pe;
        sscale = (ke > 0.0 && target_ke > 0.0) ? sqrt(target_ke / ke) : 1.0;
        smean[0] = mean.x;
        smean[1] = mean.y;
    }
    GroupMemoryBarrierWithGroupSync();
    float2 mean = float2(smean[0], smean[1]);
    float s = sscale;
    for (uint i = id.x; i < n; i += 128u)
        vel[i] = (vel[i] - mean) * s;
}
