Texture2D<float4> gInput : register(t0);

struct VSOut {
    float4 position : SV_Position;
};

VSOut vs_main(uint vertexId : SV_VertexID) {
    static const float2 positions[3] = {
        float2(-1.0, -1.0),
        float2(-1.0, 3.0),
        float2(3.0, -1.0)
    };
    VSOut output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    return output;
}

float4 ps_main(VSOut input) : SV_Target0 {
    const int2 pixel = int2(input.position.xy);
    return gInput.Load(int3(pixel, 0));
}
