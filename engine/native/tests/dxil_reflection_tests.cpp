#include "nullvi/dxil_reflection.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main() {
    try {
        const std::string listing = R"(;
; Resource bindings:
;
; Name                                 Type  Format         Dim      ID      HLSL Bind  Count
; ------------------------------ ---------- ------- ----------- ------- -------------- ------
; Input                              texture     f32          2d      T0             t0      1
; Output                             UAV         f32          2d      U0             u0      2
; Constants                          cbuffer      NA          NA      CB0            b3      1
; LinearSampler                      sampler      NA          NA      S0             s1      1
;
)";
        const auto bindings = nullvi::parseDxcResourceBindings(listing);
        require(bindings.size() == 4, "expected four reflected bindings");
        require(bindings[0].name == "Input", "wrong first binding name");
        require(bindings[0].registerClass == nullvi::ShaderRegisterClass::ShaderResource,
                "wrong SRV register class");
        require(bindings[0].shaderRegister == 0 && bindings[0].registerSpace == 0,
                "wrong t0 register");
        require(bindings[1].registerClass == nullvi::ShaderRegisterClass::UnorderedAccess &&
                bindings[1].shaderRegister == 0 && bindings[1].count == 2,
                "wrong UAV binding");
        require(bindings[2].registerClass == nullvi::ShaderRegisterClass::ConstantBuffer &&
                bindings[2].shaderRegister == 3, "wrong cbuffer binding");
        require(bindings[3].registerClass == nullvi::ShaderRegisterClass::Sampler &&
                bindings[3].shaderRegister == 1, "wrong sampler binding");

        const std::string noId = R"(;
; Resource bindings:
; Name Type Format Dim HLSL Bind Count
; ---- ---- ------ --- --------- -----
; Tex texture f32 2d t4 1
;
)";
        const auto second = nullvi::parseDxcResourceBindings(noId);
        require(second.size() == 1 && second[0].shaderRegister == 4,
                "failed to parse DXC table without ID column");

        const std::string arrayDimension = R"(;
; Resource bindings:
; Name Type Format Dim ID HLSL Bind Count
; ---- ---- ------ --- -- --------- -----
; ArrayOutput UAV f32 2darray U0 u0 1
;
)";
        const auto arrayBinding = nullvi::parseDxcResourceBindings(arrayDimension);
        require(arrayBinding.size() == 1 &&
                arrayBinding[0].dimension == "2darray",
                "failed to preserve DXC Texture2DArray reflection dimension");

        const std::string texture3DDimension = R"(;
; Resource bindings:
; Name Type Format Dim ID HLSL Bind Count
; ---- ---- ------ --- -- --------- -----
; Volume texture f32 3d T0 t1 1
;
)";
        const auto texture3DBinding =
            nullvi::parseDxcResourceBindings(texture3DDimension);
        require(texture3DBinding.size() == 1 &&
                texture3DBinding[0].dimension == "3d",
                "failed to preserve DXC Texture3D reflection dimension");

        const std::string withSpace = R"(;
; Resource bindings:
; Name Type Format Dim ID HLSL Bind Count
; ---- ---- ------ --- -- --------- -----
; Tex texture f32 2d T0 t2,space3 1
;
)";
        const auto third = nullvi::parseDxcResourceBindings(withSpace);
        require(third.size() == 1 && third[0].shaderRegister == 2 &&
                third[0].registerSpace == 3, "failed to parse register space");

        bool rejected = false;
        try {
            (void)nullvi::parseDxcResourceBindings("; Resource bindings:\n; Name Type HLSL Bind Count\n; Bad texture f32 2d t0 not-a-count\n");
        } catch (const std::runtime_error&) { rejected = true; }
        require(rejected, "malformed binding row was not rejected");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
