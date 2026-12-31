# cmake --build --preset release --target package makes a .zip or .tar.gz that runs from any folder
set(download_programs sameframe shader_hunt strict_test image_compare)
if(APPLE)
  set_target_properties(${download_programs} PROPERTIES INSTALL_RPATH "@executable_path/lib")
elseif(NOT WIN32)
  set_target_properties(${download_programs} PROPERTIES INSTALL_RPATH "$ORIGIN/lib")
endif()
install(TARGETS ${download_programs} RUNTIME DESTINATION . COMPONENT download)

if(WIN32)
  file(GLOB runtime_libraries "${slang_SOURCE_DIR}/bin/slang*.dll")
  # only for running shaders on the CPU, and it's huge
  list(FILTER runtime_libraries EXCLUDE REGEX "slang-llvm")
  install(FILES ${runtime_libraries} ${dxc_folder}/d3dcompiler_47.dll ${dxc_folder}/dxcompiler.dll
    ${dxc_folder}/dxil.dll DESTINATION . COMPONENT download)
  install(FILES ${agility_sdk_SOURCE_DIR}/build/native/bin/x64/D3D12Core.dll DESTINATION D3D12 COMPONENT download)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT download)
  include(InstallRequiredSystemLibraries)
elseif(APPLE)
  file(GLOB runtime_libraries "${slang_SOURCE_DIR}/lib/libslang-compiler.*.dylib"
    "${slang_SOURCE_DIR}/lib/libslang-gls*.dylib")
  install(FILES ${runtime_libraries} DESTINATION lib COMPONENT download)
  # macOS has no Vulkan of its own, so this brings the loader and driver from the SDK
  if(SAMEFRAME_VULKAN_LOADER)
    cmake_path(GET SAMEFRAME_VULKAN_LOADER PARENT_PATH vulkan_libraries)
    file(REAL_PATH "${vulkan_libraries}/libvulkan.dylib" vulkan_loader)
    install(FILES "${vulkan_loader}" DESTINATION lib RENAME libvulkan.dylib COMPONENT download)
    file(CONFIGURE OUTPUT download/libkosmickrisp_icd.json CONTENT [[{
  "file_format_version": "1.0.0",
  "ICD": { "library_path": "./libvulkan_kosmickrisp.dylib", "api_version": "1.4.0" }
}
]])
    install(FILES "${vulkan_libraries}/libvulkan_kosmickrisp.dylib"
      "${CMAKE_CURRENT_BINARY_DIR}/download/libkosmickrisp_icd.json" DESTINATION lib COMPONENT download)
  endif()
else()
  file(GLOB runtime_libraries "${slang_SOURCE_DIR}/lib/libslang-compiler.so.*"
    "${slang_SOURCE_DIR}/lib/libslang-gls*.so")
  install(FILES ${runtime_libraries} DESTINATION lib COMPONENT download)
endif()

# laid out like the repo, see app/data_files.h
install(DIRECTORY assets shaders DESTINATION data COMPONENT download)
install(FILES app/report.html DESTINATION data/app COMPONENT download)
install(DIRECTORY tests/strict DESTINATION data/tests COMPONENT download FILES_MATCHING PATTERN *.slang)
install(DIRECTORY ${CMAKE_BINARY_DIR}/shaders/ DESTINATION data/built_shaders COMPONENT download
  PATTERN *.d EXCLUDE PATTERN rhi_* EXCLUDE)
install(FILES README.md USAGE.md LICENSE DESTINATION . COMPONENT download)
install(DIRECTORY .github/images DESTINATION .github COMPONENT download)

function(licence name file)
  install(FILES "${file}" DESTINATION licences RENAME "${name}.txt" COMPONENT download)
endfunction()
licence(cgltf third_party/cgltf/LICENSE)
licence(dawn third_party/licences/dawn.txt)
licence(HandmadeMath third_party/HandmadeMath/LICENSE)
licence(imgui "${imgui_SOURCE_DIR}/LICENSE.txt")
licence(lodepng third_party/lodepng/LICENSE)
licence(meshoptimizer "${meshoptimizer_SOURCE_DIR}/LICENSE.md")
licence(sdl3 "${sdl3_SOURCE_DIR}/LICENSE.txt")
licence(slang "${slang_SOURCE_DIR}/LICENSE")
licence(volk "${volk_SOURCE_DIR}/LICENSE.md")
licence(vma "${vma_SOURCE_DIR}/LICENSE.txt")
# for Abseil, SPIRV-Cross, SPIRV-Tools, the Vulkan loader and the Khronos headers
licence(Apache-2.0 "${slang_SOURCE_DIR}/LICENSES/Apache-2.0.txt")
install(DIRECTORY "${slang_SOURCE_DIR}/third-party-notices/" DESTINATION licences/slang COMPONENT download)
if(WIN32)
  licence(d3d12ma "${d3d12ma_SOURCE_DIR}/LICENSE.txt")
  licence(agility-sdk "${agility_sdk_SOURCE_DIR}/LICENSE.txt")
  licence(dxcompiler third_party/licences/dxcompiler.txt)
elseif(APPLE)
  licence(kosmickrisp third_party/licences/kosmickrisp.txt)
endif()
install(FILES third_party/README.md DESTINATION licences COMPONENT download)

if(WIN32)
  set(CPACK_GENERATOR ZIP)
  set(system windows-x64)
elseif(APPLE)
  set(CPACK_GENERATOR TGZ)
  set(system macos-arm64)
else()
  set(CPACK_GENERATOR TGZ)
  set(system linux-x64)
  set(CPACK_STRIP_FILES ON)
endif()
set(CPACK_PACKAGE_FILE_NAME "sameframe-${PROJECT_VERSION}-${system}")
# leaves out what the libraries would install
set(CPACK_COMPONENTS_ALL download)
set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
set(CPACK_COMPONENT_INCLUDE_TOPLEVEL_DIRECTORY ON)
set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE)
include(CPack)
