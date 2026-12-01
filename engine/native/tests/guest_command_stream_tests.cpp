#include "nullvi/guest_command_stream.hpp"
#include <d3d12.h>

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void put16(std::vector<std::byte>& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::byte>(v & 0xffu);
    b[o + 1] = static_cast<std::byte>((v >> 8) & 0xffu);
}
void put32(std::vector<std::byte>& b, std::size_t o, std::uint32_t v) {
    for (unsigned i=0;i<4;++i) b[o+i]=static_cast<std::byte>((v>>(i*8))&0xffu);
}
std::vector<std::byte> makeStream(std::uint32_t count) {
    std::vector<std::byte> b(nullvi::GuestCommandStreamHeaderBytes +
                             count * nullvi::GuestCommandPacketBytes);
    b[0]=std::byte{'N'}; b[1]=std::byte{'V'}; b[2]=std::byte{'C'}; b[3]=std::byte{'1'};
    put16(b,4,nullvi::GuestCommandStreamVersion);
    put16(b,6,static_cast<std::uint16_t>(nullvi::GuestCommandStreamHeaderBytes));
    put32(b,8,count);
    put32(b,12,count*nullvi::GuestCommandPacketBytes);
    return b;
}
std::size_t packet(std::size_t index) {
    return nullvi::GuestCommandStreamHeaderBytes +
           index * nullvi::GuestCommandPacketBytes;
}
template<typename Fn> void expectReject(Fn&& fn,const char* label) {
    try { fn(); } catch(const std::invalid_argument&) { return; }
    throw std::runtime_error(std::string("Expected rejection: ")+label);
}
}
int main() {
    using namespace nullvi;
    auto valid=makeStream(6);
    put16(valid,packet(0),static_cast<std::uint16_t>(GuestCommandOpcode::Nop));
    put16(valid,packet(1),static_cast<std::uint16_t>(GuestCommandOpcode::BarrierAll));
    put32(valid,packet(1)+4,17); put32(valid,packet(1)+8,0);
    put32(valid,packet(1)+12,4);
    put16(valid,packet(2),static_cast<std::uint16_t>(GuestCommandOpcode::Dispatch));
    put32(valid,packet(2)+4,42); put32(valid,packet(2)+8,8);
    put32(valid,packet(2)+12,4); put32(valid,packet(2)+16,2);
    put16(valid,packet(3),static_cast<std::uint16_t>(GuestCommandOpcode::CopyBuffer));
    put32(valid,packet(3)+4,51); put32(valid,packet(3)+8,52);
    put32(valid,packet(3)+12,64); put32(valid,packet(3)+16,128);
    put32(valid,packet(3)+20,256);
    // CopyBufferVa: source VA 0x00000012_34560000, destination VA 0x00000034_56780000.
    put16(valid,packet(4),static_cast<std::uint16_t>(GuestCommandOpcode::CopyBufferVa));
    put32(valid,packet(4)+4,0x34560000u); put32(valid,packet(4)+8,0x00000012u);
    put32(valid,packet(4)+12,0x56780000u); put32(valid,packet(4)+16,0x00000034u);
    put32(valid,packet(4)+20,512);
    // Transition mip/subresource 3 from COMMON to NON_PIXEL_SHADER_RESOURCE.
    put16(valid,packet(5),static_cast<std::uint16_t>(GuestCommandOpcode::BarrierSubresource));
    put32(valid,packet(5)+4,61); put32(valid,packet(5)+8,3);
    put32(valid,packet(5)+12,0); put32(valid,packet(5)+16,
        static_cast<std::uint32_t>(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE));
    const auto parsed=parseGuestCommandStream(valid);
    if(parsed.size()!=5 || parsed[0].opcode!=GuestCommandOpcode::Nop ||
       parsed[1].objectId!=17 || parsed[1].arg1!=4 ||
       parsed[2].opcode!=GuestCommandOpcode::Dispatch ||
       parsed[2].objectId!=42 || parsed[2].arg0!=8 ||
       parsed[2].arg1!=4 || parsed[2].arg2!=2 ||
       parsed[3].opcode!=GuestCommandOpcode::CopyBuffer ||
       parsed[3].objectId!=51 || parsed[3].arg0!=52 ||
       parsed[3].arg1!=64 || parsed[3].arg2!=128 || parsed[3].arg3!=256 ||
       parsed[4].opcode!=GuestCommandOpcode::CopyBufferVa ||
       parsed[4].objectId!=0x34560000u || parsed[4].arg0!=0x00000012u ||
       parsed[4].arg1!=0x56780000u || parsed[4].arg2!=0x00000034u ||
       parsed[4].arg3!=512 ||
       parsed[5].opcode!=GuestCommandOpcode::BarrierSubresource ||
       parsed[5].objectId!=61 || parsed[5].arg0!=3 ||
       parsed[5].arg1!=0 ||
       parsed[5].arg2!=static_cast<std::uint32_t>(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
        throw std::runtime_error("Valid NVC1 stream decoded incorrectly");

    auto bad=valid; bad[0]=std::byte{'X'};
    expectReject([&]{(void)parseGuestCommandStream(bad);},"bad magic");
    bad=valid; put16(bad,4,3);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"unknown version");
    bad=valid; put16(bad,6,15);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"bad header size");
    bad=valid; put32(bad,12,24);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"payload mismatch");
    bad=valid; put16(bad,packet(0),99);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"unknown opcode");
    bad=valid; put16(bad,packet(0)+2,1);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"unsupported flags");
    bad=valid; put32(bad,packet(1)+4,0);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"zero barrier resource");
    bad=valid; put32(bad,packet(1)+12,0);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"no-op barrier");
    bad=valid; put32(bad,packet(5)+4,0);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"zero subresource barrier resource");
    bad=valid; put32(bad,packet(5)+16,0);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"no-op subresource barrier");
    bad=valid; put32(bad,packet(5)+20,1);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"subresource barrier reserved field");
    bad=valid; put32(bad,packet(2)+8,0);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"zero dispatch x");
    bad=valid; put32(bad,packet(2)+16,65536);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"dispatch group limit");
    bad=valid; put32(bad,packet(2)+20,1);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"reserved field");
    bad=valid; put32(bad,packet(4)+4,0); put32(bad,packet(4)+8,0);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"zero VA-copy source");
    bad=valid; put32(bad,packet(4)+12,0); put32(bad,packet(4)+16,0);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"zero VA-copy destination");
    bad=valid; put32(bad,packet(4)+20,0);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"zero VA-copy size");
    bad=valid; put32(bad,packet(4)+4,0xfffffff0u);
    put32(bad,packet(4)+8,0xffffffffu);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"VA-copy source overflow");
    bad=valid; put32(bad,packet(4)+12,0xfffffff0u);
    put32(bad,packet(4)+16,0xffffffffu);
    expectReject([&]{(void)parseGuestCommandStream(bad);},"VA-copy destination overflow");
    bad=valid; bad.pop_back();
    expectReject([&]{(void)parseGuestCommandStream(bad);},"truncated packet");
    bad=valid; bad.push_back(std::byte{0});
    expectReject([&]{(void)parseGuestCommandStream(bad);},"trailing byte");
    std::cout<<"NVC1 guest command stream parser tests passed\n";
}
