StructuredBuffer<uint> InputData : register(t0);
RWStructuredBuffer<uint> OutputA : register(u0);
RWStructuredBuffer<uint> OutputB : register(u1);

[numthreads(64, 1, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint index = dispatchThreadId.x;
    const uint sourceValue = InputData[index];
    const uint transformed = (sourceValue * 1664525u) + 1013904223u;
    OutputA[index] = transformed;
    OutputB[index] = transformed + 17u;
}
