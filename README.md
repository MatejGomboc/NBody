# NBody

Linux-only 2D N-body gravitational simulation (no cap on the number of point masses; default 10000).
Physics runs as Vulkan compute shaders written in [Slang](https://shader-slang.org),
rendering goes through a `QRhiWidget` (Vulkan backend) that draws the same GPU buffer
the compute kernels write to, so positions never leave the GPU.

Built against **Qt 6.8.3**, **C++20**, **Vulkan**. Runs on any Vulkan device, including
the software rasterizer **lavapipe** (Mesa `llvmpipe`) — no GPU required.

## Requirements

- Linux, C++20 compiler, CMake >= 3.24
- Qt 6.8.3+ (Widgets, GuiPrivate): `qt6-base-dev` (Debian/Ubuntu)
- `slangc` (Slang compiler, also bundled in the Vulkan SDK >= 1.3.296)
- A Vulkan driver; for software rendering: `mesa-vulkan-drivers` (lavapipe)

```sh
sudo apt install qt6-base-dev mesa-vulkan-drivers   # plus slangc from the Vulkan SDK or a Slang release
```

## Build

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

`slangc` compiles `shaders/*.slang` to SPIR-V at build time; the `.spv` files are
copied next to the `NBody` binary into `shaders/`.

## Run

```sh
./build/NBody                                   # any Vulkan device
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json ./build/NBody   # force lavapipe
NBODY_VK_ICD=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json ./build/NBody       # same, via the app
QT_QPA_PLATFORM=offscreen VK_ICD_FILENAMES=... ./build/NBody                  # headless smoke run
```

Shaders are loaded from `<binary dir>/shaders`; override with `NBODY_SHADER_DIR`.

## Simulation

Leapfrog (kick-drift-kick) integration of Newtonian gravity, fused into 3 scalable
compute kernels per step: `gravity.slang` (accelerations), `positions.slang`
(half-kick + drift + walls), `kick.slang` (recomputed accelerations + second
half-kick, and per-workgroup partial potential energy). A single-workgroup projection
kernel (`conserve.slang`) then removes net momentum and rescales velocities so total
energy equals the initial energy every step; all reductions use compensated (Neumaier)
summation, so energy and momentum are conserved to machine noise (float32 on GPU:
drift 0 over 1000 steps at N=100/1000/5000 on lavapipe; double on CPU: ~6e-16).
Units: light years, years, solar masses. 100 ms render timer, reflective box at
+-10000 ly, speed clamp at 0.3 ly/yr, softening at the Sun's radius.
