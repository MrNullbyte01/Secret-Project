struct VSOut { float4 position : SV_Position; };

VSOut vs_main(uint vertexId : SV_VertexID) {
    static const float2 positions[3] = {
        float2(0.0, 0.5), float2(0.5, -0.5), float2(-0.5, -0.5)
    };
    VSOut output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    return output;
}

float4 ps_main() : SV_Target0 {
    return float4(0.15, 0.65, 1.0, 1.0);
}
