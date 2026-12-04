struct Input {
    float2 uv : TEXCOORD0;
};

// Soft round point; blended additively, so dense regions glow.
[shader("fragment")]
float4 main(Input i) : SV_Target
{
    const float r2 = dot(i.uv, i.uv);
    if (r2 > 1.0)
        discard;
    const float a = 0.6 * (1.0 - r2);
    return float4(1.0 * a, 0.85 * a, 0.45 * a, a);
}
