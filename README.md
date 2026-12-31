# SameFrame

**One shader, five graphics APIs, side by side.**

![Mini Nanite, Sponza and an ocean, each split between Vulkan, D3D12, WebGPU and OpenGL](.github/images/demos.webp)

SameFrame draws the same frame with every API your computer has: Vulkan, D3D12, WebGPU, OpenGL and Metal. Drag a line across the picture to swap one for another. If they're all doing their job, you can't see the join.

They aren't always. Drivers and shader compilers have bugs too, and with only one picture to look at, it's easy to blame your own code. With a few of them next to each other, the odd one out is hard to miss.

## What it's good for

- **Checking your own shader.** Drop in a [Slang](https://shader-slang.org) file and play with its sliders. SameFrame tells you if any API draws it differently, and how long each one takes.
- **Catching bugs that aren't yours.** It has small tests with known answers, and [a tool that writes random shaders](USAGE.md#hunting-for-shader-bugs) until something breaks. It has already found plenty in real drivers and compilers.
- **Learning how the APIs work.** Five backends sit behind [one small header](include/sameframe/rhi.h), and every demo runs on all of them, with no engine in the way.
- **Having a play.** There's an ocean, a million rocks, squashy jelly, sand, snow and water, ray traced shadows, and a small Nanite.

![10,000 sculptures, and the same view with each cluster of triangles in its own colour](.github/images/mini_nanite.jpg)

That's the small Nanite: 10,000 sculptures, with a million triangles each. On the right, each cluster of triangles that the GPU picked to draw has its own colour.

It's early days, so expect rough edges.

| | Vulkan | D3D12 | WebGPU | OpenGL | Metal |
| --- | --- | --- | --- | --- | --- |
| Windows | Yes | Yes | Yes | Yes | |
| Linux | Yes | | Yes | Yes | |
| macOS 26 | Yes | | Yes | | Yes |
| Chrome | | | Yes | | |

## Try it

[Download it](https://github.com/rcarty/SameFrame/releases/latest) for Windows or Linux (Ubuntu 24.04 or newer), unpack it anywhere and run `sameframe`. Windows may warn you that it doesn't know the app, as it isn't signed.

On a Mac with an Apple chip and macOS 26 or newer, paste this into Terminal. macOS blocks the same file if it comes from a browser, as Apple hasn't checked it.

```sh
curl -L https://github.com/rcarty/SameFrame/releases/download/v0.1.0/sameframe-0.1.0-macos-arm64.tar.gz | tar xz
sameframe-0.1.0-macos-arm64/sameframe
```

Drag the lines to compare the APIs, drag the picture to look around, and pick another demo under **Demos**.

![The app, with Sponza split between Vulkan, D3D12, WebGPU and OpenGL](.github/images/split.jpg)

## Check your own shader

Drop a `.slang` file on the window, or run:

```sh
sameframe --shader file.slang
```

Its `params` become sliders, and it reloads when you save it. This does the same check without a window, and fails if the pictures don't match:

```sh
sameframe --shader file.slang --check result
```

If they don't match, `result` has everything you need for a bug report: the shader, each API's picture and compiled code, your driver versions, and the command to run it again.

[example.slang](shaders/example.slang) is a good one to copy, and [USAGE.md](USAGE.md#your-own-shaders) covers the rest.

## Build it

You need CMake 3.25, Ninja and a C++17 compiler. On Windows they all come with Visual Studio 2022, and `tools\vsdev` puts them on the PATH for one command, such as `tools\vsdev cmake --preset release`. On a Mac, get the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home), then the rest with [Homebrew](https://brew.sh):

```sh
xcode-select --install
brew install cmake ninja
```

On Ubuntu:

```sh
sudo apt install git cmake ninja-build g++ libx11-dev libxcursor-dev libxext-dev libxfixes-dev libxi-dev libxkbcommon-dev libxrandr-dev libxss-dev libxtst-dev
```

Then, on any of them:

```sh
git clone https://github.com/rcarty/SameFrame.git
cd SameFrame
cmake --preset release
cmake --build --preset release
build/release/sameframe
```

CMake downloads everything else, which takes about 650 MB of disk space.

WebGPU runs on a prebuilt copy of Google's Dawn that CMake downloads. Leave it out with `-DSAMEFRAME_WEBGPU=OFF`.

OpenGL needs version 4.6, or 4.5 with a few extensions, on Windows or Linux. It has no ray tracing or bindless textures, and on Linux it needs X11 or XWayland for a window. Leave it out with `-DSAMEFRAME_OPENGL=OFF`.

### Working on it

Use the debug preset, which checks for mistakes as it runs. It needs the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home), clang-format and clang-tidy too. On a Mac, the last two come with `brew install llvm`, which you then add to your PATH.

```sh
git config core.hooksPath .githooks   # once per clone, checks each push
cmake --preset debug
cmake --build --preset debug
ctest --test-dir build/debug
```

GitHub runs the same checks on Windows and Linux after each push to `main`, on software GPUs. Set `SAMEFRAME_ADAPTER` to part of a GPU's name to pick which one the tests use. `tools/make_test_scene.py` writes the test scene.

### In Chrome

This needs the debug build above and [emsdk](https://emscripten.org/docs/getting_started/downloads.html) 7.0.5 or later, with its `emsdk_env` script run in the same terminal.

```sh
cmake --preset web
cmake --build --preset web
```

Open `build/web/sameframe.html` in Chrome 150 or later. Each page is a single file, so it doesn't need a server. Shaders are compiled into it, so there's no hot reload. Options go in the address, such as `sameframe.html?demo=triangle`.

`gpu_sort_test.html` sorts on the GPU and checks every answer against the CPU, and `gpu_sort_bench.html` times it.

## Licence

MIT, see [LICENSE](LICENSE). The libraries, fonts and pictures it uses have their own licences, listed in [third_party](third_party/README.md) and [assets](assets/CREDITS.md). The scene with the curtains is Sponza, by Frank Meinl and Crytek.
