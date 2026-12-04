struct Input {
    float2 uv : TEXCOORD0;
};

[shader("fragment")]
float4 main(Input i) : SV_Target {
    if (dot(i.uv, i.uv) > 1.0) discard;
    return float4(1.0, 1.0, 0.0, 1.0);
}
