RWTexture2D<float4> gOutput : register(u0);

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint redByte = 64u + (dispatchThreadId.x % 4u) * 32u;
    const uint greenByte = 96u + (dispatchThreadId.y % 4u) * 32u;
    gOutput[dispatchThreadId.xy] = float4(
        float(redByte) / 255.0f,
        float(greenByte) / 255.0f,
        192.0f / 255.0f,
        1.0f);
}
