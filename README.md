# AMD Video Enhancer (AMD-VE)

> **Linux-first · AMD-first · Experimental beta**

AMD-VE is a native C++20 video-enhancement application for AMD GPUs. It combines ROCm, MiGraphX, HIP, Vulkan, and FFmpeg to restore, clean, and upscale video through an AMD-oriented inference and media pipeline. It is built around AMD's stack on purpose rather than CUDA, so that AMD hardware gets a first-class path instead of a fallback.

## How this project was built

AMD-VE is AI-assisted: the code was written with AI coding assistants, directed by the maintainer (alias Rolaand-Jayz), who set requirements, ran the builds and benchmarks, and drove several rounds of review and fixes (visible in the git history). It is not hand-written code, and nothing here claims it is. The claims in this repository are limited to what the tests, logs, and benchmark files in the repo can show; see [`docs/VALIDATION_AND_EVIDENCE.md`](docs/VALIDATION_AND_EVIDENCE.md).

## Verified scope

- Public beta: `v0.1.0-beta.1`
- Primary verified system: Arch Linux, Ryzen 7 7800X3D, Radeon RX 7900 GRE
- Primary verified path: MiGraphX inference with FFmpeg media processing
- Other backends and package targets are documented by support tier; packaging reach is not proof of universal compatibility
- Experimental software: not presented as production-ready

## MiGraphX optimization work (submitted upstream)

While working on AMD-VE, MiGraphX behaviour limited the app's performance, so the app bundles a customized MiGraphX toolchain and the changes were submitted to the upstream project.

**One measured result, one workload.** A wavefront-aware pointwise launch-bound change reduced oversized Wave32 PReLU-heavy launches from a `local=1024`-style geometry to `local=128`. In the [AMDMIGraphX #4668](https://github.com/ROCm/AMDMIGraphX/pull/4668) description, the isolated perf path (`migraphx-driver perf --migraphx --gpu --enable-offload-copy`) on `gfx1100` measured **11.80 ms to 8.31 ms total** (11.90 ms to 8.39 ms mean), about 30%, against the previous head of the same patch series. The model was `2x_OpenProteus_Compact_i2_70K_fp32.onnx` at FP16, input shape `8x3x192x192`.

**Limits of that number.**

- It is one model, one input shape, one precision, and one GPU architecture. It is not a claim that MiGraphX as a whole became 30% faster.
- A reviewer on that pull request asked for the work to be split and for performance to be validated against a larger set of models and architectures. That wider validation has not been done.
- The baseline is the preceding patch in the series, not stock upstream MiGraphX.
- The MiGraphX tests for that PR were run in a build without rocMLIR, as the PR itself notes.

**Upstream status** (checked with `gh pr view` on 2026-12-09): #4668 was closed without merging after the reviewer asked for it to be split. The split pull requests, [#4707](https://github.com/ROCm/AMDMIGraphX/pull/4707), [#4708](https://github.com/ROCm/AMDMIGraphX/pull/4708), [#4709](https://github.com/ROCm/AMDMIGraphX/pull/4709), and [#4710](https://github.com/ROCm/AMDMIGraphX/pull/4710), were open and unmerged at that time. None of this work is in upstream MiGraphX yet, which is why the beta packages bundle a custom MiGraphX runtime.

## Release snapshot

**Current public state:** `v0.1.0-beta.1` is published on the GitHub Releases page as the first public beta prerelease from `main`.

**Verified primary system:** Arch Linux + Ryzen 7 7800X3D + Radeon RX 7900 GRE.

**Primary verified backend path:** MiGraphX inference with the FFmpeg media pipeline on that reference system.

**Bundled MiGraphX reality:** the current beta prerelease packages bundle a custom MiGraphX runtime/toolchain because the required upstream behavior is not yet available in the stock system path.

**Support boundary:** package targets are broader than verified compatibility. Packaging reach is not the same thing as support proof.

Start with these canonical release-facing docs before assuming more than the repo can currently prove:

- [`docs/RELEASE_STATUS.md`](docs/RELEASE_STATUS.md)
- [`docs/SUPPORT_TIERS.md`](docs/SUPPORT_TIERS.md)
- [`docs/LIMITATIONS.md`](docs/LIMITATIONS.md)
- [`docs/VALIDATION_AND_EVIDENCE.md`](docs/VALIDATION_AND_EVIDENCE.md)
- [`docs/BETA_TESTING_PROGRAM.md`](docs/BETA_TESTING_PROGRAM.md)

## Why this kind of app matters

Old video is usually not “bad” in just one way. It is often blurry, noisy, blocky, over-compressed, poorly scaled, repeatedly re-encoded, damaged by weak capture hardware, or scarred by years of format conversion.

That is why video enhancement tools matter. When they are done well, they can:

- recover detail that low-quality scaling threw away
- reduce visible compression damage
- clean up ringing, blocking, and mosquito noise
- improve damaged or neglected archive footage
- make low-quality source material more usable for editing, research, restoration, and personal preservation
- turn “barely watchable” clips into footage that is genuinely useful again

This repository exists because that value should not belong only to closed tools, only to expensive workflows, or only to one GPU vendor.

## Why the AMD focus is deliberate

A lot of the AI video software landscape has been shaped around NVIDIA-first assumptions. Commercial products like Topaz Video AI can be powerful, but they are expensive for many hobbyists, archivists, tinkerers, and small creators, and the broader tooling ecosystem often aims its fastest path at CUDA, Tensor cores, and NVIDIA-specific stacks first.

The result is familiar: capable AMD hardware ends up pushed onto generic paths, partial support, slower fallbacks, or no serious support at all. AMD users do not consistently get the same polished experience NVIDIA users get, even when the underlying GPUs are more than capable of doing real work.

That gap keeps growing because industry habits keep reinforcing themselves. CUDA launched in 2007, which means it has had nearly twenty years of real-world adoption, documentation, production hardening, tutorials, examples, and mindshare; that long head start taught much of the industry to see GPU compute through an NVIDIA-shaped lens, while AMD's ROCm ecosystem developed with far less public visibility and far fewer end-user application examples.

## Where MiGraphX fits into that story

MiGraphX is AMD's graph compiler and inference runtime layer inside the ROCm stack. In plain English: it sits in the part of the stack that takes a model graph, lowers it into something AMD GPUs can execute efficiently, and gives applications a path to better inference performance than “just run something generic and hope for the best.”

MiGraphX is rarely seen in public end-user applications, so there are few worked examples of model preparation, compiled-artifact reuse, runtime validation, and shipping around it. AMD-VE is a public implementation of that: a video enhancer that treats MiGraphX as its primary backend. This README does not claim nothing similar exists privately; only that few public examples were available to follow.

For the longer argument, see [`docs/WHY_THIS_PROJECT_MATTERS.md`](docs/WHY_THIS_PROJECT_MATTERS.md).

## What is in the repo today

This repository currently contains:

- a native **C++20** application core
- a **CLI** frontend (`ave`)
- an optional **Qt GUI** frontend (`ave_gui`): the Studio window by default (media list, before/after viewer, timeline, export queue), with the original pipeline editor behind `--classic`
- a deterministic **pipeline planner** for stage ordering
- a **model manager** that downloads, prepares, compiles, validates, and reuses model artifacts
- a **MiGraphX-first** inference path
- a **ROCm/HIP ONNX Runtime** fallback path
- a **Vulkan Compute** fallback path
- an **NCNN Vulkan** fallback path
- an **FFmpeg-based** media pipeline and fallback filter path
- GPU video encoder options (VAAPI and AMF) alongside software encoders, and source-preparation passes (trim, deinterlace, stabilize) done through FFmpeg
- a packaging toolchain for **portable bundles** and **native Linux packages**

If you want the implementation-level version of that story, read [`docs/GOLD_STANDARD_FOR_IMPLEMENTATION.md`](docs/GOLD_STANDARD_FOR_IMPLEMENTATION.md). That document is the technical reality check. This README is the guided front door.

## How the app works at a high level

The short version of the runtime flow is:

1. the user picks stages in the CLI or GUI
2. `PipelinePlanner` puts those stages into a safe deterministic order
3. `VideoProcessor` resolves models, probes runtimes, and selects a backend
4. the backend pre-validates work through `runStage(...)`
5. real frame-by-frame processing happens during `processVideoFile(...)`
6. FFmpeg stays underneath the whole thing as the media spine for probing, frame flow, filters, and final encode

When `--backend auto` is used, the current backend order is:

1. **MiGraphX**
2. **ROCm/HIP (ONNX Runtime)**
3. **Vulkan Compute**
4. **NCNN Vulkan**
5. **FFmpeg fallback**

That order matters because this is not a single-engine toy app. It is a layered video pipeline with multiple real execution paths.

## Learn the repo without getting lost

If you want the educational tour instead of diving blind into C++ files, use these guides:

| Read this | What it helps you understand |
| --- | --- |
| [`docs/README.md`](docs/README.md) | the documentation set and which doc to read first |
| [`docs/WHY_THIS_PROJECT_MATTERS.md`](docs/WHY_THIS_PROJECT_MATTERS.md) | the sharp strategic argument for why this repo matters beyond the app itself |
| [`docs/GOLD_STANDARD_FOR_IMPLEMENTATION.md`](docs/GOLD_STANDARD_FOR_IMPLEMENTATION.md) | the current technical truth of the app |
| [`src/README.md`](src/README.md) | how the implementation is laid out |
| [`src/backends/README.md`](src/backends/README.md) | what each backend does and why it exists |
| [`src/gui/README.md`](src/gui/README.md) | how the Qt frontend is organized |
| [`include/ave/README.md`](include/ave/README.md) | what the public headers expose |
| [`tests/README.md`](tests/README.md) | how the test suite is organized |
| [`tools/README.md`](tools/README.md) | build, packaging, benchmark, and ROCm-stack helper scripts |
| [`packaging/README.md`](packaging/README.md) | distro package templates and packaging metadata |
| [`cmake/README.md`](cmake/README.md) | launcher, bundling, and install-time CMake helpers |
| [`benchmarks/README.md`](benchmarks/README.md) | benchmark assets, generated results, and history |

Recommended reading order if you are new:

1. this README
2. [`docs/WHY_THIS_PROJECT_MATTERS.md`](docs/WHY_THIS_PROJECT_MATTERS.md)
3. [`docs/GOLD_STANDARD_FOR_IMPLEMENTATION.md`](docs/GOLD_STANDARD_FOR_IMPLEMENTATION.md)
4. [`src/README.md`](src/README.md)
5. [`src/backends/README.md`](src/backends/README.md)
6. [`tools/README.md`](tools/README.md)

## Prerequisites

### To run packaged builds

You still need the host-side AMD GPU stack that cannot be bundled inside the app archive:

- Linux
- a supported AMD GPU
- working `amdgpu` / KFD device access
- Vulkan driver support on the host
- a functioning ROCm-capable environment for MiGraphX / HIP execution paths

Portable bundles and native packages can ship userspace dependencies, but they cannot ship your kernel driver stack.

### To build from source

The source build expects these core pieces:

- **CMake 3.21+**
- a **C++20 compiler**
- **pkg-config**
- FFmpeg development packages for:
  - `libavcodec`
  - `libavformat`
  - `libavutil`
  - `libavfilter`
  - `libswscale`
- **ROCm / HIP** headers if you want the AMD GPU paths
- **MiGraphX** if you want the primary backend
- **ONNX Runtime** with ROCm support if you want the ROCm/HIP fallback backend
- **Vulkan** loader/SDK support if you want Vulkan-based paths
- **NCNN** if you want the NCNN Vulkan backend
- **Qt 6 Widgets** if you want the GUI target
- **Python 3** for model-bundling and portable/package workflows

### Runtime notes

- release packages bundle app-private `ffmpeg` and `ffprobe`
- source builds still expect `ffmpeg` and `ffprobe` in `PATH`
- archive-backed model extraction expects `unzip` in `PATH`
- mixed iGPU+dGPU systems may need `HIP_VISIBLE_DEVICES` or `ROCR_VISIBLE_DEVICES`
- unsupported ROCm distributions are still best-effort even if the app itself builds there

## Build from source

Always configure with the major backends enabled:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DAVE_HAVE_CURL=ON \
  -DAVE_HAVE_MIGRAPHX=ON \
  -DAVE_HAVE_HIP=ON \
  -DAVE_HAVE_VULKAN=ON \
  -DAVE_HAVE_NCNN=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Do **not** use a bare `cmake -S . -B build` in this repository. The project is designed around explicit backend selection.

If you need to bundle a custom MiGraphX runtime/toolchain for packaging work, pass it explicitly with `-DAVE_BUNDLED_MIGRAPHX_PREFIX=/path/to/custom/migraphx`. Release-facing packaging should not depend on a hidden maintainer-local home-directory path.

## How to use the app

### Check what the machine can actually run

```bash
./build/ave --list-backends
```

### Preview a job without rendering it

```bash
./build/ave \
  --input input.mp4 \
  --output output.mp4 \
  --stage restore_compression \
  --stage upscale:model=clearreality-x4-fast \
  --dry-run
```

### Run a CLI job

```bash
./build/ave \
  --input input.mp4 \
  --output output.mp4 \
  --stage denoise \
  --stage upscale:model=openproteus-compact-x2
```

### Run the GUI

```bash
./build/ave_gui                 # Studio: media list, before/after viewer, timeline, export queue
./build/ave_gui clip.mp4        # Studio with a video already imported
./build/ave_gui --classic       # the original pipeline editor
```

### What to expect on first use

The first run of a MiGraphX-backed model may trigger model preparation or compilation. Compiled `.mxr` artifacts are cached and reused later when the runtime fingerprint still matches the current environment.

That first-run path can take minutes on the reference stack. The app now emits compile progress while `migraphx-driver` is working, but some preparation phases are still coarser than a perfect progress bar. Treat first-run preparation as deliberate setup work, not as a sign that later runs will always be that slow.

## ROCm and MiGraphX customization

This repository does more than just “use ROCm if it happens to be installed.” It also supports a customized, app-bundled MiGraphX toolchain flow for packaging and portable builds.

Important pieces of that story:

- release tooling expects any custom MiGraphX prefix to be passed explicitly through `AVE_BUNDLED_MIGRAPHX_PREFIX` or `-DAVE_BUNDLED_MIGRAPHX_PREFIX=...`
- packaging can bundle a custom MiGraphX runtime under the app tree
- compile-enabled portable bundles can ship `migraphx-driver` and its side libraries
- helper scripts can stage ABI-matched MiGraphX runtime overlays and compiler-side dependencies from the local package cache
- portable and packaged builds isolate the app runtime from unrelated host libraries as much as possible

The best detailed references for that part of the project are:

- [`docs/PACKAGING.md`](docs/PACKAGING.md)
- [`docs/migraphx_debugging_playbook.md`](docs/migraphx_debugging_playbook.md)
- [`tools/README.md`](tools/README.md)
- [`packaging/README.md`](packaging/README.md)
- [`cmake/README.md`](cmake/README.md)

Useful runtime tuning variables include:

- `AVE_MIGRAPHX_COMPILE_PROFILE=fast|balanced|exhaustive`
- `AVE_MIGRAPHX_PROBLEM_CACHE=/path/to/problem_cache.json`
- `AVE_MIGRAPHX_MIOPEN_FIND_MODE=FAST|DYNAMIC_HYBRID|NORMAL`
- `AVE_MIGRAPHX_MIOPEN_COMPILE_PARALLEL_LEVEL=<n>`
- `AVE_MIGRAPHX_VISIBLE_DEVICES=<gpu-list>`

The MiGraphX path compiles and runs models with speed-ups that are meant to leave the picture as it was. With half-precision (fp16) models the GPU's 8-bit conversion gives the same bytes as the CPU's except, in rare cases, one step of difference in very dark values (below 1/16 of full brightness). Each speed-up can be switched off to compare against the plain path (a model is recompiled when a compile-time switch changes):

- `AVE_MIGRAPHX_FUSE_ACTIVATIONS=0` — compile PReLU activations as the model has them instead of folding them into the convolutions
- `AVE_MIGRAPHX_RGB8_OUTPUT=0` — return float frames and convert to 8-bit on the CPU instead of on the GPU
- `AVE_MIGRAPHX_OFFLOAD_COPY=1` — let MiGraphX copy frames to and from the GPU instead of the app's own device buffers
- `AVE_MIGRAPHX_OVERLAP_FRAMES=0` — finish each frame before the next one starts on the GPU
- `AVE_DECODE_AHEAD=0` — decode each frame on the processing thread instead of on a thread of its own

`AVE_VAAPI_DEVICE=/dev/dri/renderD<n>` picks the render node for VAAPI encoders (default: the AMD GPU with the most video memory).

## Current project status

- `v0.1.0-beta.1` (2026-04-13) is the only published release. Studio, the GPU encoder options, dial models, Depth Anything 3 Small, and the MiGraphX speed switches below are on `main` and not in that beta; see [`CHANGELOG.md`](CHANGELOG.md)
- the primary verified stack is **Arch Linux + Ryzen 7 7800X3D + Radeon RX 7900 GRE**
- support tiers live in [`docs/SUPPORT_TIERS.md`](docs/SUPPORT_TIERS.md)
- the current release truth surface lives in [`docs/RELEASE_STATUS.md`](docs/RELEASE_STATUS.md)
- known limitations live in [`docs/LIMITATIONS.md`](docs/LIMITATIONS.md)
- validation scope and evidence rules live in [`docs/VALIDATION_AND_EVIDENCE.md`](docs/VALIDATION_AND_EVIDENCE.md)
- native package, AUR handoff, and portable bundle details live in [`docs/PACKAGING.md`](docs/PACKAGING.md)
- benchmark snapshots and reproduction notes live in [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md)

## More project docs

- [`docs/WHY_THIS_PROJECT_MATTERS.md`](docs/WHY_THIS_PROJECT_MATTERS.md)
- [`docs/FEATURE_PARITY_MATRIX.md`](docs/FEATURE_PARITY_MATRIX.md)
- [`docs/CUSTOM_MODEL_MANIFEST.md`](docs/CUSTOM_MODEL_MANIFEST.md)
- [`docs/RELEASING.md`](docs/RELEASING.md)
- [`CHANGELOG.md`](CHANGELOG.md)
- [`CITATION.cff`](CITATION.cff)
- [`SECURITY.md`](SECURITY.md)
- [`CONTRIBUTING.md`](CONTRIBUTING.md)

## License and security

- license: [`MIT`](LICENSE)
- security guidance: [`SECURITY.md`](SECURITY.md)

## Bottom line

AMD-VE aims to be a useful AMD-first AI video enhancer, and to keep its ROCm/MiGraphX integration visible enough to learn from. It is experimental beta software: verified on one reference system, with limits documented in [`docs/LIMITATIONS.md`](docs/LIMITATIONS.md).
