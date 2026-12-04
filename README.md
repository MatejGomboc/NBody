# NBody

A 2D gravitational N-body simulation as a **C++20 / Qt 6.8.3 LTS** desktop application.
The physics runs as **Vulkan** compute shaders written in **[Slang](https://shader-slang.org)**
and driven through Qt's `QRhi`. A `QRhiWidget` draws the stars straight from the GPU buffer
the kernels write. It targets **Debian 13** and runs on any Vulkan 1.2 device with 64-bit
float and integer support, including the CPU-only Mesa driver **lavapipe**.

The integrator conserves the invariants to the limits of double precision:

| quantity | conserved to | how |
|---|---|---|
| linear momentum | **exactly, bit for bit** | 128-bit fixed-point velocities; odd-symmetric rounding of every pair impulse, so all impulses of a step sum to exactly zero |
| energy | machine precision (\|ΔE/E\| ≈ 1e-16 over thousands of steps) | discrete-gradient (energy-conserving) implicit step, iterated to an exact fixed point |
| angular momentum | machine precision | the same scheme conserves it exactly in exact arithmetic |
| time reversibility | machine precision | the step is symmetric: reverse all velocities and it retraces its path |

## Physics and numerics

**Model.** N equal point masses with Plummer-softened Newtonian gravity in the plane,
V(r) = -G m / sqrt(r² + ε²), open boundaries (no walls and no speed clamp, both of which
would break conservation).

**Integrator.** The discrete-gradient method of Greenspan and LaBudde:

    v'_i = v_i + dt Σ_j F_ij,        x'_i = x_i + dt (v_i + v'_i) / 2,
    F_ij = -[V(r'_ij) - V(r_ij)] / (r'_ij - r_ij) · (d'_ij + d_ij) / (r'_ij + r_ij)

For the Plummer potential the pair term has the closed form
`F_ij = -G (d_ij + d'_ij) / ((s + s') s s')`, with `d = x_i - x_j` and `s = sqrt(|d|² + ε²)`.
It needs no division by `r' - r`, so it has no cancellation. At the solution of these implicit
equations the change in kinetic energy equals minus the change in potential energy
*identically*. The equations are solved by fixed-point iteration on the GPU. Each iteration
records whether any position moved by more than 2^-50 of its size (a few units in the last
place; rounding can otherwise leave it flipping between neighbouring doubles for ever).
Once none did, the remaining dispatches only copy. Typically that takes 5 iterations. The predictor
is `x + dt v + dt²/2 a`, using the previous step's mean acceleration.

**Exact momentum.** Velocities are stored as 128-bit two's-complement integers
(`v = k · 2^-q`, with q chosen from the problem's speed scale: 87 fraction bits below it and
40 bits of headroom). The pair impulse `f_ij` computed by point i is the exact negative of
`f_ji` computed by point j, because IEEE subtraction, multiplication and division are
odd-symmetric. Each impulse is rounded half-to-even to whole quanta, which is also
odd-symmetric. So the integer sum of all impulses in a step is exactly zero.

Summing 128-bit integers for every pair would be slow (4.2× the cost of a plain double sum).
Instead each impulse is split into a coarse part (a multiple of 2^46 quanta) and a fine part
(whole quanta), both rounded by `(f + C) - C`. Within a tile of 128 pairs, both parts sum
**exactly** in ordinary doubles, because the magnitudes are bounded. Only the tile totals go
into the 128-bit accumulator. This costs about 30% instead of 320%. A GPU flag reports the
(never yet observed) case of a single pair impulse above 2^92 quanta, beyond the range where
exactness is guaranteed.

The rounding constants come from the uniform buffer as two separately loaded copies: slangc
folds `(f + C) - C` to `f` when C is a literal. The momentum check catches any such
"optimisation".

**Precision on GPUs.** Everything runs in FP64 with 64-bit integers. On lavapipe that is
only about 2× slower than FP32. Consumer GPUs run FP64 at 1/16–1/64 of their FP32 rate,
which this design accepts in exchange for machine-precision results.

## Scaling

Direct summation is O(N²) per iteration. That cost is the price of machine-precision forces:
tree codes and fast multipole methods approximate the far field, and their errors (and broken
Newton's third law) are many orders of magnitude above the noise floor this code is built for.
The inner loop is tiled through workgroup shared memory. On lavapipe (4 CPU cores, AVX2) it
sustains about 1.1 × 10⁹ pair evaluations per second:

| N | ms per step (6 iterations) |
|---:|---:|
| 1 024 | 11 |
| 4 096 | 102 |
| 16 384 | 1 400 |

A discrete GPU is far faster. `NBody --check --bench 1024,4096,16384` measures any device.

## Requirements (Debian 13)

- CMake ≥ 3.24, Ninja, g++ (C++20)
- **Qt 6.8.3** (Debian 13 ships 6.8.2, so build qtbase from source as below)
- **slangc**, from the LunarG Vulkan SDK (≥ 1.3.296) or a Slang release
- A Vulkan driver; for software rendering: `mesa-vulkan-drivers` (lavapipe)

The application links no Vulkan library: Qt's `QVulkanInstance` loads `libvulkan.so.1` at
run time and resolves every entry point through `vkGetInstanceProcAddr`, the same thing a
loader such as Volk does.

### Qt 6.8.3 from source (qtbase only)

```sh
sudo apt install build-essential cmake ninja-build libvulkan-dev mesa-vulkan-drivers \
  libgl-dev libegl-dev libxkbcommon-dev libxkbcommon-x11-dev libfontconfig1-dev libfreetype-dev \
  libx11-dev libx11-xcb-dev libxext-dev libxfixes-dev libxi-dev libxrender-dev libxcb-cursor-dev \
  libxcb-glx0-dev libxcb-icccm4-dev libxcb-image0-dev libxcb-keysyms1-dev libxcb-randr0-dev \
  libxcb-render-util0-dev libxcb-shape0-dev libxcb-sync-dev libxcb-xfixes0-dev libxcb-xinerama0-dev \
  libxcb-xkb-dev libxcb-util-dev libdbus-1-dev libglib2.0-dev libpng-dev libjpeg-dev zlib1g-dev \
  libdouble-conversion-dev libpcre2-dev libicu-dev libssl-dev
curl -LO https://download.qt.io/archive/qt/6.8/6.8.3/submodules/qtbase-everywhere-src-6.8.3.tar.xz
tar xf qtbase-everywhere-src-6.8.3.tar.xz && mkdir qt-build && cd qt-build
../qtbase-everywhere-src-6.8.3/configure -prefix /opt/qt-6.8.3 -release -nomake tests -nomake examples \
  -opensource -confirm-license -feature-vulkan -xcb -no-feature-sql
cmake --build . --parallel && sudo cmake --install .
```

## Build

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/opt/qt-6.8.3
cmake --build build
```

`slangc` (found on `PATH`) compiles `shaders/*.slang` to SPIR-V at build time. The `.spv` files
land in `build/shaders/`, next to the binary. Override the location with `NBODY_SHADER_DIR`.

## Run

```sh
./build/NBody                                                    # any Vulkan device
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json ./build/NBody   # force lavapipe
```

The window shows a 4096-star open cluster: solar masses, 10 light-year radius, 0.05 ly
softening, 1000-year steps, starting sub-virial and slowly rotating. The mouse wheel zooms.
Constants are in `simconfig.h` (G·M☉ = 1.5608e-13 ly³/yr²).

## Checks

`NBody --check` runs the simulation headless and measures it. It still needs a platform
plugin with Vulkan support (Qt's `offscreen` plugin has none), so use `xvfb-run` without a
display:

```sh
xvfb-run -a ./build/NBody --check --points 1000 --steps 200 --time-reverse
xvfb-run -a ./build/NBody --check --points 512 --steps 2000 --leapfrog --csv run.csv
xvfb-run -a ./build/NBody --check --scenario merger --points 4096 --steps 4000 --snapshots snaps/
xvfb-run -a ./build/NBody --check --bench 1024,4096,16384
cd build && xvfb-run -a ctest --output-on-failure
```

Each measurement reports:
- the relative energy and angular-momentum error, both evaluated on the GPU in double with
  compensated sums
- the exact change of the 128-bit momentum, in quanta
- the solver's last change and the number of iterations it needed
- the deviation from a single-threaded CPU mirror of the integrator (up to 2048 points by
  default)

### Long runs: checkpoint and resume

```sh
xvfb-run -a ./build/NBody --check --points 4096 --steps 1000000 --report-every 1000 \
  --checkpoint run/state.ck --csv run/run.csv
```

`--checkpoint FILE` saves the exact state at every measurement: positions, the 128-bit
velocities, the predictor's acceleration and the starting invariants. The write is atomic
(a temporary file, then a rename). If FILE already exists, the run resumes from it and appends
to the CSV. `--steps` is then the total to reach, and errors stay relative to step 0. A resumed
run continues **bit for bit** as if it had never stopped.

`tools/longrun.sh` runs a simulation in timed segments that resume from the checkpoint.
With `commit` it also commits and pushes the run directory after each segment:

```sh
tools/longrun.sh runs/long 1800 4 commit -- --points 4096 --steps 1000000 --report-every 1000
```

`--leapfrog` adds a textbook double-precision leapfrog on the CPU for comparison.
`--time-reverse` integrates back to the start. The run passes when momentum is exact,
|ΔE/E| ≤ 1e-11, the GPU matches the CPU mirror to 1e-10, and no overflow occurred.

## Layout

| file | role |
|---|---|
| `shaders/common.slang` | parameters, 128-bit fixed point, exact-summation notes |
| `shaders/predict.slang`, `iterate.slang`, `commit.slang` | one implicit step |
| `shaders/diagnostics.slang` | kinetic and potential energy, angular momentum per point |
| `shaders/points_vert.slang`, `points_frag.slang` | point sprites, additive blending |
| `nbodysim2d.*` | QRhi compute pipelines and buffers |
| `nbodyreference.*`, `fixedpoint.h` | initial conditions, CPU mirror, leapfrog baseline, invariants |
| `rhiscenewidget.*`, `mainwindow.*`, `simconfig.h` | the GUI |
| `selfcheck.*` | `--check`, checkpoints |
| `tools/longrun.sh` | resumable long runs in segments |
