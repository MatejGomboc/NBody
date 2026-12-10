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

## Numerical methods

### 1. Model

N equal point masses m = 1 move in the plane under Plummer-softened Newtonian gravity:

    V(r) = -G / sqrt(r² + ε²),        H = Σ_i |v_i|²/2 + Σ_{i<j} V(|x_i - x_j|)

ε (the softening length) removes the 1/r singularity, so close encounters stay finite. It acts
like a smooth mass distribution of radius ε. The domain is open: there are no walls, periodic
images or speed clamps, all of which would break conservation. The invariants are energy H,
linear momentum P = Σ v_i, and angular momentum L = Σ x_i × v_i.

### 2. Time integration: a discrete-gradient method

Ordinary integrators (leapfrog, Runge–Kutta) make an energy error every step. A symplectic
leapfrog keeps it bounded but not small: about 1e-5 to 1e-3 for typical steps. This code instead
uses the **discrete-gradient** method of Greenspan (1974) and LaBudde & Greenspan (1976). It
conserves energy *exactly in exact arithmetic*. One step from (x, v) to (x', v') solves

    x'_i = x_i + dt (v_i + v'_i) / 2
    v'_i = v_i + dt Σ_{j≠i} F_ij
    F_ij = -[V(r'_ij) - V(r_ij)] / (r'_ij - r_ij) · (d_ij + d'_ij) / (r_ij + r'_ij)

with d_ij = x_i - x_j and r_ij = |d_ij|. The force uses the *secant* of the potential between the
old and new separations instead of its derivative at one point. Summed over all pairs, that
makes the kinetic energy gained exactly equal to the potential energy lost:

    Σ_i (|v'_i|² - |v_i|²)/2 = Σ_i (x'_i - x_i) · Σ_j F_ij = -Σ_{i<j} [V(r'_ij) - V(r_ij)].

Further properties:
- F_ij = -F_ji, so linear momentum is conserved.
- F_ij is parallel to d_ij + d'_ij, so angular momentum is conserved.
- The step is symmetric under swapping (x, v) with (x', -v'), so it is time-reversible.
- It is second-order accurate, like leapfrog.

For the Plummer potential the secant has a closed form. With s = sqrt(r² + ε²),

    F_ij = -G (d_ij + d'_ij) / ((s + s') s s')

It contains no division by r' - r, so it has no catastrophic cancellation when r' ≈ r.
It also costs only one extra square root per pair compared with an ordinary force.

### 3. Solving the implicit step

The step is implicit (x' appears on both sides), so it is solved by **fixed-point iteration**,
entirely on the GPU:

1. **Predict.** `x'⁰ = x + dt v + dt²/2 a`. Here a = (v - v_prev)/dt is the previous step's
   mean acceleration, stored with the state. The first step uses a = 0.
2. **Iterate.** Given x'ᵏ, evaluate all pair forces, form v'ᵏ⁺¹ and then
   x'ᵏ⁺¹ = x + dt (v + v'ᵏ⁺¹)/2. Two position buffers ping-pong. Each iteration sets a GPU flag
   if any |x'ᵏ⁺¹ - x'ᵏ| > 2⁻⁵⁰ |x'ᵏ⁺¹|, which is a few units in the last place.
3. **Early exit.** Every iteration first reads the previous iteration's flag. If nothing moved,
   it only copies. The CPU records a fixed number K of dispatches (`--iterations`, default 8),
   so it never waits on the GPU, and the GPU stops working at convergence. Waiting for an
   *exact* repeat does not work: rounding can make x' flip between neighbouring doubles for ever.
4. **Commit.** Store v', x' and the mean acceleration.

The iteration is a contraction with a factor of about dt² G/ε³ per step (the tidal frequency
squared at the softening scale). Each iteration gains a fixed number of digits. For the default
problems it converges to double precision in 4–5 iterations:

| iterations | 1 | 2 | 3 | 4 | 5+ |
|---|---|---|---|---|---|
| worst \|ΔE/E\| (N = 512) | 2.5e-5 | 1.2e-8 | 9.6e-12 | 7.5e-15 | 2.1e-16 |

The energy identity holds only at the solution, so an unconverged step does show an energy
error. `--check` reports how many iterations were needed (`-1` if the limit was hit).

### 4. Force summation

Forces are summed directly: O(N²) pairs per iteration, with no tree or multipole
approximation. Approximate methods violate Newton's third law and carry errors far above
1e-16, which would defeat the point. Each workgroup of 128 threads loads a tile of 128 old and
new positions into shared memory, and every thread sums over the tile. All arithmetic is IEEE
double precision (FP64), with 64-bit integers for the momentum.

On lavapipe FP64 is only about 2× slower than FP32. Consumer GPUs run FP64 at 1/16–1/64 of
their FP32 rate, which this design accepts in exchange for machine-precision results.

### 5. Exact linear momentum: 128-bit fixed point

In floating point, Σ_ij F_ij is not exactly zero, because addition is not associative. Each
point sums its forces in a different order, so momentum would drift slowly at the rounding
level. To make momentum exact:

- **Velocities are integers.** Each velocity component is a 128-bit two's-complement integer k,
  with v = k·q. The quantum q = 2^(⌈log₂ v_max⌉ - 87) is chosen from the problem's speed scale,
  where v_max = max(largest initial speed, sqrt(2GN/ε)), the latter bounding the speed reachable
  by falling inwards. That leaves 87 fraction bits below the speed scale (more than a double's
  53) and 40 bits of headroom above it.
- **Impulses are rounded symmetrically.** Point i computes the impulse dt F_ij in units of q, and
  point j computes dt F_ji. IEEE subtraction, multiplication and division are odd-symmetric, so
  the two are exact negatives of each other. Each is rounded to a whole number of quanta with
  round-half-to-even, which is also odd-symmetric. The two integers therefore cancel exactly,
  and integer addition is associative, so **Σ_i Δk_i = 0 exactly, every step**.
- **Integers are summed cheaply.** Adding a 128-bit integer for every pair would cost about 4×.
  Instead each impulse f is split with two roundings, `h = (f + 1.5·2⁹⁸) - 1.5·2⁹⁸` (f rounded
  to a multiple of 2⁴⁶) and `l = ((f - h) + 1.5·2⁵²) - 1.5·2⁵²` (the rest, rounded to an
  integer). Both roundings are odd-symmetric. Within a tile of 128 pairs, the h-values
  (multiples of 2⁴⁶ below 2⁹²) and the l-values (integers below 2⁴⁵) both sum **exactly** in
  ordinary doubles, because their sums fit in 53 significant bits. Only the two tile totals are
  added to the 128-bit accumulator, so the exact path costs about 30% over a plain double sum.
  A GPU flag reports any single impulse at or above 2⁹², where this guarantee would end; none
  has been observed.
- **The constants come from the uniform buffer.** The constants 1.5·2⁹⁸ and 1.5·2⁵² are loaded
  from it as two separate copies. With literals, slangc folds `(f + C) - C` to `f`, which
  silently breaks exactness; `--check` catches this.

Positions stay in double: x' = x + dt (v + v')/2 converts the integer velocities to double first.

### 6. What limits the energy error

In exact arithmetic the scheme conserves energy exactly. In practice each step introduces errors
of order 1e-16 from four sources:
- rounding positions to doubles
- rounding impulses to quanta (2⁻⁸⁷ relative to the speed scale)
- stopping the iteration at 2⁻⁵⁰
- floating-point sums

These errors are unbiased, so they random-walk instead of drifting: |ΔE/E| stays at a few
1e-16 over thousands of steps. Textbook leapfrog with the same step size gives 1e-5 on the same
problems. Angular momentum behaves the same way. Momentum has no error at all.

Time reversal is exact in exact arithmetic too. In floating point the 1e-16 per-step errors
are amplified by the chaos of the N-body problem (Miller's instability: nearby trajectories
diverge exponentially). A run of 100 steps forward and back returns to within 3e-16; one of
2000 steps returns to within 2e-9, set by the Lyapunov time, not by the integrator.

### 7. Diagnostics and references

- **GPU diagnostics.** The kinetic energy, the potential energy (each pair counted half at each
  end) and Lz are evaluated per point on the GPU in double precision, then summed on the CPU
  with Neumaier compensated summation. Momentum is summed exactly in 128-bit integers.
- **CPU mirror.** A single-threaded CPU implementation of the same algorithm runs alongside,
  using `std::nearbyint` per pair. It checks the GPU to 1e-10 (they differ only in summation
  order).
- **Leapfrog baseline.** A textbook leapfrog (kick–drift–kick) in double precision serves as
  the baseline.

### 8. Checkpoints

The state after a step is exactly (x, k, a): double positions, integer velocities, and the
predictor's acceleration. A checkpoint stores these bits unchanged, together with the step
number and the starting invariants. A resumed run is therefore bit for bit identical to an
uninterrupted one.

### References

- D. Greenspan, *Discrete numerical methods in physics and engineering*, Academic Press (1974).
- R. A. LaBudde, D. Greenspan, "Energy and momentum conserving methods of arbitrary order for
  the numerical integration of equations of motion", *Numer. Math.* 25, 323–346 (1976).
- O. Gonzalez, "Time integration and discrete Hamiltonian systems", *J. Nonlinear Sci.* 6,
  449–467 (1996).
- R. H. Miller, "Irreversibility in small stellar dynamical systems", *ApJ* 140, 250 (1964).
- A. Neumaier, "Rundungsfehleranalyse einiger Verfahren zur Summation endlicher Summen",
  *ZAMM* 54, 39–51 (1974).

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

### Disc galaxies

```sh
xvfb-run -a ./build/NBody --check --scenario galaxy --points 8192 --steps 10000 --halo-mass 3 --toomre 1.0 --snapshots gal/
```

`--scenario galaxy` sets up a 2D stellar disc:
- **Disc:** exponential surface density, scale length `--scale-length` (default 0.3), truncated at 5 scale lengths. The disc mass sets the units: G·M_disc = 1.
- **Halo:** a fixed Plummer sphere of mass `--halo-mass` (in disc masses) and core radius `--halo-radius`, standing for the dark-matter halo.
- **Circular speeds:** measured from the sampled stars' own softened forces plus the halo.
- **Random motions:** the radial velocity dispersion follows from Toomre's stability parameter Q (`--toomre`, default 1.2), with the epicyclic azimuthal dispersion and asymmetric drift.

The halo enters the discrete-gradient step as one immovable extra point, so energy and angular momentum stay conserved to machine precision. Linear momentum is exchanged with the fixed halo, so it is no longer conserved, and `--check` says so. A light halo lets the disc form a bar within a few rotations, as in Hohl (1971). A heavy one stabilises the disc, as Ostriker and Peebles (1973) argued.

### Chaos: the largest Lyapunov exponent

```sh
xvfb-run -a ./build/NBody --check --lyapunov 1e-10 --points 512 --steps 4000 --csv lyap.csv
```

`--lyapunov D0` measures how fast nearby trajectories separate, using Benettin's method. A
shadow copy of the system starts D0 away in phase space (all 4N position and velocity
coordinates). Every `--report-every` steps (default 20) the separation d is measured,
ln(d/D0) is accumulated, and the shadow is pulled back to distance D0 along the same direction.
The exponent is λ = Σ ln(d/D0) / t. It is reported per time unit and per crossing time
t_cr = G M^{5/2} / (2|E|)^{3/2}, for the whole run and for its second half (after the
transient). The output also gives the Lyapunov time 1/λ and the predictability horizon
ln(10¹⁶)/λ, which is how long a rounding error of 1e-16 takes to grow to order one.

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
