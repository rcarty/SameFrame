# Other people's code

SameFrame is MIT, but it uses these, which have their own licences. A download has the licences in its `licences` folder.

In this folder:

| | What it does | Licence |
| --- | --- | --- |
| [cgltf](cgltf) | Reads glTF files | MIT |
| [glad](glad) | Loads OpenGL | CC0, from Apache 2.0 and MIT headers |
| [HandmadeMath](HandmadeMath) | Vectors and matrices | CC0 |
| [LodePNG](lodepng) | Reads and writes PNGs | zlib |
| [stb_image](stb) | Reads JPEGs | MIT or public domain |

Downloaded by CMake:

| | What it does | Licence |
| --- | --- | --- |
| [Slang](https://github.com/shader-slang/slang) | Compiles shaders. Its download has glslang, SPIRV-Tools and others in it | Apache 2.0 with LLVM exception |
| [Dawn](https://dawn.googlesource.com/dawn) | WebGPU on the desktop. Its download has Abseil and SPIRV-Tools in it | BSD |
| [SDL](https://github.com/libsdl-org/SDL) | Windows and input | zlib |
| [Dear ImGui](https://github.com/ocornut/imgui) | The panels | MIT |
| [meshoptimizer](https://github.com/zeux/meshoptimizer) | Cuts up and simplifies meshes | MIT |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | Vulkan's API | Apache 2.0 or MIT |
| [volk](https://github.com/zeux/volk) | Loads Vulkan | MIT |
| [VulkanMemoryAllocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) | Memory on Vulkan | MIT |
| [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) | Turns shaders into GLSL for OpenGL | Apache 2.0 |
| [D3D12MemoryAllocator](https://github.com/GPUOpen-LibrariesAndSDKs/D3D12MemoryAllocator) | Memory on D3D12 | MIT |
| [DirectX 12 Agility SDK](https://www.nuget.org/packages/Microsoft.Direct3D.D3D12) | D3D12 itself | Microsoft's own |

Windows builds also copy Microsoft's shader compilers from the Windows SDK. Mac downloads bring the [Vulkan loader](https://github.com/KhronosGroup/Vulkan-Loader) (Apache 2.0) and [KosmicKrisp](https://github.com/LunarG/KosmicKrisp) (MIT), which runs Vulkan on Metal, both from the Vulkan SDK. The fonts and pictures are in [assets/CREDITS.md](../assets/CREDITS.md).
