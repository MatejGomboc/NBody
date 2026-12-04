#ifndef SIMCONFIG_H
#define SIMCONFIG_H

#include <cstdint>

// Simulation constants of the GUI. Units: light years, years, solar masses.
namespace SimConfig {

inline constexpr uint32_t NUM_POINTS = 10000;
inline constexpr float ATTRACTION = 1.5e-16f; // Newton's gravity constant * Sun's mass [light years^3 / sun mass / year^2]
inline constexpr float RADIUS = 7.0e-8f; // Sun's radius [light years]
inline constexpr float TIME_STEP = 100000.0f; // years
inline constexpr float MAX_VELOCITY = 0.3f; // light speed [light years / years]
inline constexpr float MAX_DISTANCE = 10000.0f; // [light years]
inline constexpr float MAX_START_VELOCITY = 0.0001f; // 100m/s [light years / years]
inline constexpr float MAX_START_DISTANCE = 5000.0f; // [light years]
inline constexpr int RENDER_UPDATE_TIME_MS = 100;

}

#endif // SIMCONFIG_H
