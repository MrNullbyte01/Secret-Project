Texture2DArray<float4> gInput : register(t0);
RWTexture2DArray<float4> gOutput : register(u0);

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const float4 source = gInput.Load(
        int4(dispatchThreadId.xy, dispatchThreadId.z, 0));
    gOutput[dispatchThreadId] =
        float4(source.b, source.g, source.r, source.a);
}
