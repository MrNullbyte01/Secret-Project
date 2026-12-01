RWStructuredBuffer<uint> OutputA : register(u0);
RWStructuredBuffer<uint> OutputB : register(u1);

[numthreads(64, 1, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint index = dispatchThreadId.x;
    const uint value = (index * 1664525u) + 1013904223u;
    OutputA[index] = value;
    OutputB[index] = value + 17u;
}
