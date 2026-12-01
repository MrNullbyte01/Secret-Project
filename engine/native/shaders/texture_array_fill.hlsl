RWTexture2DArray<float4> gOutput : register(u0);

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const float red = float(48u + (dispatchThreadId.x % 5u) * 40u) / 255.0f;
    const float green = float(32u + (dispatchThreadId.y % 7u) * 32u) / 255.0f;
    gOutput[uint3(dispatchThreadId.xy, 0)] =
        float4(red, green, 0.75f, 1.0f);
}
