RWStructuredBuffer<uint> OutputValues : register(u0);

[numthreads(64, 1, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint index = dispatchThreadId.x;
    OutputValues[index] = (index * 1664525u) + 1013904223u;
}
