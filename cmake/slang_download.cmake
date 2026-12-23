set(slang_version 2026.24.2)
if(WIN32)
  set(slang_package windows-x86_64.zip)
  set(slang_hash fb138ece3d9d67ecd34006a19cd08e60e089e3bbe2fab6949f6ae7f09bada757)
elseif(APPLE)
  set(slang_package macos-aarch64.zip)
  set(slang_hash 906075d0cf31aeb272399d423fe027d6743abe6419eab0edf1e7ce3b6f53871c)
else()
  set(slang_package linux-x86_64.tar.gz)
  set(slang_hash 3f44ec49175057f46ec4391d632c0ee32088e44c84b621694f744684cf39bafc)
endif()
FetchContent_Declare(slang
  URL https://github.com/shader-slang/slang/releases/download/v${slang_version}/slang-${slang_version}-${slang_package}
  URL_HASH SHA256=${slang_hash})
FetchContent_MakeAvailable(slang)
find_package(slang REQUIRED CONFIG NO_DEFAULT_PATH
  PATHS "${slang_SOURCE_DIR}/cmake" "${slang_SOURCE_DIR}/lib/cmake/slang")
set(SLANGC "${slang_SOURCE_DIR}/bin/slangc${CMAKE_EXECUTABLE_SUFFIX}")
if(WIN32)
  file(GLOB slang_dlls "${slang_SOURCE_DIR}/bin/slang*.dll")
  # Slang and Dawn both need the Windows shader compilers next to the exe
  find_path(dxc_folder dxil.dll PATHS "$ENV{WindowsSdkDir}/Redist/D3D/x64" NO_DEFAULT_PATH REQUIRED)
  file(COPY ${slang_dlls} ${dxc_folder}/d3dcompiler_47.dll ${dxc_folder}/dxcompiler.dll ${dxc_folder}/dxil.dll
       DESTINATION ${CMAKE_BINARY_DIR})
endif()
