# Bugs SameFrame has found

SameFrame has found 25 bugs in other people's compilers and drivers so far. Most came from `shader_hunt`, which writes random shaders and checks every API's answers against ones worked out on the CPU: 10,000 shaders on Windows, and 3,000 on a Mac. Each one was then cut down by hand to see whose fault it was.

Five were already known, and they're marked. The states are from 26 December 2026.

## Wrong answers

| Whose | What goes wrong | State |
| --- | --- | --- |
| NVIDIA, Vulkan | Writes to the wrong part of a vector when `?:` picks the index | Not reported yet |
| NVIDIA, D3D12 | A constant `bool` vector always reads as false when the index isn't known until it runs. WebGPU gets it too, as it runs on D3D12 | Not reported yet |
| NVIDIA, OpenGL | `max()` treats a `uint` made from a negative `int` as negative | Not reported yet, and the least certain one here |
| Apple's Metal compiler | Dividing a constant of 4294967168 or more, or taking its remainder | Not reported yet. [Another project](https://github.com/ThrudTheBarbarian/xc/pull/928) had already hit it |
| Apple's Metal compiler | `popcount` of a value that's all ones or all zeros gives 16, not 32 | Not reported yet |
| KosmicKrisp, Vulkan on Macs | Whole numbers that overflow give wrong comparisons and shifts | Not reported yet, but [a close one](https://gitlab.freedesktop.org/mesa/mesa/-/issues/17026) is |
| SPIRV-Tools | `~(x % 1)` on a vector is wrong once it's optimised | Already known, and [fixed](https://github.com/KhronosGroup/SPIRV-Tools/pull/7079) |
| SPIRV-Cross | Reads a value again inside a loop that has changed it | [Reported](https://github.com/KhronosGroup/SPIRV-Cross/issues/2804), with [a fix](https://github.com/KhronosGroup/SPIRV-Cross/pull/2807) waiting |
| Google's VROOOM, Vulkan on the CPU | A value read in a loop turns to 0 for threads that leave early | [Fixed](https://github.com/google/vrooom/pull/29) before we reported it |
| Google's VROOOM | A loop that never runs sends later writes to the wrong place | [Fixed](https://github.com/google/vrooom/pull/34) before we reported it |
| Google's VROOOM | The same triangle gets a different depth in two passes, so pixels go missing | [Fixed](https://github.com/google/vrooom/pull/23) before we reported it |

## Shaders that don't compile

| Whose | What goes wrong | State |
| --- | --- | --- |
| Slang | A `case` that falls through to a `break` makes invalid SPIR-V | [Reported](https://github.com/shader-slang/slang/issues/15375), with [our fix](https://github.com/shader-slang/slang/pull/15378) waiting |
| Slang | A constant vector shift that overflows makes invalid WGSL | [Reported](https://github.com/shader-slang/slang/issues/15376) |
| Slang | Writing part of a `bool` vector in a storage buffer makes invalid SPIR-V | [Reported](https://github.com/shader-slang/slang/issues/15377) |
| Slang | Crashes on `bwd_diff` of a function with a `case` that falls through | [Reported](https://github.com/shader-slang/slang/issues/15382) |
| Slang | Crashes writing HLSL for a `select` between constants | [Already known](https://github.com/shader-slang/slang/issues/15170) |
| Slang | A `bool` in a storage buffer makes invalid WGSL | [Already known](https://github.com/shader-slang/slang/issues/13590) |
| Slang | A `break` or `continue` in an `if` makes invalid SPIR-V, if the `switch` or loop around it gets simplified away | [Already known](https://github.com/shader-slang/slang/issues/7047) |
| SPIRV-Cross | Gives two variables the same name | [Reported](https://github.com/KhronosGroup/SPIRV-Cross/issues/2805), with [a fix](https://github.com/KhronosGroup/SPIRV-Cross/pull/2806) waiting |
| SPIRV-Cross | Doesn't rename a value called `input`, `sample` or another keyword | Not reported yet |
| Microsoft's DXC | Rejects valid code that can never run | [Reported](https://github.com/microsoft/DirectXShaderCompiler/issues/9241) |
| Microsoft's DXC | Makes code that its own checker rejects, from a short loop that can stop early | Not reported yet |
| Google's Dawn, WebGPU | Puts brackets round a cast, so the next `&` reads as "address of" | Not reported yet |
| NVIDIA, Vulkan and D3D12 | Runs out of memory on `4294967295 / x < y` | Not reported yet |
| Apple's Metal compiler | Crashes on two valid shaders with `bool` vectors in structs | Not reported yet |

## See one for yourself

On an RTX 2080 Ti with driver 610.88, this gives 1 on Vulkan and the right answer, 7, everywhere else:

```hlsl
uint zero = input[0];   // 0
uint2 v = uint2(1u);
v[zero != 0 ? 1 : 0] = 7;
output[0] = v[0];
```

On an Apple M4 with macOS 27.3.1, this gives 3579139454 when `x` is 3, not 1431655765:

```cpp
o[i] = 4294967295u / x[i];
```

## What we tested

- **Windows:** RTX 2080 Ti, driver 610.88. The NVIDIA bugs haven't been tried on a newer driver or another card.
- **Mac:** Apple M4, macOS 27.3.1, with KosmicKrisp from Vulkan SDK 1.4.370.
- **Linux:** Mesa's Lavapipe, and VROOOM at `db9548d`.
- **Compilers:** Slang 2026.24.2, and the versions of SPIRV-Tools and DXC that come with it, Dawn and the Windows SDK.

To look for more, see [Hunting for shader bugs](USAGE.md#hunting-for-shader-bugs).
