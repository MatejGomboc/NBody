[[vk::binding(1, 0)]] RWStructuredBuffer<float2> vel;
[[vk::binding(3, 0)]] cbuffer Params { float attr; float rad; float targetEnergy; uint n; uint gw; float2 targetMean; };
[[vk::binding(4, 0)]] StructuredBuffer<float> pePartial;

groupshared float2 spsum[128];
groupshared float sksum[128];
groupshared float spesum[128];
groupshared float smean[2];
groupshared float sscale;

[numthreads(128, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID) {
    float2 psum = float2(0.0, 0.0);
    float2 pcomp = float2(0.0, 0.0);
    float ksum = 0.0;
    float kcomp = 0.0;
    float pe = 0.0;
    float pec = 0.0;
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
    for (uint g = id.x; g < gw; g += 128u) {
        float term = pePartial[g];
        float t = pe + term;
        pec += (abs(pe) >= abs(term)) ? (pe - t) + term : (term - t) + pe;
        pe = t;
    }
    spsum[id.x] = psum + pcomp;
    sksum[id.x] = ksum + kcomp;
    spesum[id.x] = pe + pec;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 64u; stride > 0u; stride >>= 1u) {
        if (id.x < stride) {
            spsum[id.x] += spsum[id.x + stride];
            sksum[id.x] += sksum[id.x + stride];
            spesum[id.x] += spesum[id.x + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (id.x == 0u) {
        float2 mean = spsum[0] / float(n);
        float ke = sksum[0] - float(n) * 0.5 * dot(mean, mean);
        float target_ke = targetEnergy - spesum[0] - float(n) * 0.5 * dot(targetMean, targetMean);
        sscale = (ke > 0.0 && target_ke > 0.0) ? sqrt(target_ke / ke) : 1.0;
        smean[0] = mean.x;
        smean[1] = mean.y;
    }
    GroupMemoryBarrierWithGroupSync();
    float2 mean = float2(smean[0], smean[1]);
    float s = sscale;
    for (uint i = id.x; i < n; i += 128u)
        vel[i] = targetMean + (vel[i] - mean) * s;
}
