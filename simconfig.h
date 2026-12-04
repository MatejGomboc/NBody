#ifndef SIMCONFIG_H
#define SIMCONFIG_H

#include <cstdint>

// The GUI's scenario: a 2D open star cluster of solar-mass stars.
// Units: light years, years, solar masses.
namespace SimConfig {

inline constexpr uint32_t NUM_POINTS = 4096;
// G * M_sun = 1.32712440018e20 m^3/s^2 = 1.5608e-13 ly^3/yr^2 (light year 9.4607e15 m, Julian year 3.15576e7 s).
inline constexpr double ATTRACTION = 1.5608e-13;
inline constexpr double CLUSTER_RADIUS = 10.0; // [ly]
inline constexpr double SOFTENING = 0.05; // Plummer softening, ~10000 AU [ly]
inline constexpr double TIME_STEP = 1000.0; // [years]; the crossing time is ~1e6 years
inline constexpr uint32_t ITERATIONS = 8; // maximum fixed-point iterations of the implicit step (the GPU stops early)
inline constexpr double VIRIAL_RATIO = 0.3; // kinetic / |potential| energy at the start (0.5 = equilibrium)
inline constexpr double ROTATION = 0.3; // solid-body rotation, fraction of the circular speed
inline constexpr uint32_t SEED = 1;
inline constexpr double VIEW_RADIUS = 25.0; // [ly], half the visible extent of the shorter window side
inline constexpr int RENDER_UPDATE_TIME_MS = 16;

}

#endif // SIMCONFIG_H
