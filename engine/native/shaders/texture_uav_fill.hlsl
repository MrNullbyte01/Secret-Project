RWTexture2D<float4> gOutput0 : register(u0);
RWTexture2D<float4> gOutput1 : register(u1);

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const float2 normalized =
        (float2(dispatchThreadId.xy) + 1.0f) / 128.0f;
    gOutput0[dispatchThreadId.xy] =
        float4(normalized.x, normalized.y, 0.25f, 1.0f);
    gOutput1[dispatchThreadId.xy] =
        float4(1.0f - normalized.x, 1.0f - normalized.y, 0.75f, 1.0f);
}
