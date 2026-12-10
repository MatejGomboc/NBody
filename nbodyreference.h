#ifndef NBODYREFERENCE_H
#define NBODYREFERENCE_H

#include <cstdint>
#include <vector>
#include "fixedpoint.h"

// Parameters of the energy- and momentum-conserving integrator (all points have equal mass).
struct NBodyParams {
    double attraction = 0.0;  // G * mass of one point
    double softening = 0.0;   // Plummer softening length (> 0)
    double time_step = 0.0;
    uint32_t iterations = 8;  // maximum fixed-point iterations of the implicit step
    double halo_gm = 0.0;     // optional fixed Plummer halo at the origin: G * M (0 = none)
    double halo_radius = 1.0; // and its core radius
};

// Interleaved (x, y) positions and velocities, double precision.
struct NBodyState {
    std::vector<double> pos;
    std::vector<double> vel;
    uint32_t size() const { return static_cast<uint32_t>(pos.size() / 2); }
};

struct NBodyInvariants {
    double kinetic = 0.0;
    double potential = 0.0;
    double angular = 0.0; // z component of the angular momentum
    i128 px = 0;          // momentum in fixed-point units: exact
    i128 py = 0;
    double energy() const { return kinetic + potential; }
};

// A 2D star cluster: points uniform in a disc of the given radius, Gaussian velocities scaled so that
// kinetic energy = virial_ratio * |potential energy| (estimated analytically), zero mean velocity,
// plus a solid-body rotation with the given fraction of the circular speed.
NBodyState makeCluster(uint32_t n, double radius, double attraction, double virial_ratio, double rotation, uint32_t seed);

// A 2D disc galaxy: n stars in an exponential disc (scale length scale_length, G * M_disc = 1,
// truncated at 5 scale lengths) inside the fixed halo of params, on near-circular orbits with the
// radial velocity dispersion set by Toomre's stability parameter Q (1 = marginally stable).
// extra_pos: further points of the same mass (a live halo, for example) whose gravity the disc feels.
NBodyState makeGalaxy(uint32_t n, double scale_length, double toomre_q, const NBodyParams& params, uint32_t seed,
                      const std::vector<double>& extra_pos = {});

// The velocity represented by one unit of the 128-bit fixed point: a power of two leaving 87 fraction
// bits below the scale of the problem's speeds and 40 bits of headroom above it.
double velocityQuantum(const NBodyState& state, const NBodyParams& params);

// Conserved quantities in double precision with compensated sums (O(N^2), for checks).
NBodyInvariants computeInvariants(const std::vector<double>& pos, const std::vector<Vel128>& vel, const NBodyParams& params, double quantum);

// Double-precision, single-threaded CPU mirror of the GPU integrator, for checking it at small N.
class NBodyReference {
public:
    NBodyReference(const NBodyParams& params, const NBodyState& state, double quantum);
    void step();
    const std::vector<double>& positions() const { return m_pos; }
    const std::vector<Vel128>& velocities() const { return m_vel; }

private:
    NBodyParams m_params;
    double m_quantum;
    uint32_t m_n;
    std::vector<double> m_pos;
    std::vector<Vel128> m_vel;
    std::vector<double> m_acc;
};

std::vector<Vel128> toFixedPoint(const std::vector<double>& vel, double quantum);


// Textbook kick-drift-kick leapfrog (velocity Verlet) in double precision on the CPU, with the same
// softened potential: the usual baseline, symplectic but not energy-conserving at a fixed step.
class LeapfrogReference {
public:
    LeapfrogReference(const NBodyParams& params, const NBodyState& state);
    void step();
    double energy() const;
    double momentumMagnitude() const; // |sum v|, plain double sum
    const std::vector<double>& positions() const { return m_pos; }

private:
    void accelerations();

    NBodyParams m_params;
    uint32_t m_n;
    std::vector<double> m_pos;
    std::vector<double> m_vel;
    std::vector<double> m_acc;
};

#endif // NBODYREFERENCE_H
