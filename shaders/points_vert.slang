[[vk::binding(0, 0)]] StructuredBuffer<float2> pos;
[[vk::binding(1, 0)]] cbuffer UBO { float2 scale; float2 invViewport; float pointRadius; float pad; };

struct Output {
    float4 svpos : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
Output main(uint vid : SV_VertexID) {
    uint particle = vid / 6u;
    uint corner = vid % 6u;
    static const float2 quad[6] = {
        float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0),
        float2(-1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0)
    };
    Output o;
    o.uv = quad[corner];
    float2 clip = pos[particle] * scale + quad[corner] * (pointRadius * invViewport);
    o.svpos = float4(clip, 0.0, 1.0);
    return o;
}
