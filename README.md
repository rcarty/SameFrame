# rc-sameframe

A graphics testbed that draws the same frame through Vulkan, D3D12, WebGPU, OpenGL and Metal, side by side, so the APIs can be compared. Shaders are written once in Slang.

It's early days. Vulkan, WebGPU, OpenGL and, on Windows, D3D12 all work at once in one window, and WebGPU works in Chrome too. Macs have Vulkan, WebGPU and Metal, and need macOS 26. Start with [the RHI header](include/sameframe/rhi.h).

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

`build/debug/strict_test tests/strict` runs 46 small checks with known answers on every backend and shows them side by side. They cover maths, atomics, packing, NaN, struct layout, barriers, filtering, blending and depth. Add `--only "sin and cos"` for one check, or `--broken` to put a mistake in every shader and see that each one is caught.

Every backend draws the same picture with the same camera, and each one shows a slice of it. Drag the lines between them to compare, or double-click one to even them out. The buttons underneath switch to whole pictures in a grid, or a single backend. Drag the picture to orbit, drag with the right mouse button to pan, and scroll to zoom. Press H to hide the panels.

Save a file in `shaders` while it runs and every pane picks it up. If it doesn't compile, the panel shows why and the last good one stays. Values in a shader's `params` buffer become sliders, set up with `[Range(min, max, default)]` and `[Color(r, g, b)]` as in [cube.slang](shaders/cube.slang). `[Group("Sun")]` puts a heading over a value and those after it, and whole numbers from 0 to 1 become switches. Click a slider's number to type one. **Demos** switches demo, and the options below start with one. **Times** shows how long each backend takes. Use the release preset for real numbers, as other builds check for mistakes too.

- `--backend vulkan,d3d12` picks which ones to show, and `--backend vulkan` shows just one.
- `--demo triangle` draws one triangle instead.
- `--demo mpm` drops a marble knot made of Gaussian splats onto the floor, which stretch and squash with it. Its material slider goes from jelly (0) to sand, snow and liquid (3). Turn off **Splats** to draw each particle as a ball instead.
- `--demo gpu_driven` draws a planet with a ring of a million rocks. Compute shaders pick what's visible and write the draws, so the CPU does the same work however many there are. Turn off **Occlusion** to draw hidden rocks too, or turn on **Freeze** to keep the current list while you fly around. On Vulkan, D3D12 and Metal GPUs with mesh shaders, turn on **Mesh shaders** to draw them in pieces of up to 64 triangles and skip the ones that are hidden or face away, and **Show meshlets** gives each piece a colour.
- `--demo ocean` draws a deep sea made of 49,000 waves, added up with FFTs in compute shaders. Sliders set the wind, swell, foam, sun and clouds. The sea loops every 273 seconds, and never loses accuracy however long it runs.
- `--demo gltf` draws a glTF scene with metal and roughness materials, a sun that casts shadows, and a sky that lights it and shows in reflections. **Demos** lists what's in the `scenes` folder, and `cmake --build --preset debug --target sponza` downloads Sponza into it, which has [its own licence](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/Sponza). You can also drop a `.glb` or `.gltf` file on the window, or start with `--scene file.glb`. On Vulkan, D3D12 and Metal, turn on **Ray shadows** to trace the shadows instead, which softens them with distance. GPUs without ray tracing, WebGPU and OpenGL keep using shadow maps.
- `--shader file.slang` runs a shader of your own, see below.
- `--set size=0.5` starts a slider somewhere else, and can be used more than once. It takes the name in the shader.
- `--view grid` starts with another view: `split`, `grid`, `single` or `difference`.
- `--camera file.txt` starts from a camera saved with the panel's **Save camera** button.

`sameframe --help` lists the rest.

### Your own shaders

Drop a `.slang` file on the window, or start with `--shader file.slang`. It runs on every backend, its `params` become sliders, and it reloads when you save it. The panel says whether the pictures match, and which backends can't run it.

It needs a fragment shader, compute shaders or both, with every binding in a `ParameterBlock`. [example.slang](shaders/example.slang) and [example_histogram.slang](shaders/example_histogram.slang) are good ones to copy.

- **A fragment shader** that covers the whole picture. It can bring a vertex shader too, which draws 3 vertices.
- **Compute shaders** run first, in the order they're in the file. Each one covers the picture, or as many threads as `[Run(x, y, z)]` says. Without a fragment shader, they write the picture to an `RWTexture2D<float4> output`, which they can't read.

`import sameframe` gives you all of these:

- `ConstantBuffer<Frame> frame` has the time, the resolution and the camera.
- `[File("wood.jpg")] Texture2D<float4> wood` loads a PNG or JPEG, without mipmaps or any sRGB conversion. Leave out `[File]` to get a test picture.
- `SamplerState` blends and repeats, unless it has `[Nearest]` or `[Clamp]`.
- `[File("points.bin")] StructuredBuffer<Point> points` loads raw bytes. APIs pack `float3` differently, so stick to `float4`.
- `[Count(256)] RWStructuredBuffer<uint> bins` is for passing things between shaders, and is all 0 at the start of each frame. `[PerPixel]` gives it one item for each pixel.

Files have to be in the shader's folder, or one inside it. They reload when they're saved too, and test cases include them.

GPUs can round differently without being wrong, so pictures match if no more than 1 pixel in 1,000 differs by more than 2 out of 255. If they don't match, **Save test case** makes a folder to attach to a bug report. It has the shader, each backend's picture and compiled code, the GPU and driver versions, and the command that runs it again.

The same check works without a window. It times each backend too, only saves the folder if there's a difference, and fails if they don't all match:

```sh
sameframe --shader file.slang --check result
```

### Comparing backends

- **Differences:** press **Differences**, or start with `--view difference`. The first pane keeps its picture, and the others show where theirs doesn't match it.
- **Timings:** the live times are rough, as the backends slow each other down. **Time one at a time** gives each backend the GPU to itself, then draws a graph and can save it.

These run without opening a window:

```sh
sameframe --image out.png --frame 100        # out-vulkan.png and so on, or just out.png for one backend
sameframe --difference diff.png --frame 100  # where each backend differs from the first
sameframe --time times.csv                   # every time measured, and a graph in times.svg
```

`image_compare a.png b.png --heat-map diff.png` compares any two images.

### Hunting for shader bugs

```sh
shader_hunt hunt --minutes 60
```

This writes random Slang compute shaders and runs each one on every backend. It works out the right answers on the CPU, so it catches a bug even if every backend makes the same mistake. The shaders only use whole numbers, and steer clear of anything without one right answer, such as dividing by zero.

When one goes wrong, it takes bits out until only the cause is left, then saves it in `hunt/findings` with a guess at who to blame. `hunt/summary.md` counts them, and `hunt/causes.md` groups them by cause, with an example of each. Crashes and hangs only lose the shader that caused them. Stop it with Ctrl+C, and run it again to carry on.

`shader_hunt --group hunt` groups them again without testing anything. `shader_hunt --case hunt/findings/12` runs one again, and `--show 12` prints the shader that seed 12 makes. `--plant wrong` puts a mistake in on purpose, to see it get caught.

### GPU reports

```sh
sameframe --report gpu.html
```

This runs the strict tests and every demo on each backend, one at a time, and takes a few minutes. The page has your GPU and driver versions, which backends agree, pictures and timings. It's one file that works offline, so you can send it to someone. `gpu.json` has the same numbers for other programs to read, without the pictures.

Nothing is uploaded, and neither file has your name or folders in it. Use the release preset, so the times are real. If a driver crashes, the report still has everything up to then.

WebGPU runs on a prebuilt copy of Google's Dawn that CMake downloads. Leave it out with `-DSAMEFRAME_WEBGPU=OFF`.

OpenGL needs version 4.6, or 4.5 with a few extensions, on Windows or Linux. It has no ray tracing or bindless textures, and on Linux it needs X11 or XWayland for a window. Leave it out with `-DSAMEFRAME_OPENGL=OFF`.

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
