#pragma once

#include <d3d12.h>
#include <cstdint>

namespace nullvi {

// Submits an empty, closed DIRECT command list and waits for its queue fence.
// This exercises the host queue timeline without claiming guest Xbox support.
std::uint64_t runGpuQueueSmoke(ID3D12Device* device);

} // namespace nullvi
