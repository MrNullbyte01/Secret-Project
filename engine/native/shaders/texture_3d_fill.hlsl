RWTexture3D<float4> gOutput : register(u0);

[numthreads(4, 4, 4)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint width, height, depth;
    gOutput.GetDimensions(width, height, depth);
    if (any(dispatchThreadId >= uint3(width, height, depth)))
        return;

    const float red = float(24u + (dispatchThreadId.x % 7u) * 28u) / 255.0f;
    const float green = float(16u + (dispatchThreadId.y % 9u) * 24u) / 255.0f;
    const float blue = float(32u + (dispatchThreadId.z % 5u) * 40u) / 255.0f;
    gOutput[dispatchThreadId] = float4(red, green, blue, 1.0f);
}
