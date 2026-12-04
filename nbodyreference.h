#ifndef NBODYREFERENCE_H
#define NBODYREFERENCE_H

#include <cstdint>
#include <vector>

struct NBodyParams {
    float attraction = 0.0f; // G * M per point mass
    float radius = 0.0f;     // pairs closer than this exert no force (cut-off)
    float time_step = 0.0f;
    float max_pos = 0.0f;    // reflective walls at +-max_pos
    float max_vel = 0.0f;    // speed clamp
};

struct NBodyInvariants {
    double kinetic = 0.0;
    double potential = 0.0;
    double px = 0.0;
    double py = 0.0;
    double energy() const { return kinetic + potential; }
};

// Double-precision CPU evaluation of the conserved quantities for interleaved (x, y) arrays.
// O(N^2) in the potential energy. Uses Neumaier-compensated sums.
NBodyInvariants computeInvariants(const std::vector<float>& pos, const std::vector<float>& vel, float attraction, float radius);

// Double-precision CPU mirror of the GPU integrator (positions -> kick -> optional conserve).
// Meant for checking the GPU results at small N.
class NBodyReference {
public:
    NBodyReference(const NBodyParams& params, const std::vector<float>& pos, const std::vector<float>& vel, bool conserve);
    void step();
    const std::vector<double>& positions() const { return m_pos; }
    const std::vector<double>& velocities() const { return m_vel; }

private:
    double accelerations(); // fills m_acc from m_pos, returns potential energy

    NBodyParams m_params;
    bool m_conserve;
    uint32_t m_n;
    std::vector<double> m_pos;
    std::vector<double> m_vel;
    std::vector<double> m_acc;
    double m_target_energy = 0.0;
    double m_target_mean_x = 0.0;
    double m_target_mean_y = 0.0;
};

#endif // NBODYREFERENCE_H
