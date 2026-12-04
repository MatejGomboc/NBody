#include <cmath>
#include "nbodyreference.h"

namespace {

// Neumaier compensated summation.
struct CompensatedSum {
    double sum = 0.0;
    double comp = 0.0;
    void add(double x)
    {
        const double t = sum + x;
        comp += std::fabs(sum) >= std::fabs(x) ? (sum - t) + x : (x - t) + sum;
        sum = t;
    }
    double value() const { return sum + comp; }
};

void clampSpeed(double& vx, double& vy, double max_vel)
{
    const double s = std::hypot(vx, vy);
    if (s > max_vel) {
        vx *= max_vel / s;
        vy *= max_vel / s;
    }
}

}

NBodyInvariants computeInvariants(const std::vector<float>& pos, const std::vector<float>& vel, float attraction, float radius)
{
    const size_t n = pos.size() / 2;
    CompensatedSum ke, pe, px, py;
    for (size_t i = 0; i < n; ++i) {
        const double vx = vel[2 * i];
        const double vy = vel[2 * i + 1];
        ke.add(0.5 * (vx * vx + vy * vy));
        px.add(vx);
        py.add(vy);
    }
    for (size_t i = 0; i < n; ++i) {
        const double xi = pos[2 * i];
        const double yi = pos[2 * i + 1];
        for (size_t j = i + 1; j < n; ++j) {
            const double dist = std::hypot(pos[2 * j] - xi, pos[2 * j + 1] - yi);
            if (dist > radius)
                pe.add(-static_cast<double>(attraction) / dist);
        }
    }
    return { ke.value(), pe.value(), px.value(), py.value() };
}

NBodyReference::NBodyReference(const NBodyParams& params, const std::vector<float>& pos, const std::vector<float>& vel, bool conserve) :
    m_params(params),
    m_conserve(conserve),
    m_n(static_cast<uint32_t>(pos.size() / 2)),
    m_pos(pos.begin(), pos.end()),
    m_vel(vel.begin(), vel.end()),
    m_acc(pos.size(), 0.0)
{
    const NBodyInvariants inv = computeInvariants(pos, vel, params.attraction, params.radius);
    m_target_energy = inv.energy();
    m_target_mean_x = inv.px / m_n;
    m_target_mean_y = inv.py / m_n;
    accelerations();
}

double NBodyReference::accelerations()
{
    const double attr = m_params.attraction;
    CompensatedSum pe;
    for (uint32_t i = 0; i < m_n; ++i) {
        double ax = 0.0;
        double ay = 0.0;
        for (uint32_t j = 0; j < m_n; ++j) {
            if (j == i)
                continue;
            const double dx = m_pos[2 * j] - m_pos[2 * i];
            const double dy = m_pos[2 * j + 1] - m_pos[2 * i + 1];
            const double dist = std::hypot(dx, dy);
            if (dist > m_params.radius) {
                const double f = attr / (dist * dist * dist);
                ax += f * dx;
                ay += f * dy;
                pe.add(-0.5 * attr / dist);
            }
        }
        m_acc[2 * i] = ax;
        m_acc[2 * i + 1] = ay;
    }
    return pe.value();
}

void NBodyReference::step()
{
    const double dt = m_params.time_step;
    const double max_pos = m_params.max_pos;
    for (uint32_t i = 0; i < m_n; ++i) {
        double& x = m_pos[2 * i];
        double& y = m_pos[2 * i + 1];
        double& vx = m_vel[2 * i];
        double& vy = m_vel[2 * i + 1];
        vx += 0.5 * dt * m_acc[2 * i];
        vy += 0.5 * dt * m_acc[2 * i + 1];
        clampSpeed(vx, vy, m_params.max_vel);
        x += dt * vx;
        y += dt * vy;
        if (x > max_pos) { x = max_pos; vx = -vx; }
        if (x < -max_pos) { x = -max_pos; vx = -vx; }
        if (y > max_pos) { y = max_pos; vy = -vy; }
        if (y < -max_pos) { y = -max_pos; vy = -vy; }
    }

    const double pe = accelerations();
    for (uint32_t i = 0; i < m_n; ++i) {
        m_vel[2 * i] += 0.5 * dt * m_acc[2 * i];
        m_vel[2 * i + 1] += 0.5 * dt * m_acc[2 * i + 1];
        clampSpeed(m_vel[2 * i], m_vel[2 * i + 1], m_params.max_vel);
    }

    if (!m_conserve)
        return;

    CompensatedSum sx, sy, k;
    for (uint32_t i = 0; i < m_n; ++i) {
        const double vx = m_vel[2 * i];
        const double vy = m_vel[2 * i + 1];
        sx.add(vx);
        sy.add(vy);
        k.add(0.5 * (vx * vx + vy * vy));
    }
    const double mx = sx.value() / m_n;
    const double my = sy.value() / m_n;
    const double ke_rel = k.value() - 0.5 * m_n * (mx * mx + my * my);
    const double target_ke_rel = m_target_energy - pe
        - 0.5 * m_n * (m_target_mean_x * m_target_mean_x + m_target_mean_y * m_target_mean_y);
    const double s = (ke_rel > 0.0 && target_ke_rel > 0.0) ? std::sqrt(target_ke_rel / ke_rel) : 1.0;
    for (uint32_t i = 0; i < m_n; ++i) {
        m_vel[2 * i] = m_target_mean_x + (m_vel[2 * i] - mx) * s;
        m_vel[2 * i + 1] = m_target_mean_y + (m_vel[2 * i + 1] - my) * s;
    }
}
