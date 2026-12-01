cmake_minimum_required(VERSION 3.24)
project(NULLVIEngine VERSION 0.4.1 LANGUAGES CXX)

if(NOT WIN32)
  message(FATAL_ERROR "NULL-VI native host currently targets Windows 10/11 only.")
endif()

add_library(nullvi_core
  src/gpu_context.cpp
  src/gpu_queue.cpp
  src/upload_ring_allocator.cpp
  src/upload_ring.cpp
  src/upload_ring_probe.cpp
  src/gpu_command_context.cpp
  src/guest_command_stream.cpp
  src/guest_command_processor.cpp
  src/gpu_queue_probe.cpp
  src/memory_policy.cpp
  src/resource_allocator.cpp
  src/resource_state_tracker.cpp
  src/placed_heap.cpp
  src/residency_manager.cpp
  src/tiled_resource_manager.cpp
  src/gpu_va_space.cpp
  src/descriptor_heap.cpp
  src/guest_descriptor.cpp
  src/shader_compiler.cpp
  src/dxil_reflection.cpp
  src/pipeline.cpp
  src/render_probe.cpp
  src/texture_uav_probe.cpp
  src/texture_mip_probe.cpp
  src/texture_3d_probe.cpp
  src/buffer_uav_probe.cpp
)
target_include_directories(nullvi_core PUBLIC include)
target_compile_features(nullvi_core PUBLIC cxx_std_20)
target_compile_definitions(nullvi_core PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(nullvi_core PUBLIC d3d12 dxgi dxguid bcrypt)

# Read-only PE parsing is independent from D3D12; image metadata can be
# inspected before creating a GPU device or attempting to start a runtime.
add_library(nullvi_pe STATIC src/pe_inspector.cpp)
target_include_directories(nullvi_pe PUBLIC include)
target_compile_features(nullvi_pe PUBLIC cxx_std_20)

add_executable(nullvi-pe-inspect src/pe_inspect_main.cpp)
target_link_libraries(nullvi-pe-inspect PRIVATE nullvi_pe)

if(MSVC)
  target_compile_options(nullvi_core PRIVATE /W4 /permissive- /EHsc /Zc:__cplusplus)
  target_compile_options(nullvi_pe PRIVATE /W4 /permissive- /EHsc /Zc:__cplusplus)
  target_compile_options(nullvi-pe-inspect PRIVATE /W4 /permissive- /EHsc /Zc:__cplusplus)
endif()

add_executable(nullvi-host src/main.cpp)
target_link_libraries(nullvi-host PRIVATE nullvi_core)

include(CTest)
if(BUILD_TESTING)
  add_executable(nullvi-policy-tests tests/policy_tests.cpp src/memory_policy.cpp)
  target_include_directories(nullvi-policy-tests PRIVATE include)
  target_compile_features(nullvi-policy-tests PRIVATE cxx_std_20)
  add_test(NAME nullvi-memory-policy COMMAND nullvi-policy-tests)

  add_executable(nullvi-pe-inspector-tests tests/pe_inspector_tests.cpp)
  target_link_libraries(nullvi-pe-inspector-tests PRIVATE nullvi_pe)
  add_test(NAME nullvi-pe-image-inspector COMMAND nullvi-pe-inspector-tests)

  add_executable(nullvi-guest-descriptor-tests
    tests/guest_descriptor_tests.cpp
    src/guest_descriptor.cpp
    src/descriptor_heap.cpp
    src/gpu_va_space.cpp
    src/placed_heap.cpp
    src/memory_policy.cpp
  )
  target_include_directories(nullvi-guest-descriptor-tests PRIVATE include)
  target_compile_features(nullvi-guest-descriptor-tests PRIVATE cxx_std_20)
  target_compile_definitions(nullvi-guest-descriptor-tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(nullvi-guest-descriptor-tests PRIVATE d3d12 dxgi dxguid)
  add_test(NAME nullvi-guest-descriptor-parser COMMAND nullvi-guest-descriptor-tests)

  add_executable(nullvi-guest-command-stream-tests
    tests/guest_command_stream_tests.cpp
    src/guest_command_stream.cpp
  )
  target_include_directories(nullvi-guest-command-stream-tests PRIVATE include)
  target_compile_features(nullvi-guest-command-stream-tests PRIVATE cxx_std_20)
  add_test(NAME nullvi-guest-command-stream-parser COMMAND nullvi-guest-command-stream-tests)

  add_executable(nullvi-dxil-reflection-tests
    tests/dxil_reflection_tests.cpp
    src/dxil_reflection.cpp
  )
  target_include_directories(nullvi-dxil-reflection-tests PRIVATE include)
  target_compile_features(nullvi-dxil-reflection-tests PRIVATE cxx_std_20)
  add_test(NAME nullvi-dxil-reflection-parser COMMAND nullvi-dxil-reflection-tests)

  add_executable(nullvi-upload-ring-tests
    tests/upload_ring_allocator_tests.cpp
    src/upload_ring_allocator.cpp
  )
  target_include_directories(nullvi-upload-ring-tests PRIVATE include)
  target_compile_features(nullvi-upload-ring-tests PRIVATE cxx_std_20)
  add_test(NAME nullvi-upload-ring-allocator COMMAND nullvi-upload-ring-tests)
endif()
