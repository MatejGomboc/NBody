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
    // and falling from infinity to the centre of the halo
    const double vhalo = params.halo_gm > 0.0 ? std::sqrt(2.0 * params.halo_gm / params.halo_radius) : 0.0;
    const double scale = std::max({ vmax, vfall, vhalo, 1e-300 });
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
        if (params.halo_gm > 0.0)
            pe.add(-params.halo_gm / std::sqrt(pos[2 * i] * pos[2 * i] + pos[2 * i + 1] * pos[2 * i + 1] + params.halo_radius * params.halo_radius));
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

NBodyState makeGalaxy(uint32_t n, double scale_length, double toomre_q, const NBodyParams& params, uint32_t seed,
                      const std::vector<double>& extra_pos)
{
    const double rd = scale_length;
    const double rmax = 5.0 * rd;
    const double gm_disc = params.attraction * n;
    const double eps2 = params.softening * params.softening;
    const double a2 = params.halo_radius * params.halo_radius;
    std::mt19937_64 gen(seed);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    std::normal_distribution<double> normal(0.0, 1.0);

    // Positions: surface density proportional to exp(-R / rd), i.e. R ~ Gamma(2, rd), truncated.
    NBodyState s;
    s.pos.resize(2 * static_cast<size_t>(n));
    s.vel.assign(2 * static_cast<size_t>(n), 0.0);
    for (uint32_t i = 0; i < n; ++i) {
        double r;
        do
            r = -rd * std::log((1.0 - uni(gen)) * (1.0 - uni(gen)));
        while (r > rmax);
        const double phi = 2.0 * std::numbers::pi * uni(gen);
        s.pos[2 * i] = r * std::cos(phi);
        s.pos[2 * i + 1] = r * std::sin(phi);
    }

    // Circular speed from the actual softened forces of the sample plus the halo: v_c^2 = -R F.R / R.
    std::vector<double> vc2(n), radius(n);
    for (uint32_t i = 0; i < n; ++i) {
        const double x = s.pos[2 * i], y = s.pos[2 * i + 1];
        double fx = 0.0, fy = 0.0;
        for (uint32_t j = 0; j < n; ++j) {
            const double dx = x - s.pos[2 * j], dy = y - s.pos[2 * j + 1];
            const double r2 = dx * dx + dy * dy + eps2;
            const double w = params.attraction / (r2 * std::sqrt(r2));
            fx -= w * dx;
            fy -= w * dy;
        }
        for (size_t j = 0; j < extra_pos.size(); j += 2) {
            const double dx = x - extra_pos[j], dy = y - extra_pos[j + 1];
            const double r2 = dx * dx + dy * dy + eps2;
            const double w = params.attraction / (r2 * std::sqrt(r2));
            fx -= w * dx;
            fy -= w * dy;
        }
        const double h2 = x * x + y * y + a2;
        const double wh = params.halo_gm / (h2 * std::sqrt(h2));
        fx -= wh * x;
        fy -= wh * y;
        radius[i] = std::hypot(x, y);
        vc2[i] = std::max(0.0, -(fx * x + fy * y));
    }

    // Smooth profiles in equal-count radial bins: v_c^2, Omega^2, kappa^2, sigma_R^2.
    std::vector<uint32_t> order(n);
    for (uint32_t i = 0; i < n; ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return radius[a] < radius[b]; });
    const uint32_t bins = std::clamp(n / 64u, 8u, 64u);
    std::vector<double> rb(bins), v2b(bins), kap2(bins), sig2(bins);
    for (uint32_t b = 0; b < bins; ++b) {
        const uint32_t lo = b * n / bins, hi = (b + 1) * n / bins;
        double sr = 0.0, sv = 0.0;
        for (uint32_t k = lo; k < hi; ++k) {
            sr += radius[order[k]];
            sv += vc2[order[k]];
        }
        rb[b] = sr / (hi - lo);
        v2b[b] = sv / (hi - lo);
    }
    const double norm = 1.0 / (1.0 - 6.0 * std::exp(-5.0)); // the truncated disc still has mass gm_disc
    for (uint32_t b = 0; b < bins; ++b) {
        const uint32_t p = b == 0 ? 0 : b - 1, q = b + 1 == bins ? b : b + 1;
        const double om2 = v2b[b] / (rb[b] * rb[b]);
        const double om2p = v2b[p] / (rb[p] * rb[p]), om2q = v2b[q] / (rb[q] * rb[q]);
        const double dom2 = (om2q - om2p) / (rb[q] - rb[p]);
        kap2[b] = std::max(rb[b] * dom2 + 4.0 * om2, 0.25 * om2);
        const double gsigma = norm * gm_disc / (2.0 * std::numbers::pi * rd * rd) * std::exp(-rb[b] / rd);
        const double sigma_r = std::min(toomre_q * 3.36 * gsigma / std::sqrt(kap2[b]), std::sqrt(v2b[b]));
        sig2[b] = sigma_r * sigma_r;
    }
    auto interp = [&](const std::vector<double>& f, double r) {
        if (r <= rb.front())
            return f.front();
        if (r >= rb.back())
            return f.back();
        const size_t k = static_cast<size_t>(std::upper_bound(rb.begin(), rb.end(), r) - rb.begin());
        const double t = (r - rb[k - 1]) / (rb[k] - rb[k - 1]);
        return f[k - 1] + t * (f[k] - f[k - 1]);
    };

    // Velocities: epicyclic approximation with asymmetric drift,
    // <v_phi>^2 = v_c^2 + sigma_R^2 (1 - kappa^2 / (4 Omega^2) + d ln(Sigma sigma_R^2) / d ln R).
    double mvx = 0.0, mvy = 0.0, mx = 0.0, my = 0.0;
    for (uint32_t i = 0; i < n; ++i) {
        const double r = std::max(radius[i], 1e-6 * rd);
        const double v2 = interp(v2b, r), k2 = interp(kap2, r), s2 = interp(sig2, r);
        const double om2 = v2 / (r * r);
        const double h = 0.05 * r;
        const double dls2 = (std::log(std::max(interp(sig2, r + h), 1e-300)) - std::log(std::max(interp(sig2, std::max(r - h, 1e-9)), 1e-300))) / (std::log(r + h) - std::log(std::max(r - h, 1e-9)));
        const double drift = 1.0 - k2 / (4.0 * om2) - r / rd + dls2;
        const double vphi_mean = std::sqrt(std::max(v2 + s2 * drift, 0.0));
        const double sig_r = std::sqrt(s2);
        const double sig_phi = sig_r * std::sqrt(k2 / (4.0 * om2));
        const double vr = sig_r * normal(gen);
        const double vphi = vphi_mean + sig_phi * normal(gen);
        const double c = s.pos[2 * i] / r, sn = s.pos[2 * i + 1] / r;
        s.vel[2 * i] = vr * c - vphi * sn;
        s.vel[2 * i + 1] = vr * sn + vphi * c;
        mvx += s.vel[2 * i];
        mvy += s.vel[2 * i + 1];
        mx += s.pos[2 * i];
        my += s.pos[2 * i + 1];
    }
    for (uint32_t i = 0; i < n; ++i) {
        s.vel[2 * i] -= mvx / n;
        s.vel[2 * i + 1] -= mvy / n;
        s.pos[2 * i] -= mx / n;
        s.pos[2 * i + 1] -= my / n;
    }
    return s;
}
