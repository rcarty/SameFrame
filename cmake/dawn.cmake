# prebuilt by Google, builds from July 2026 on don't link with Visual Studio 2022
set(dawn_version 20260420.230544)
set(dawn_commit 78a1bb0b179f2eaeb9e881f6d4bae4d545dc6518)

if(WIN32)
  # MSVC can't mix debug and release libraries
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(dawn_package windows-latest-Debug)
    set(dawn_hash abd381a4f106831f7e1d71dc46ea24f209e536719b557356923e9b76deb43f4d)
  else()
    set(dawn_package windows-latest-Release)
    set(dawn_hash 541d4aa11ac0768fa029db8e6cc2d406a49a9c99f485eccb42455c046e3c292b)
  endif()
elseif(APPLE)
  set(dawn_package macos-latest-Release)
  set(dawn_hash c6495063f1eaf940971fdcc64bf2715ee229e4a8098636c85c0dc7187f2ad81c)
else()
  set(dawn_package ubuntu-latest-Release)
  set(dawn_hash 1edf9e96a793b88a5605219e4a71e59b2adcbf90ad280728c50ffd6672efc67b)
endif()

FetchContent_Declare(dawn
  URL https://github.com/google/dawn/releases/download/v${dawn_version}/Dawn-${dawn_commit}-${dawn_package}.tar.gz
  URL_HASH SHA256=${dawn_hash})
FetchContent_MakeAvailable(dawn)

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
find_package(Dawn REQUIRED CONFIG NO_DEFAULT_PATH
  PATHS "${dawn_SOURCE_DIR}/lib/cmake/Dawn" "${dawn_SOURCE_DIR}/lib64/cmake/Dawn")

# Dawn isn't built with AddressSanitizer, and MSVC won't link it to code that marks up containers
if(MSVC AND SAMEFRAME_ASAN)
  add_compile_definitions(_DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION _DISABLE_OPTIONAL_ANNOTATION)
endif()

if(WIN32)
  # Dawn needs these to compile shaders, and can only load them from next to the exe
  find_path(dawn_compilers dxil.dll PATHS "$ENV{WindowsSdkDir}/Redist/D3D/x64" NO_DEFAULT_PATH REQUIRED)
  file(COPY ${dawn_compilers}/d3dcompiler_47.dll ${dawn_compilers}/dxcompiler.dll ${dawn_compilers}/dxil.dll
       DESTINATION ${CMAKE_BINARY_DIR})
endif()
