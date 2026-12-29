include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

FetchContent_Declare(sdl3
  GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
  GIT_TAG release-3.4.22
  GIT_SHALLOW ON
  SYSTEM)
set(SDL_SHARED OFF)
set(SDL_STATIC ON)
set(SDL_TEST_LIBRARY OFF)

FetchContent_Declare(vulkan_headers
  GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
  GIT_TAG v1.4.350
  GIT_SHALLOW ON
  SYSTEM)

FetchContent_Declare(volk
  GIT_REPOSITORY https://github.com/zeux/volk.git
  GIT_TAG 1.4.350
  GIT_SHALLOW ON
  SYSTEM)
set(VOLK_PULL_IN_VULKAN OFF)
set(VOLK_HEADERS_ONLY ON)

FetchContent_Declare(vma
  GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
  GIT_TAG v3.4.0
  GIT_SHALLOW ON
  SYSTEM)

# no CMake of its own
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.93.1
  GIT_SHALLOW ON
  SYSTEM)

FetchContent_Declare(meshoptimizer
  GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
  GIT_TAG v1.3
  GIT_SHALLOW ON
  SYSTEM)

FetchContent_MakeAvailable(sdl3 imgui)
# MSVC can't use /O2 with some of the usual debug flags, so take them out for this one
set(debug_flags "${CMAKE_CXX_FLAGS_DEBUG}")
string(REGEX REPLACE "/(Ob0|Od|RTC1)" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
FetchContent_MakeAvailable(meshoptimizer)
set(CMAKE_CXX_FLAGS_DEBUG "${debug_flags}")
# it's far too slow to use in a debug build otherwise
if(MSVC)
  target_compile_options(meshoptimizer PRIVATE $<$<CONFIG:Debug>:/O2>)
else()
  target_compile_options(meshoptimizer PRIVATE $<$<CONFIG:Debug>:-O2>)
endif()
if(NOT EMSCRIPTEN)
  FetchContent_MakeAvailable(vulkan_headers volk vma)
endif()

if(SAMEFRAME_OPENGL)
  FetchContent_Declare(spirv_cross
    GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Cross.git
    GIT_TAG vulkan-sdk-1.4.370.0
    GIT_SHALLOW ON
    SYSTEM)
  # lets these replace its own defaults
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(SPIRV_CROSS_CLI OFF)
  set(SPIRV_CROSS_ENABLE_TESTS OFF)
  set(SPIRV_CROSS_ENABLE_HLSL OFF)
  set(SPIRV_CROSS_ENABLE_MSL OFF)
  set(SPIRV_CROSS_ENABLE_CPP OFF)
  set(SPIRV_CROSS_ENABLE_REFLECT OFF)
  set(SPIRV_CROSS_ENABLE_UTIL OFF)
  set(SPIRV_CROSS_SKIP_INSTALL ON)
  FetchContent_MakeAvailable(spirv_cross)
  # it throws inside, and its C API catches
  if(MSVC)
    foreach(library core glsl c)
      target_compile_options(spirv-cross-${library} PRIVATE /EHsc)
    endforeach()
  endif()
endif()

if(WIN32)
  # a nuget package is a zip
  FetchContent_Declare(agility_sdk
    URL https://api.nuget.org/v3-flatcontainer/microsoft.direct3d.d3d12/1.621.0/microsoft.direct3d.d3d12.1.621.0.nupkg
    URL_HASH SHA256=560fb6b1904812529fb505a71840674ec1f34bbe48fba47729170370cdaf0141
    DOWNLOAD_NAME agility_sdk.zip)
  # only its source file is used, as its own CMake can't see the Agility SDK
  FetchContent_Declare(d3d12ma
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/D3D12MemoryAllocator.git
    GIT_TAG v3.3.1
    GIT_SHALLOW ON
    SOURCE_SUBDIR include)
  FetchContent_MakeAvailable(agility_sdk d3d12ma)
endif()
