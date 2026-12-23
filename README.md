# rc-sameframe

A graphics testbed that draws the same frame through Vulkan, D3D12, WebGPU and Metal, side by side, so the APIs can be compared. Shaders are written once in Slang.

It's early days. So far it spins a grid of cubes with Vulkan, WebGPU and, on Windows, D3D12, all at once in one window. Start with [the RHI header](include/sameframe/rhi.h).

## Setup

You need the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home) for its error checking, CMake 3.25, Ninja, a C++17 compiler, clang-format and clang-tidy. On Windows all but the SDK come with Visual Studio, and `tools\vsdev` puts them on the PATH for one command, such as `tools\vsdev cmake --preset debug`.

```sh
git config core.hooksPath .githooks   # once per clone, checks each push
cmake --preset debug
cmake --build --preset debug
ctest --test-dir build/debug
build/debug/sameframe
```

GitHub runs the same checks on Windows and Linux after each push to `main`, on software GPUs. Set `SAMEFRAME_ADAPTER` to part of a GPU's name to pick which one the tests use.

Each backend gets its own pane, and they all draw the same frame with the same camera. Drag with the left mouse button to orbit, drag with the right to pan, and scroll to zoom.

Save a file in `shaders` while it runs and every pane picks it up. If it doesn't compile, the panel shows why and the last good one stays. Values in a shader's `params` buffer become sliders, set up with `[Range(min, max, default)]` and `[Color(r, g, b)]` as in [cube.slang](shaders/cube.slang). The panel also times each backend. Use the release preset for real numbers, as other builds check for mistakes too.

- `--backend vulkan,d3d12` picks which ones to show, and `--backend vulkan` shows just one.
- `--demo triangle` draws one triangle instead.
- `--demo mpm` drops a marble knot made of particles onto the floor. Its material slider goes from jelly (0) to sand, snow and liquid (3).
- `--demo gpu_driven` draws a planet with a ring of a million rocks. Compute shaders pick what's visible and write the draws, so the CPU does the same work however many there are. Set `occlusion` to 0 to draw hidden rocks too, or `freeze` to 1 to keep the current list while you fly around.
- `--demo gltf` draws a glTF scene with metal and roughness materials, a sun that casts shadows, and a sky that lights it and shows in reflections. `--scene file.glb` picks the file, and without it you get the test scene in `assets`.
- `--set size=0.5` starts a slider somewhere else, and can be used more than once.
- `--camera file.txt` starts from a camera saved with the panel's **Save camera** button.

`sameframe --help` lists the rest.

### Comparing backends

- **Differences:** tick **Show differences**, or start with `--view difference`. The first pane keeps its picture, and the others show where theirs doesn't match it.
- **Timings:** the times in the panel are rough, as the panes slow each other down. **Time one at a time** gives each backend the GPU to itself, then draws a graph and can save it.

These run without opening a window:

```sh
sameframe --image out.png --frame 100        # out-vulkan.png and so on, or just out.png for one backend
sameframe --difference diff.png --frame 100  # where each backend differs from the first
sameframe --time times.csv                   # every time measured, and a graph in times.svg
```

`image_compare a.png b.png --heat-map diff.png` compares any two images.

WebGPU runs on a prebuilt copy of Google's Dawn that CMake downloads. Leave it out with `-DSAMEFRAME_WEBGPU=OFF`.

glTF files can be `.gltf` or `.glb`, with PNG or JPEG textures. Animation, skins, morph targets, vertex colours, a second set of texture coordinates and compressed files aren't supported yet, and the loader says so when it skips something. `tools/make_test_scene.py` writes the test scene.

## In Chrome

This needs the desktop build above and [emsdk](https://emscripten.org/docs/getting_started/downloads.html) 7.0.5 or later, with its `emsdk_env` script run in the same terminal.

```sh
cmake --preset web
cmake --build --preset web
```

Open `build/web/sameframe.html` in Chrome 150 or later. Each page is a single file, so it doesn't need a server. Shaders are compiled into it, so there's no hot reload. Options go in the address, such as `sameframe.html?demo=triangle`.

`gpu_sort_test.html` sorts on the GPU and checks every answer against the CPU, and `gpu_sort_bench.html` times it.

## Licence

MIT, see [LICENSE](LICENSE). The sky picture is CC0, see [assets/CREDITS.md](assets/CREDITS.md).
