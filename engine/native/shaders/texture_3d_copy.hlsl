Texture3D<float4> gInput : register(t0);
RWTexture3D<float4> gOutput : register(u0);

[numthreads(4, 4, 4)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint inputWidth, inputHeight, inputDepth;
    uint outputWidth, outputHeight, outputDepth;
    gInput.GetDimensions(inputWidth, inputHeight, inputDepth);
    gOutput.GetDimensions(outputWidth, outputHeight, outputDepth);

    const uint3 inputExtent = uint3(inputWidth, inputHeight, inputDepth);
    const uint3 outputExtent = uint3(outputWidth, outputHeight, outputDepth);
    if (any(dispatchThreadId >= inputExtent) ||
        any(dispatchThreadId >= outputExtent))
        return;

    const float4 source = gInput.Load(int4(dispatchThreadId, 0));
    gOutput[dispatchThreadId] = float4(source.b, source.g, source.r, source.a);
}
