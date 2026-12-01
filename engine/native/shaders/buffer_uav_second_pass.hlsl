StructuredBuffer<uint> IntermediateData : register(t0);
RWStructuredBuffer<uint> OutputB : register(u0);

[numthreads(64, 1, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint index = dispatchThreadId.x;
    OutputB[index] = IntermediateData[index] + 17u;
}
