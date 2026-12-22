# rc-sameframe

A graphics testbed that draws the same frame through Vulkan, D3D12, WebGPU and Metal, side by side, so the APIs can be compared. Shaders are written once in Slang.

It's at the planning stage, and nothing renders yet. Start with [the draft RHI header](include/sameframe/rhi.h).

## Setup

You need CMake 3.24, Ninja, a C++17 compiler, clang-format and clang-tidy. On Windows they all come with Visual Studio, and `tools\vsdev` puts them on the PATH for one command, such as `tools\vsdev cmake --preset debug`.

```sh
git config core.hooksPath .githooks   # once per clone, checks each push
cmake --preset debug
cmake --build --preset debug
```

## Licence

MIT, see [LICENSE](LICENSE).
