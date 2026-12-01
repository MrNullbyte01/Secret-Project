StructuredBuffer<uint> InputData : register(t0);
RWStructuredBuffer<uint> OutputA : register(u0);

[numthreads(64, 1, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint index = dispatchThreadId.x;
    const uint sourceValue = InputData[index];
    OutputA[index] = (sourceValue * 1664525u) + 1013904223u;
}
