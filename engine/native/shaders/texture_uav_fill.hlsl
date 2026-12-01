RWTexture2D<float4> gOutput : register(u0);

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const float2 normalized =
        (float2(dispatchThreadId.xy) + 1.0f) / 128.0f;
    gOutput[dispatchThreadId.xy] =
        float4(normalized.x, normalized.y, 0.25f, 1.0f);
}
