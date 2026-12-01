Texture2D<float4> gInput : register(t0);
RWTexture2D<float4> gOutput : register(u0);

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const float4 source = gInput.Load(int3(dispatchThreadId.xy, 0));
    gOutput[dispatchThreadId.xy] =
        float4(source.r, source.g, 0.5f, 1.0f);
}
