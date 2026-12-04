#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include "nbodyreference.h"

using namespace FixedPoint;

namespace {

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

}

NBodyState makeCluster(uint32_t n, double radius, double attraction, double virial_ratio, double rotation, uint32_t seed)
{
    NBodyState s;
    s.pos.resize(2 * static_cast<size_t>(n));
    s.vel.resize(2 * static_cast<size_t>(n));
    std::mt19937_64 gen(seed);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    std::normal_distribution<double> normal(0.0, 1.0);

    // Mean inverse distance of two points uniform in a disc of radius R: 16 / (3 pi R).
    const double pe = -0.5 * attraction * n * (n - 1.0) * 16.0 / (3.0 * std::numbers::pi * radius);
    const double sigma = std::sqrt(virial_ratio * std::fabs(pe) / n); // KE = n * sigma^2 in 2D
    const double mass_total = attraction * n;

    double mx = 0.0, my = 0.0, vx = 0.0, vy = 0.0;
    for (uint32_t i = 0; i < n; ++i) {
        const double r = radius * std::sqrt(uni(gen));
        const double phi = 2.0 * std::numbers::pi * uni(gen);
        const double x = r * std::cos(phi);
        const double y = r * std::sin(phi);
        // Circular speed inside a uniform disc, approximated by that of the enclosed mass.
        const double vc = std::sqrt(mass_total * (r * r) / (radius * radius) / std::max(r, 1e-3 * radius));
        s.pos[2 * i] = x;
        s.pos[2 * i + 1] = y;
        s.vel[2 * i] = sigma * normal(gen) - rotation * vc * std::sin(phi);
        s.vel[2 * i + 1] = sigma * normal(gen) + rotation * vc * std::cos(phi);
        mx += x;
        my += y;
        vx += s.vel[2 * i];
        vy += s.vel[2 * i + 1];
    }
    for (uint32_t i = 0; i < n; ++i) {
        s.pos[2 * i] -= mx / n;
        s.pos[2 * i + 1] -= my / n;
        s.vel[2 * i] -= vx / n;
        s.vel[2 * i + 1] -= vy / n;
    }
    return s;
}

double velocityQuantum(const NBodyState& state, const NBodyParams& params)
{
    double vmax = 0.0;
    for (size_t i = 0; i < state.vel.size(); i += 2)
        vmax = std::max(vmax, std::hypot(state.vel[i], state.vel[i + 1]));
    // Speed a point gains falling from rest onto all the others at the softening length.
    const double vfall = std::sqrt(2.0 * params.attraction * state.size() / params.softening);
    const double scale = std::max({ vmax, vfall, 1e-300 });
    return std::ldexp(1.0, static_cast<int>(std::ceil(std::log2(scale))) - 87);
}

std::vector<Vel128> toFixedPoint(const std::vector<double>& vel, double quantum)
{
    std::vector<Vel128> v(vel.size() / 2);
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = pack(fromDouble(vel[2 * i], 1.0 / quantum), fromDouble(vel[2 * i + 1], 1.0 / quantum));
    return v;
}

NBodyInvariants computeInvariants(const std::vector<double>& pos, const std::vector<Vel128>& vel, const NBodyParams& params, double quantum)
{
    const size_t n = vel.size();
    const double eps2 = params.softening * params.softening;
    CompensatedSum ke, pe, lz;
    NBodyInvariants inv;
    for (size_t i = 0; i < n; ++i) {
        const i128 ix = unpackX(vel[i]);
        const i128 iy = unpackY(vel[i]);
        inv.px += ix;
        inv.py += iy;
        const double vx = toDouble(ix, quantum);
        const double vy = toDouble(iy, quantum);
        ke.add(0.5 * (vx * vx + vy * vy));
        lz.add(pos[2 * i] * vy - pos[2 * i + 1] * vx);
        for (size_t j = i + 1; j < n; ++j) {
            const double dx = pos[2 * i] - pos[2 * j];
            const double dy = pos[2 * i + 1] - pos[2 * j + 1];
            pe.add(-params.attraction / std::sqrt(dx * dx + dy * dy + eps2));
        }
    }
    inv.kinetic = ke.value();
    inv.potential = pe.value();
    inv.angular = lz.value();
    return inv;
}

NBodyReference::NBodyReference(const NBodyParams& params, const NBodyState& state, double quantum) :
    m_params(params),
    m_quantum(quantum),
    m_n(state.size()),
    m_pos(state.pos),
    m_vel(toFixedPoint(state.vel, quantum)),
    m_acc(state.pos.size(), 0.0)
{
}

void NBodyReference::step()
{
    const double dt = m_params.time_step;
    const double eps2 = m_params.softening * m_params.softening;
    const double c = -m_params.attraction * dt / m_quantum;
    const size_t n = m_n;

    std::vector<double> guess(2 * n), next(2 * n);
    std::vector<Vel128> vnew(n);
    for (size_t i = 0; i < n; ++i)
        for (int k = 0; k < 2; ++k)
            guess[2 * i + k] = m_pos[2 * i + k] + dt * toDouble(k == 0 ? unpackX(m_vel[i]) : unpackY(m_vel[i]), m_quantum)
                + 0.5 * dt * dt * m_acc[2 * i + k];

    for (uint32_t it = 0; it < m_params.iterations; ++it) {
        for (size_t i = 0; i < n; ++i) {
            i128 ax = 0, ay = 0;
            for (size_t j = 0; j < n; ++j) {
                const double dx = m_pos[2 * i] - m_pos[2 * j];
                const double dy = m_pos[2 * i + 1] - m_pos[2 * j + 1];
                const double dnx = guess[2 * i] - guess[2 * j];
                const double dny = guess[2 * i + 1] - guess[2 * j + 1];
                const double s = std::sqrt(dx * dx + dy * dy + eps2);
                const double sn = std::sqrt(dnx * dnx + dny * dny + eps2);
                const double w = c / ((s + sn) * s * sn);
                // Each pair impulse rounded half-to-even to whole quanta, as the GPU's exact two-level sums do.
                ax += fromDouble(std::nearbyint(w * (dx + dnx)), 1.0);
                ay += fromDouble(std::nearbyint(w * (dy + dny)), 1.0);
            }
            const i128 vx = unpackX(m_vel[i]), vy = unpackY(m_vel[i]);
            vnew[i] = pack(vx + ax, vy + ay);
            next[2 * i] = m_pos[2 * i] + dt * (0.5 * toDouble(vx + vx + ax, m_quantum));
            next[2 * i + 1] = m_pos[2 * i + 1] + dt * (0.5 * toDouble(vy + vy + ay, m_quantum));
        }
        std::swap(guess, next);
    }
    for (size_t i = 0; i < n; ++i) {
        m_acc[2 * i] = toDouble(unpackX(vnew[i]) - unpackX(m_vel[i]), m_quantum) / dt;
        m_acc[2 * i + 1] = toDouble(unpackY(vnew[i]) - unpackY(m_vel[i]), m_quantum) / dt;
    }
    m_pos = guess;
    m_vel = vnew;
}

LeapfrogReference::LeapfrogReference(const NBodyParams& params, const NBodyState& state) :
    m_params(params),
    m_n(state.size()),
    m_pos(state.pos),
    m_vel(state.vel),
    m_acc(state.pos.size(), 0.0)
{
    accelerations();
}

void LeapfrogReference::accelerations()
{
    const double eps2 = m_params.softening * m_params.softening;
    for (uint32_t i = 0; i < m_n; ++i) {
        double ax = 0.0, ay = 0.0;
        for (uint32_t j = 0; j < m_n; ++j) {
            const double dx = m_pos[2 * j] - m_pos[2 * i];
            const double dy = m_pos[2 * j + 1] - m_pos[2 * i + 1];
            const double r2 = dx * dx + dy * dy + eps2;
            const double f = m_params.attraction / (r2 * std::sqrt(r2));
            ax += f * dx;
            ay += f * dy;
        }
        m_acc[2 * i] = ax;
        m_acc[2 * i + 1] = ay;
    }
}

void LeapfrogReference::step()
{
    const double dt = m_params.time_step;
    for (size_t k = 0; k < m_vel.size(); ++k) {
        m_vel[k] += 0.5 * dt * m_acc[k];
        m_pos[k] += dt * m_vel[k];
    }
    accelerations();
    for (size_t k = 0; k < m_vel.size(); ++k)
        m_vel[k] += 0.5 * dt * m_acc[k];
}

double LeapfrogReference::energy() const
{
    const double eps2 = m_params.softening * m_params.softening;
    CompensatedSum e;
    for (uint32_t i = 0; i < m_n; ++i) {
        e.add(0.5 * (m_vel[2 * i] * m_vel[2 * i] + m_vel[2 * i + 1] * m_vel[2 * i + 1]));
        for (uint32_t j = i + 1; j < m_n; ++j) {
            const double dx = m_pos[2 * i] - m_pos[2 * j];
            const double dy = m_pos[2 * i + 1] - m_pos[2 * j + 1];
            e.add(-m_params.attraction / std::sqrt(dx * dx + dy * dy + eps2));
        }
    }
    return e.value();
}

double LeapfrogReference::momentumMagnitude() const
{
    double px = 0.0, py = 0.0;
    for (uint32_t i = 0; i < m_n; ++i) {
        px += m_vel[2 * i];
        py += m_vel[2 * i + 1];
    }
    return std::hypot(px, py);
}
