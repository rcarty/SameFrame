# rc-sameframe

A graphics testbed that draws the same frame through Vulkan, D3D12, WebGPU and Metal, side by side, so the APIs can be compared. Shaders are written once in Slang.

It's early days. So far it draws one triangle, with Vulkan, WebGPU, or D3D12 on Windows. Start with [the RHI header](include/sameframe/rhi.h).

## Setup

You need the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home) (it includes the Slang compiler), CMake 3.25, Ninja, a C++17 compiler, clang-format and clang-tidy. On Windows all but the SDK come with Visual Studio, and `tools\vsdev` puts them on the PATH for one command, such as `tools\vsdev cmake --preset debug`.

```sh
git config core.hooksPath .githooks   # once per clone, checks each push
cmake --preset debug
cmake --build --preset debug
ctest --test-dir build/debug
build/debug/sameframe
```

`--backend d3d12` picks D3D12. `sameframe --image out.png` writes one frame to a file instead of opening a window. `image_compare a.png b.png --heat-map diff.png` compares two images.

`--backend webgpu` picks WebGPU. It runs on a prebuilt copy of Google's Dawn that CMake downloads. Leave it out with `-DSAMEFRAME_WEBGPU=OFF`.

## Licence

MIT, see [LICENSE](LICENSE).
