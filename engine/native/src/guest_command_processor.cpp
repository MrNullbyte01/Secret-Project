#include "nullvi/guest_command_processor.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nullvi {
namespace {

bool reflectedTypedBufferFormatMatches(
    const std::string& reflectedFormat, std::uint32_t guestFormat) {
    std::string normalized;
    normalized.reserve(reflectedFormat.size());
    for (const unsigned char ch : reflectedFormat)
        normalized.push_back(static_cast<char>(std::tolower(ch)));
    // NVD1 GuestBufferFormat values: R32_FLOAT=1, R32_UINT=2,
    // R32_SINT=3, R16_FLOAT=4, R16_UINT=5, R8_UINT=6.
    switch (guestFormat) {
    case 1: return normalized == "f32";
    case 2: return normalized == "u32";
    case 3: return normalized == "i32";
    case 4: return normalized == "f16";
    case 5: return normalized == "u16";
    case 6: return normalized == "u8";
    default: return false;
    }
}

GuestComputeDescriptorDimension reflectedDimension(const std::string& dimension) {
    std::string normalized;
    normalized.reserve(dimension.size());
    for (const unsigned char ch : dimension)
        normalized.push_back(static_cast<char>(std::tolower(ch)));
    if (normalized == "buf" || normalized == "buffer")
        return GuestComputeDescriptorDimension::Buffer;
    if (normalized == "2d" || normalized == "texture2d")
        return GuestComputeDescriptorDimension::Texture2D;
    if (normalized == "2darray" || normalized == "texture2darray")
        return GuestComputeDescriptorDimension::Texture2DArray;
    if (normalized == "3d" || normalized == "texture3d")
        return GuestComputeDescriptorDimension::Texture3D;
    throw std::invalid_argument(
        "DXC reflection contains a resource dimension unsupported by the NVC1 descriptor ABI.");
}

enum class TextureNumericClass {
    Float,
    UnsignedInteger,
    SignedInteger,
    Unsupported,
};

TextureNumericClass textureNumericClass(DXGI_FORMAT format) noexcept {
    switch (format) {
    // Float shader views: UNORM/SNORM are normalized to float; floating-point
    // formats retain their floating-point interpretation.
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8_SNORM:
    case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_R16_SNORM:
    case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_SNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
        return TextureNumericClass::Float;
    case DXGI_FORMAT_R8_UINT:
    case DXGI_FORMAT_R16_UINT:
    case DXGI_FORMAT_R32_UINT:
    case DXGI_FORMAT_R8G8B8A8_UINT:
    case DXGI_FORMAT_R16G16_UINT:
    case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R32G32_UINT:
    case DXGI_FORMAT_R32G32B32A32_UINT:
        return TextureNumericClass::UnsignedInteger;
    case DXGI_FORMAT_R8_SINT:
    case DXGI_FORMAT_R16_SINT:
    case DXGI_FORMAT_R32_SINT:
    case DXGI_FORMAT_R8G8B8A8_SINT:
    case DXGI_FORMAT_R16G16_SINT:
    case DXGI_FORMAT_R16G16B16A16_SINT:
    case DXGI_FORMAT_R32G32_SINT:
    case DXGI_FORMAT_R32G32B32A32_SINT:
        return TextureNumericClass::SignedInteger;
    default:
        return TextureNumericClass::Unsupported;
    }
}

bool reflectedTextureFormatMatches(
    const std::string& reflectedFormat, DXGI_FORMAT guestFormat) {
    std::string normalized;
    normalized.reserve(reflectedFormat.size());
    for (const unsigned char ch : reflectedFormat)
        normalized.push_back(static_cast<char>(std::tolower(ch)));
    const auto numericClass = textureNumericClass(guestFormat);
    if (numericClass == TextureNumericClass::Unsupported)
        return false;
    if (numericClass == TextureNumericClass::Float)
        return normalized == "f32" || normalized == "f16";
    if (numericClass == TextureNumericClass::UnsignedInteger)
        return normalized == "u32" || normalized == "u16" || normalized == "u8";
    return normalized == "i32" || normalized == "i16" || normalized == "i8";
}

bool isValidD3D12TransitionState(std::uint32_t state) noexcept {
    constexpr std::uint32_t knownBits =
        D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER |
        D3D12_RESOURCE_STATE_INDEX_BUFFER |
        D3D12_RESOURCE_STATE_RENDER_TARGET |
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS |
        D3D12_RESOURCE_STATE_DEPTH_WRITE |
        D3D12_RESOURCE_STATE_DEPTH_READ |
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
        D3D12_RESOURCE_STATE_STREAM_OUT |
        D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT |
        D3D12_RESOURCE_STATE_COPY_DEST |
        D3D12_RESOURCE_STATE_COPY_SOURCE |
        D3D12_RESOURCE_STATE_RESOLVE_DEST |
        D3D12_RESOURCE_STATE_RESOLVE_SOURCE |
        D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE |
        D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE;

    if ((state & ~knownBits) != 0) {
        return false;
    }

    // D3D12 write states and the raytracing-AS state are exclusive.
    // Read-only states (including GENERIC_READ / ALL_SHADER_RESOURCE
    // combinations) may be combined as permitted by D3D12.
    constexpr std::uint32_t exclusiveBits =
        D3D12_RESOURCE_STATE_RENDER_TARGET |
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS |
        D3D12_RESOURCE_STATE_DEPTH_WRITE |
        D3D12_RESOURCE_STATE_STREAM_OUT |
        D3D12_RESOURCE_STATE_COPY_DEST |
        D3D12_RESOURCE_STATE_RESOLVE_DEST |
        D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
    const auto exclusive = state & exclusiveBits;
    return exclusive == 0 || state == exclusive;
}

} // namespace

void GuestCommandProcessor::registerResource(
    std::uint32_t guestResourceId, ID3D12Resource* hostResource) {
    if (guestResourceId == 0 || !hostResource)
        throw std::invalid_argument("Resource registration requires a nonzero ID and host resource.");
    Microsoft::WRL::ComPtr<ID3D12Resource> retained = hostResource;
    std::lock_guard lock(mutex_);
    if (!resources_.emplace(guestResourceId, std::move(retained)).second)
        throw std::invalid_argument("Guest command resource ID is already registered.");
}

bool GuestCommandProcessor::unregisterResource(std::uint32_t id) noexcept {
    if (id == 0) return false;
    std::lock_guard lock(mutex_);
    const auto it = resources_.find(id);
    if (it == resources_.end() ||
        guestAddressSpace_.mappingCountForResource(it->second.Get()) != 0)
        return false;
    resources_.erase(it);
    return true;
}

void GuestCommandProcessor::mapGuestBufferAddress(
    std::uint32_t guestResourceId, std::uint64_t guestBase,
    std::uint64_t resourceOffset, std::uint64_t sizeBytes) {
    std::lock_guard lock(mutex_);
    const auto it = resources_.find(guestResourceId);
    if (it == resources_.end())
        throw std::out_of_range("Guest GPU VA mapping references an unregistered resource ID.");
    guestAddressSpace_.mapBuffer(guestBase, it->second.Get(), resourceOffset, sizeBytes);
}

bool GuestCommandProcessor::unmapGuestBufferAddress(std::uint64_t guestBase) noexcept {
    return guestAddressSpace_.unmap(guestBase);
}

void GuestCommandProcessor::unmapGuestBufferAddressAndRetire(
    std::uint64_t guestBase, PlacedAllocation& allocation,
    const GpuQueue& queue, std::uint64_t fenceValue) {
    if (!queue.isSubmitted(fenceValue))
        throw std::invalid_argument("Guest GPU VA retirement requires a fence submitted to the supplied queue.");
    guestAddressSpace_.unmapAndRetire(
        guestBase, allocation, queue.fence(), fenceValue);
}

GpuVaTranslation GuestCommandProcessor::resolveGuestAddress(
    std::uint64_t guestAddress, std::uint64_t accessBytes) const {
    return guestAddressSpace_.resolve(guestAddress, accessBytes);
}

std::size_t GuestCommandProcessor::guestAddressMappingCount() const noexcept {
    return guestAddressSpace_.mappingCount();
}

void GuestCommandProcessor::registerComputePipeline(
    std::uint32_t pipelineId, ID3D12PipelineState* pipeline,
    ID3D12RootSignature* rootSignature, ID3D12DescriptorHeap* descriptorHeap,
    D3D12_GPU_DESCRIPTOR_HANDLE descriptorTable,
    std::span<const GuestComputeResourceAccess> resourceAccesses,
    std::span<const GuestComputeDescriptorBinding> descriptorBindings,
    std::span<const ShaderResourceBinding> reflectedBindings) {
    if (pipelineId == 0 || !pipeline || !rootSignature || !descriptorHeap ||
        descriptorTable.ptr == 0)
        throw std::invalid_argument("Compute pipeline registration has a null or zero argument.");

    const auto heapDesc = descriptorHeap->GetDesc();
    if (heapDesc.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
        (heapDesc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) == 0)
        throw std::invalid_argument("Compute pipeline requires a shader-visible CBV/SRV/UAV heap.");

    Microsoft::WRL::ComPtr<ID3D12Device> device;
    const HRESULT deviceHr = descriptorHeap->GetDevice(IID_PPV_ARGS(&device));
    if (FAILED(deviceHr) || !device) {
        throw std::runtime_error(
            "Compute pipeline descriptor heap has no accessible D3D12 device.");
    }
    const auto descriptorIncrement =
        device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const auto heapStart = descriptorHeap->GetGPUDescriptorHandleForHeapStart().ptr;
    if (descriptorIncrement == 0 || descriptorTable.ptr < heapStart) {
        throw std::invalid_argument(
            "Compute pipeline descriptor table handle is outside its shader-visible heap.");
    }
    const auto descriptorByteOffset = descriptorTable.ptr - heapStart;
    if ((descriptorByteOffset % descriptorIncrement) != 0) {
        throw std::invalid_argument(
            "Compute pipeline descriptor table handle is not descriptor-aligned.");
    }
    const auto firstDescriptor = descriptorByteOffset / descriptorIncrement;
    if (firstDescriptor >= heapDesc.NumDescriptors ||
        descriptorBindings.size() > heapDesc.NumDescriptors - firstDescriptor) {
        throw std::out_of_range(
            "Compute pipeline descriptor table extends beyond its shader-visible heap.");
    }

    GuestComputePipelineBinding binding;
    binding.pipeline = pipeline;
    binding.rootSignature = rootSignature;
    binding.descriptorHeap = descriptorHeap;
    binding.descriptorTable = descriptorTable;
    binding.resourceAccesses.assign(resourceAccesses.begin(), resourceAccesses.end());
    binding.descriptorBindings.assign(descriptorBindings.begin(), descriptorBindings.end());
    binding.reflectedBindings.assign(reflectedBindings.begin(), reflectedBindings.end());

    // Compare DXC's actual compiled-shader register ranges against the
    // host-decoded NVD1 descriptor identities before accepting the pipeline.
    std::vector<GuestComputeDescriptorBinding> reflectedSlots;
    for (const auto& reflected : binding.reflectedBindings) {
        if (reflected.registerSpace != 0 || reflected.count == 0 ||
            reflected.count > 64 || reflected.shaderRegister > 64 ||
            reflected.count > 64 - reflected.shaderRegister) {
            throw std::invalid_argument(
                "DXC reflection contains an unsupported register space or descriptor range.");
        }
        GuestComputeAccessKind kind{};
        if (reflected.registerClass == ShaderRegisterClass::ShaderResource)
            kind = GuestComputeAccessKind::ShaderRead;
        else if (reflected.registerClass == ShaderRegisterClass::UnorderedAccess)
            kind = GuestComputeAccessKind::UnorderedWrite;
        else
            throw std::invalid_argument(
                "NVC1 compute root table currently supports reflected SRV and UAV resources only.");
        for (std::uint32_t i = 0; i < reflected.count; ++i) {
            reflectedSlots.push_back({
                0, kind, reflected.shaderRegister + i, reflected.registerSpace,
                reflectedDimension(reflected.dimension), 0, false
            });
        }
    }
    std::sort(reflectedSlots.begin(), reflectedSlots.end(),
        [](const auto& left, const auto& right) {
            if (left.kind != right.kind) return left.kind < right.kind;
            return left.shaderRegister < right.shaderRegister;
        });
    if (reflectedSlots.size() != binding.descriptorBindings.size()) {
        throw std::invalid_argument(
            "DXC reflected descriptor count does not match the NVD1 descriptor table.");
    }
    for (std::size_t i = 0; i < reflectedSlots.size(); ++i) {
        if (reflectedSlots[i].kind != binding.descriptorBindings[i].kind ||
            reflectedSlots[i].shaderRegister != binding.descriptorBindings[i].shaderRegister ||
            reflectedSlots[i].registerSpace != binding.descriptorBindings[i].registerSpace ||
            reflectedSlots[i].dimension != binding.descriptorBindings[i].dimension) {
            throw std::invalid_argument(
                "DXC reflected register layout does not match the NVD1 descriptor table.");
        }
    }

    // Validate typed NVD1 buffer element formats where the wire ABI
    // specifies an exact scalar format. Structured buffers intentionally
    // carry stride but no scalar element type, so they are not guessed here.
    for (std::size_t i = 0; i < binding.descriptorBindings.size(); ++i) {
        const auto& descriptor = binding.descriptorBindings[i];
        if (descriptor.dimension == GuestComputeDescriptorDimension::Buffer &&
            descriptor.typedBufferFormat) {
            const auto reflectedIt = std::find_if(
                binding.reflectedBindings.begin(), binding.reflectedBindings.end(),
                [&](const ShaderResourceBinding& reflected) {
                    const auto expectedClass =
                        descriptor.kind == GuestComputeAccessKind::ShaderRead
                            ? ShaderRegisterClass::ShaderResource
                            : ShaderRegisterClass::UnorderedAccess;
                    return reflected.registerClass == expectedClass &&
                           descriptor.shaderRegister >= reflected.shaderRegister &&
                           descriptor.shaderRegister - reflected.shaderRegister < reflected.count;
                });
            if (reflectedIt == binding.reflectedBindings.end() ||
                !reflectedTypedBufferFormatMatches(reflectedIt->format,
                                                   descriptor.wireFormat)) {
                throw std::invalid_argument(
                    "Typed NVD1 buffer format does not match the DXC reflected scalar format.");
            }
        }
    }

    if (binding.resourceAccesses.size() != binding.descriptorBindings.size()) {
        throw std::invalid_argument(
            "Compute pipeline descriptor bindings must match its declared resource accesses.");
    }

    std::lock_guard lock(mutex_);
    std::uint32_t nextSrvRegister = 0;
    std::uint32_t nextUavRegister = 0;
    bool encounteredUav = false;
    for (std::size_t i = 0; i < binding.resourceAccesses.size(); ++i) {
        const auto& access = binding.resourceAccesses[i];
        if (access.resourceId == 0 ||
            (access.kind != GuestComputeAccessKind::ShaderRead &&
             access.kind != GuestComputeAccessKind::UnorderedWrite)) {
            throw std::invalid_argument("Compute pipeline declares an invalid resource access.");
        }
        const auto resourceIt = resources_.find(access.resourceId);
        if (resourceIt == resources_.end()) {
            throw std::invalid_argument("Compute pipeline access references an unregistered resource ID.");
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (binding.resourceAccesses[j].resourceId == access.resourceId) {
                throw std::invalid_argument("Compute pipeline declares a resource more than once.");
            }
        }
        const auto& descriptor = binding.descriptorBindings[i];
        const auto hostDesc = resourceIt->second->GetDesc();
        const bool texture2D =
            descriptor.dimension == GuestComputeDescriptorDimension::Texture2D;
        const bool texture2DArray =
            descriptor.dimension == GuestComputeDescriptorDimension::Texture2DArray;
        const bool texture3D =
            descriptor.dimension == GuestComputeDescriptorDimension::Texture3D;
        const bool textureBinding = texture2D || texture2DArray || texture3D;
        const auto expectedHostDimension = texture3D
            ? D3D12_RESOURCE_DIMENSION_TEXTURE3D
            : (textureBinding ? D3D12_RESOURCE_DIMENSION_TEXTURE2D
                              : D3D12_RESOURCE_DIMENSION_BUFFER);
        if (hostDesc.Dimension != expectedHostDimension) {
            throw std::invalid_argument(
                "NVC1 descriptor dimension does not match the registered host resource.");
        }
        if (textureBinding &&
            (hostDesc.DepthOrArraySize == 0 || hostDesc.SampleDesc.Count != 1 ||
             hostDesc.MipLevels == 0 || hostDesc.Format == DXGI_FORMAT_UNKNOWN)) {
            throw std::invalid_argument(
                "NVC1 texture bindings require a non-MSAA typed 2D or 3D host resource.");
        }
        if (texture2D && hostDesc.DepthOrArraySize != 1) {
            throw std::invalid_argument(
                "NVC1 Texture2D binding cannot target a multi-slice array resource.");
        }
        if (textureBinding) {
            if (descriptor.mipLevels == 0 ||
                descriptor.mostDetailedMip >= hostDesc.MipLevels ||
                descriptor.mipLevels > hostDesc.MipLevels - descriptor.mostDetailedMip ||
                descriptor.planeSlice != 0) {
                throw std::out_of_range(
                    "NVC1 texture binding mip range or plane slice exceeds the supported resource layout.");
            }
            if (texture2D) {
                if (descriptor.firstArraySlice != 0 || descriptor.arraySize != 1 ||
                    descriptor.firstWSlice != 0 || descriptor.wSize != 0) {
                    throw std::invalid_argument(
                        "Non-array Texture2D binding must select the implicit single slice.");
                }
            } else if (texture2DArray) {
                if (descriptor.arraySize == 0 ||
                    descriptor.firstArraySlice >= hostDesc.DepthOrArraySize ||
                    descriptor.arraySize > hostDesc.DepthOrArraySize - descriptor.firstArraySlice ||
                    descriptor.firstWSlice != 0 || descriptor.wSize != 0) {
                    throw std::out_of_range(
                        "NVC1 Texture2DArray slice range or W-slice metadata is invalid.");
                }
            } else {
                // Texture3D depth is mip-dependent W extent, never an array-slice count.
                if (descriptor.firstArraySlice != 0 || descriptor.arraySize != 1) {
                    throw std::invalid_argument(
                        "Texture3D bindings must not carry 2D array-slice metadata.");
                }
                if (descriptor.kind == GuestComputeAccessKind::ShaderRead) {
                    if (descriptor.firstWSlice != 0 || descriptor.wSize != 0) {
                        throw std::invalid_argument(
                            "Texture3D SRV currently exposes the full W extent and reserves W-slice metadata.");
                    }
                } else {
                    const UINT mipDepth = std::max<UINT>(
                        1u, static_cast<UINT>(hostDesc.DepthOrArraySize) >>
                            std::min<UINT>(descriptor.mostDetailedMip, 31u));
                    if (descriptor.wSize == 0 ||
                        descriptor.firstWSlice >= mipDepth ||
                        descriptor.wSize > mipDepth - descriptor.firstWSlice) {
                        throw std::out_of_range(
                            "Texture3D UAV W-slice range exceeds the selected mip depth.");
                    }
                }
            }
            if (descriptor.kind == GuestComputeAccessKind::UnorderedWrite &&
                descriptor.mipLevels != 1) {
                throw std::invalid_argument(
                    "NVC1 texture UAV binding must select exactly one mip level.");
            }
        } else if (descriptor.mostDetailedMip != 0 ||
                   descriptor.mipLevels != 1 || descriptor.planeSlice != 0 ||
                   descriptor.firstArraySlice != 0 || descriptor.arraySize != 1 ||
                   descriptor.firstWSlice != 0 || descriptor.wSize != 0) {
            throw std::invalid_argument(
                "NVC1 buffer descriptors must use canonical mip, array and W-slice metadata.");
        }
        if (textureBinding) {
            if (descriptor.wireFormat == static_cast<std::uint32_t>(DXGI_FORMAT_UNKNOWN) ||
                descriptor.wireFormat != static_cast<std::uint32_t>(hostDesc.Format)) {
                throw std::invalid_argument(
                    "NVC1 texture descriptor format does not match the registered host texture format.");
            }
            const auto reflectedIt = std::find_if(
                binding.reflectedBindings.begin(), binding.reflectedBindings.end(),
                [&](const ShaderResourceBinding& reflected) {
                    const auto expectedClass =
                        descriptor.kind == GuestComputeAccessKind::ShaderRead
                            ? ShaderRegisterClass::ShaderResource
                            : ShaderRegisterClass::UnorderedAccess;
                    return reflected.registerClass == expectedClass &&
                           descriptor.shaderRegister >= reflected.shaderRegister &&
                           descriptor.shaderRegister - reflected.shaderRegister < reflected.count;
                });
            if (reflectedIt == binding.reflectedBindings.end() ||
                !reflectedTextureFormatMatches(
                    reflectedIt->format, static_cast<DXGI_FORMAT>(descriptor.wireFormat))) {
                throw std::invalid_argument(
                    "Texture DXGI numeric interpretation is incompatible with the DXC reflected shader type.");
            }
        }
        if (descriptor.resourceId != access.resourceId ||
            descriptor.kind != access.kind) {
            throw std::invalid_argument(
                "Compute pipeline access metadata does not match the bound descriptor slot identity.");
        }
        if (descriptor.resourceId == 0 ||
            (descriptor.kind != GuestComputeAccessKind::ShaderRead &&
             descriptor.kind != GuestComputeAccessKind::UnorderedWrite)) {
            throw std::invalid_argument("Compute pipeline descriptor binding is invalid.");
        }
        if (descriptor.registerSpace != 0) {
            throw std::invalid_argument(
                "Current compute descriptor-table ABI supports register space zero only.");
        }
        if (descriptor.kind == GuestComputeAccessKind::ShaderRead) {
            if (encounteredUav || descriptor.shaderRegister != nextSrvRegister++) {
                throw std::invalid_argument(
                    "Compute SRV descriptors must occupy consecutive t-registers before UAV slots.");
            }
        } else {
            encounteredUav = true;
            if (descriptor.shaderRegister != nextUavRegister++) {
                throw std::invalid_argument(
                    "Compute UAV descriptors must occupy consecutive u-registers after SRV slots.");
            }
        }
        binding.retainedResources.push_back(resourceIt->second);
    }
    if (!pipelines_.emplace(pipelineId, std::move(binding)).second)
        throw std::invalid_argument("Guest compute pipeline ID is already registered.");
}

bool GuestCommandProcessor::unregisterComputePipeline(std::uint32_t id) noexcept {
    if (id == 0) return false;
    std::lock_guard lock(mutex_);
    return pipelines_.erase(id) != 0;
}

void GuestCommandProcessor::record(
    std::span<const std::byte> stream,
    ID3D12GraphicsCommandList* commandList,
    ResourceStateTracker& states) const {
    if (!commandList)
        throw std::invalid_argument("Guest command processor requires a D3D12 graphics command list.");

    const auto commands = parseGuestCommandStream(stream);
    struct Operation {
        GuestCommandOpcode opcode{};
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        Microsoft::WRL::ComPtr<ID3D12Resource> source;
        D3D12_RESOURCE_STATES after{};
        UINT subresource{};
        UINT64 sourceOffset{}, destinationOffset{}, byteCount{};
        GuestComputePipelineBinding compute;
        UINT x{}, y{}, z{};
    };
    std::vector<Operation> operations;
    operations.reserve(commands.size());

    std::lock_guard lock(mutex_);
    std::unordered_map<ID3D12Resource*, D3D12_RESOURCE_STATES> simulatedStates;
    std::unordered_map<ID3D12Resource*,
        std::unordered_map<UINT, D3D12_RESOURCE_STATES>> simulatedSubresourceStates;

    // Full preflight: no native command is emitted until every packet is valid.
    for (const auto& command : commands) {
        if (command.opcode == GuestCommandOpcode::Nop) {
            operations.push_back({GuestCommandOpcode::Nop});
            continue;
        }
        if (command.opcode == GuestCommandOpcode::BarrierAll) {
            const auto it = resources_.find(command.objectId);
            if (it == resources_.end())
                throw std::invalid_argument("NVC1 barrier references an unregistered resource ID.");

            auto* resource = it->second.Get();
            const UINT subresourceCount =
                ResourceStateTracker::subresourceCount(resource);
            const auto stateIt = simulatedStates.find(resource);
            const auto overridesIt = simulatedSubresourceStates.find(resource);
            for (UINT subresource = 0; subresource < subresourceCount; ++subresource) {
                D3D12_RESOURCE_STATES before{};
                if (overridesIt != simulatedSubresourceStates.end() &&
                    overridesIt->second.contains(subresource)) {
                    before = overridesIt->second.at(subresource);
                } else if (stateIt != simulatedStates.end()) {
                    before = stateIt->second;
                } else {
                    before = states.state(resource, subresource);
                }
                if (static_cast<std::uint32_t>(before) != command.arg0)
                    throw std::invalid_argument(
                        "NVC1 all-subresource barrier before-state mismatches a tracked mip.");
            }
            if (!isValidD3D12TransitionState(command.arg1))
                throw std::invalid_argument("NVC1 barrier requests an invalid D3D12 resource-state combination.");

            const auto after = static_cast<D3D12_RESOURCE_STATES>(command.arg1);
            simulatedStates[resource] = after;
            simulatedSubresourceStates.erase(resource);
            Operation op{};
            op.opcode = GuestCommandOpcode::BarrierAll;
            op.resource = it->second;
            op.after = after;
            operations.push_back(std::move(op));
            continue;
        }
        if (command.opcode == GuestCommandOpcode::BarrierSubresource) {
            const auto it = resources_.find(command.objectId);
            if (it == resources_.end())
                throw std::invalid_argument(
                    "NVC1 subresource barrier references an unregistered resource ID.");
            auto* resource = it->second.Get();
            const UINT subresourceCount =
                ResourceStateTracker::subresourceCount(resource);
            if (command.arg0 >= subresourceCount)
                throw std::out_of_range(
                    "NVC1 subresource barrier index exceeds the registered resource.");
            D3D12_RESOURCE_STATES before{};
            const auto overridesIt = simulatedSubresourceStates.find(resource);
            if (overridesIt != simulatedSubresourceStates.end() &&
                overridesIt->second.contains(command.arg0)) {
                before = overridesIt->second.at(command.arg0);
            } else {
                const auto allIt = simulatedStates.find(resource);
                before = allIt == simulatedStates.end()
                    ? states.state(resource, command.arg0) : allIt->second;
            }
            if (static_cast<std::uint32_t>(before) != command.arg1)
                throw std::invalid_argument(
                    "NVC1 subresource barrier before-state mismatches ResourceStateTracker.");
            if (!isValidD3D12TransitionState(command.arg2))
                throw std::invalid_argument(
                    "NVC1 subresource barrier requests an invalid D3D12 resource state.");
            const auto after = static_cast<D3D12_RESOURCE_STATES>(command.arg2);
            simulatedSubresourceStates[resource][command.arg0] = after;
            Operation op{};
            op.opcode = GuestCommandOpcode::BarrierSubresource;
            op.resource = it->second;
            op.subresource = command.arg0;
            op.after = after;
            operations.push_back(std::move(op));
            continue;
        }
        if (command.opcode == GuestCommandOpcode::CopyBuffer) {
            const auto sourceIt = resources_.find(command.objectId);
            const auto destinationIt = resources_.find(command.arg0);
            if (sourceIt == resources_.end() || destinationIt == resources_.end())
                throw std::invalid_argument("NVC1 buffer copy references an unregistered resource ID.");
            auto* source = sourceIt->second.Get();
            auto* destination = destinationIt->second.Get();
            const auto sourceDesc = source->GetDesc();
            const auto destinationDesc = destination->GetDesc();
            if (sourceDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
                destinationDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER)
                throw std::invalid_argument("NVC1 CopyBuffer requires two D3D12 buffer resources.");
            const auto sourceOffset = static_cast<std::uint64_t>(command.arg1);
            const auto destinationOffset = static_cast<std::uint64_t>(command.arg2);
            const auto byteCount = static_cast<std::uint64_t>(command.arg3);
            if (sourceOffset > sourceDesc.Width ||
                byteCount > sourceDesc.Width - sourceOffset ||
                destinationOffset > destinationDesc.Width ||
                byteCount > destinationDesc.Width - destinationOffset)
                throw std::out_of_range("NVC1 buffer copy exceeds a registered buffer's bounds.");

            const auto sourceStateIt = simulatedStates.find(source);
            const auto sourceState = sourceStateIt == simulatedStates.end()
                ? states.state(source) : sourceStateIt->second;
            const auto destinationStateIt = simulatedStates.find(destination);
            const auto destinationState = destinationStateIt == simulatedStates.end()
                ? states.state(destination) : destinationStateIt->second;
            if ((sourceState & D3D12_RESOURCE_STATE_COPY_SOURCE) == 0 ||
                destinationState != D3D12_RESOURCE_STATE_COPY_DEST)
                throw std::invalid_argument("NVC1 CopyBuffer requires COPY_SOURCE and COPY_DEST states.");

            Operation op{};
            op.opcode = GuestCommandOpcode::CopyBuffer;
            op.source = sourceIt->second;
            op.resource = destinationIt->second;
            op.sourceOffset = sourceOffset;
            op.destinationOffset = destinationOffset;
            op.byteCount = byteCount;
            operations.push_back(std::move(op));
            continue;
        }
        if (command.opcode == GuestCommandOpcode::CopyBufferVa) {
            const auto sourceVa =
                (static_cast<std::uint64_t>(command.arg0) << 32) | command.objectId;
            const auto destinationVa =
                (static_cast<std::uint64_t>(command.arg2) << 32) | command.arg1;
            const auto byteCount = static_cast<std::uint64_t>(command.arg3);
            const auto source = guestAddressSpace_.resolve(sourceVa, byteCount);
            const auto destination = guestAddressSpace_.resolve(destinationVa, byteCount);
            if (!source.resource || !destination.resource)
                throw std::runtime_error("NVC1 VA-copy resolved a null backing resource.");
            if (source.resource.Get() == destination.resource.Get())
                throw std::invalid_argument("NVC1 VA-copy currently rejects same-resource copies to avoid overlapping D3D12 copy regions.");
            if (source.resource->GetDesc().Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
                destination.resource->GetDesc().Dimension != D3D12_RESOURCE_DIMENSION_BUFFER)
                throw std::invalid_argument("NVC1 VA-copy requires buffer-backed guest mappings.");

            auto* sourceResource = source.resource.Get();
            auto* destinationResource = destination.resource.Get();
            const auto sourceStateIt = simulatedStates.find(sourceResource);
            const auto sourceState = sourceStateIt == simulatedStates.end()
                ? states.state(sourceResource) : sourceStateIt->second;
            const auto destinationStateIt = simulatedStates.find(destinationResource);
            const auto destinationState = destinationStateIt == simulatedStates.end()
                ? states.state(destinationResource) : destinationStateIt->second;
            if ((sourceState & D3D12_RESOURCE_STATE_COPY_SOURCE) == 0 ||
                destinationState != D3D12_RESOURCE_STATE_COPY_DEST)
                throw std::invalid_argument("NVC1 VA-copy requires COPY_SOURCE and COPY_DEST resource states.");

            Operation op{};
            op.opcode = GuestCommandOpcode::CopyBufferVa;
            op.source = source.resource;
            op.resource = destination.resource;
            op.sourceOffset = source.resourceOffset;
            op.destinationOffset = destination.resourceOffset;
            op.byteCount = byteCount;
            operations.push_back(std::move(op));
            continue;
        }
        if (command.opcode == GuestCommandOpcode::Dispatch) {
            const auto it = pipelines_.find(command.objectId);
            if (it == pipelines_.end())
                throw std::invalid_argument("NVC1 dispatch references an unregistered compute pipeline ID.");
            for (std::size_t accessIndex = 0;
                 accessIndex < it->second.resourceAccesses.size(); ++accessIndex) {
                const auto& access = it->second.resourceAccesses[accessIndex];
                const auto& descriptor = it->second.descriptorBindings[accessIndex];
                const auto resourceIt = resources_.find(access.resourceId);
                if (resourceIt == resources_.end()) {
                    throw std::invalid_argument("NVC1 dispatch resource is no longer registered.");
                }
                auto* resource = resourceIt->second.Get();
                const auto stateIt = simulatedStates.find(resource);
                const auto allState = stateIt == simulatedStates.end()
                    ? D3D12_RESOURCE_STATE_COMMON : stateIt->second;
                const bool textureBinding =
                    descriptor.dimension == GuestComputeDescriptorDimension::Texture2D ||
                    descriptor.dimension == GuestComputeDescriptorDimension::Texture2DArray ||
                    descriptor.dimension == GuestComputeDescriptorDimension::Texture3D;
                const auto hostDesc = resource->GetDesc();
                const UINT mipCount = textureBinding ? descriptor.mipLevels : 1;
                const UINT sliceCount =
                    descriptor.dimension == GuestComputeDescriptorDimension::Texture2DArray
                        ? descriptor.arraySize : 1;
                const UINT firstSlice =
                    descriptor.dimension == GuestComputeDescriptorDimension::Texture2DArray
                        ? descriptor.firstArraySlice : 0;
                for (UINT slice = 0; slice < sliceCount; ++slice) {
                    for (UINT mip = 0; mip < mipCount; ++mip) {
                        const UINT subresource = textureBinding
                            ? (firstSlice + slice) * hostDesc.MipLevels +
                                  descriptor.mostDetailedMip + mip
                            : 0;
                        D3D12_RESOURCE_STATES currentState{};
                        const auto overridesIt = simulatedSubresourceStates.find(resource);
                        if (overridesIt != simulatedSubresourceStates.end() &&
                            overridesIt->second.contains(subresource)) {
                            currentState = overridesIt->second.at(subresource);
                        } else {
                            currentState = stateIt == simulatedStates.end()
                                ? states.state(resource, subresource) : allState;
                        }
                        if (access.kind == GuestComputeAccessKind::ShaderRead) {
                            if ((static_cast<std::uint32_t>(currentState) &
                                 static_cast<std::uint32_t>(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)) == 0) {
                                throw std::invalid_argument(
                                    "NVC1 compute SRV texture subresource is not shader-readable.");
                            }
                        } else if (currentState != D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
                            throw std::invalid_argument(
                                "NVC1 compute UAV texture subresource is not in UNORDERED_ACCESS state.");
                        }
                    }
                }
            }

            Operation op{};
            op.opcode = GuestCommandOpcode::Dispatch;
            op.compute = it->second;
            op.x = command.arg0;
            op.y = command.arg1;
            op.z = command.arg2;
            operations.push_back(std::move(op));
            continue;
        }
        throw std::invalid_argument("Guest command processor encountered an unsupported opcode.");
    }

    for (const auto& op : operations) {
        switch (op.opcode) {
        case GuestCommandOpcode::Nop:
            break;
        case GuestCommandOpcode::BarrierAll:
            states.transitionAll(commandList, op.resource.Get(), op.after);
            break;
        case GuestCommandOpcode::BarrierSubresource:
            states.transitionSubresource(
                commandList, op.resource.Get(), op.subresource, op.after);
            break;
        case GuestCommandOpcode::CopyBuffer:
        case GuestCommandOpcode::CopyBufferVa:
            commandList->CopyBufferRegion(op.resource.Get(), op.destinationOffset,
                                          op.source.Get(), op.sourceOffset,
                                          op.byteCount);
            break;
        case GuestCommandOpcode::Dispatch: {
            ID3D12DescriptorHeap* heaps[] = {op.compute.descriptorHeap.Get()};
            commandList->SetDescriptorHeaps(1, heaps);
            commandList->SetComputeRootSignature(op.compute.rootSignature.Get());
            commandList->SetPipelineState(op.compute.pipeline.Get());
            commandList->SetComputeRootDescriptorTable(0, op.compute.descriptorTable);
            commandList->Dispatch(op.x, op.y, op.z);
            break;
        }
        }
    }
}

std::size_t GuestCommandProcessor::registeredResourceCount() const noexcept {
    std::lock_guard lock(mutex_);
    return resources_.size();
}
std::size_t GuestCommandProcessor::registeredComputePipelineCount() const noexcept {
    std::lock_guard lock(mutex_);
    return pipelines_.size();
}

} // namespace nullvi
