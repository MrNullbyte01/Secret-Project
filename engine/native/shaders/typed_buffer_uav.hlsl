Buffer<uint> InputData : register(t0);
RWBuffer<uint> OutputData : register(u0);

[numthreads(64, 1, 1)]
void cs_main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint index = dispatchThreadId.x;
    const uint sourceValue = InputData[index];
    OutputData[index] = (sourceValue * 1664525u) + 1013904223u + 29u;
}
