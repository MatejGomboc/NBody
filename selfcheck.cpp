#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QFile>
#include <QSaveFile>
#include <QTextStream>
#include <QVersionNumber>
#include <QVulkanInstance>
#include <rhi/qrhi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <random>
#include <numbers>
#include "nbodysim2d.h"
#include "selfcheck.h"
#include "simconfig.h"

using namespace FixedPoint;

namespace {

struct Scenario {
    NBodyParams params;
    NBodyState state;
};

// "cluster": dimensionless units, G * M_total = 1, radius 1, crossing time ~1.
Scenario clusterScenario(uint32_t n, uint32_t seed, double dt, uint32_t iterations, double softening, double virial, double rotation)
{
    const double g = 1.0 / n;
    return { { g, softening, dt > 0.0 ? dt : 1e-3, iterations }, makeCluster(n, 1.0, g, virial, rotation, seed) };
}

// "merger": two such clusters of n/2 points each, 4 radii apart, falling towards each other on an
// off-centre orbit (total mass 1).
Scenario mergerScenario(uint32_t n, uint32_t seed, double dt, uint32_t iterations, double softening, double virial, double rotation)
{
    const double g = 1.0 / n;
    const uint32_t half = n / 2;
    const NBodyState a = makeCluster(half, 0.5, g, virial, rotation, seed);
    const NBodyState b = makeCluster(n - half, 0.5, g, virial, -rotation, seed + 1000003u);
    NBodyState s;
    auto append = [&](const NBodyState& c, double ox, double oy, double vx, double vy) {
        for (uint32_t i = 0; i < c.size(); ++i) {
            s.pos.push_back(c.pos[2 * i] + ox);
            s.pos.push_back(c.pos[2 * i + 1] + oy);
            s.vel.push_back(c.vel[2 * i] + vx);
            s.vel.push_back(c.vel[2 * i + 1] + vy);
        }
    };
    append(a, -1.0, -0.3, 0.25, 0.0);
    append(b, 1.0, 0.3, -0.25, 0.0);
    return { { g, softening, dt > 0.0 ? dt : 1e-3, iterations }, s };
}

// "galaxy": an exponential stellar disc (G * M_disc = 1, scale length rd) in a fixed Plummer halo.
Scenario galaxyScenario(uint32_t n, uint32_t seed, double dt, uint32_t iterations, double softening, double halo_mass, double halo_radius,
                        double toomre_q, double rd)
{
    NBodyParams p{ 1.0 / n, softening, dt > 0.0 ? dt : 4e-3, iterations };
    p.halo_gm = halo_mass;
    p.halo_radius = halo_radius;
    return { p, makeGalaxy(n, rd, toomre_q, p, seed) };
}

// "galaxies": a cluster of k disc galaxies. Each is an exponential disc (G * M_disc = 1) inside its own
// live halo of as many particles (a hot uniform disc of radius 2.5), set spinning either way and placed at
// random in a fixed Plummer cluster halo on bound orbits at 30-80% of the local circular speed.
Scenario galaxiesScenario(uint32_t n, uint32_t k, uint32_t seed, double dt, uint32_t iterations, double softening, double cluster_mass,
                          double cluster_radius, double toomre_q)
{
    const uint32_t per = n / k, nd = per / 2, nh = per - nd;
    NBodyParams p{ 1.0 / nd, softening, dt > 0.0 ? dt : 4e-3, iterations };
    std::mt19937_64 gen(seed);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    std::vector<double> centres;
    while (centres.size() < 2 * k) {
        const double r = 0.85 * cluster_radius * std::sqrt(uni(gen)), phi = 2.0 * std::numbers::pi * uni(gen);
        const double x = r * std::cos(phi), y = r * std::sin(phi);
        bool ok = true;
        for (size_t c = 0; c < centres.size(); c += 2)
            ok = ok && std::hypot(x - centres[c], y - centres[c + 1]) > 5.0;
        if (ok) {
            centres.push_back(x);
            centres.push_back(y);
        }
    }
    const double gm_gal = 2.0, gm_all = gm_gal * k; // disc + halo of each galaxy
    NBodyState s;
    double mvx = 0.0, mvy = 0.0;
    for (uint32_t g = 0; g < k; ++g) {
        const NBodyState halo = makeCluster(nh, 2.5, p.attraction, 0.5, 0.0, seed * 7919u + g);
        NBodyParams pd = p;
        pd.halo_gm = 0.0;
        const NBodyState disc = makeGalaxy(nd, 0.3, toomre_q, pd, seed * 104729u + g, halo.pos);
        const double cx = centres[2 * g], cy = centres[2 * g + 1], r = std::hypot(cx, cy);
        const double vc2 = cluster_mass * r * r / std::pow(r * r + cluster_radius * cluster_radius, 1.5)
            + gm_all * r * r / std::pow(r * r + 0.25 * cluster_radius * cluster_radius, 1.5);
        const double speed = (0.3 + 0.5 * uni(gen)) * std::sqrt(vc2), dir = 2.0 * std::numbers::pi * uni(gen);
        const double bvx = speed * std::cos(dir), bvy = speed * std::sin(dir);
        const double tilt = 2.0 * std::numbers::pi * uni(gen), ct = std::cos(tilt), st = std::sin(tilt);
        const double spin = g % 2 == 0 ? 1.0 : -1.0; // mirror every other galaxy: it turns the other way
        for (const NBodyState* part : { &disc, &halo })
            for (uint32_t i = 0; i < part->size(); ++i) {
                const double x = part->pos[2 * i], y = spin * part->pos[2 * i + 1];
                const double vx = part->vel[2 * i], vy = spin * part->vel[2 * i + 1];
                s.pos.push_back(cx + ct * x - st * y);
                s.pos.push_back(cy + st * x + ct * y);
                s.vel.push_back(bvx + ct * vx - st * vy);
                s.vel.push_back(bvy + st * vx + ct * vy);
                mvx += s.vel[s.vel.size() - 2];
                mvy += s.vel.back();
            }
    }
    for (size_t i = 0; i < s.vel.size(); i += 2) {
        s.vel[i] -= mvx / s.size();
        s.vel[i + 1] -= mvy / s.size();
    }
    p.halo_gm = cluster_mass;
    p.halo_radius = cluster_radius;
    return { p, s };
}

// "app": the GUI's star cluster in light years, years and solar masses.
Scenario appScenario(uint32_t n, uint32_t seed, double dt, uint32_t iterations)
{
    using namespace SimConfig;
    return { { ATTRACTION, SOFTENING, dt > 0.0 ? dt : TIME_STEP, iterations },
        makeCluster(n, CLUSTER_RADIUS, ATTRACTION, VIRIAL_RATIO, ROTATION, seed) };
}

template <typename T>
bool readBack(QRhi* rhi, QRhiBuffer* buf, std::vector<T>& out, size_t count)
{
    QRhiCommandBuffer* cb = nullptr;
    if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
        return false;
    QRhiReadbackResult r;
    QRhiResourceUpdateBatch* rub = rhi->nextResourceUpdateBatch();
    const quint32 size = static_cast<quint32>(count * sizeof(T));
    rub->readBackBuffer(buf, 0, size, &r);
    cb->resourceUpdate(rub);
    if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess || r.data.size() != static_cast<qsizetype>(size))
        return false;
    out.resize(count);
    std::memcpy(out.data(), r.data.constData(), size);
    return true;
}

struct GpuInvariants {
    double kinetic = 0.0, potential = 0.0, angular = 0.0;
    i128 px = 0, py = 0;
    double energy() const { return kinetic + potential; }
};

struct Neumaier {
    double s = 0.0, c = 0.0;
    void add(double x)
    {
        const double t = s + x;
        c += std::fabs(s) >= std::fabs(x) ? (s - t) + x : (x - t) + s;
        s = t;
    }
    double value() const { return s + c; }
};

// Energy and angular momentum from the GPU diagnostics pass (double, compensated); momentum exact,
// summed in 128-bit integers from the fixed-point velocities.
bool measure(QRhi* rhi, NBodySim2D& sim, GpuInvariants& inv, std::vector<Vel128>* vel_out = nullptr)
{
    QRhiCommandBuffer* cb = nullptr;
    if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
        return false;
    sim.diagnostics(cb);
    rhi->endOffscreenFrame();
    const size_t n = sim.numPoints();
    std::vector<double> diag;
    std::vector<Vel128> vel;
    if (!readBack(rhi, sim.diagnosticsBuffer(), diag, 4 * n) || !readBack(rhi, sim.velocityBuffer(), vel, n))
        return false;
    Neumaier ke, pe, lz;
    inv = {};
    for (size_t i = 0; i < n; ++i) {
        ke.add(diag[4 * i]);
        pe.add(diag[4 * i + 1]);
        lz.add(diag[4 * i + 2]);
        inv.px += unpackX(vel[i]);
        inv.py += unpackY(vel[i]);
    }
    inv.kinetic = ke.value();
    inv.potential = pe.value();
    inv.angular = lz.value();
    if (vel_out)
        *vel_out = std::move(vel);
    return true;
}

bool runSteps(QRhi* rhi, NBodySim2D& sim, uint32_t count, double& ms_per_step)
{
    QElapsedTimer timer;
    timer.start();
    // Keep each command buffer to a bounded amount of work.
    const uint64_t pairs = static_cast<uint64_t>(sim.numPoints()) * sim.numPoints() * sim.params().iterations;
    const uint32_t per_frame = static_cast<uint32_t>(std::clamp<uint64_t>(2'000'000'000ull / std::max<uint64_t>(pairs, 1), 1, 64));
    for (uint32_t done = 0; done < count;) {
        QRhiCommandBuffer* cb = nullptr;
        if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
            return false;
        const uint32_t batch = std::min(per_frame, count - done);
        for (uint32_t s = 0; s < batch; ++s)
            sim.step(cb);
        if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess)
            return false;
        done += batch;
    }
    ms_per_step = static_cast<double>(timer.nsecsElapsed()) * 1e-6 / std::max(count, 1u);
    return true;
}

// Iterations the last step needed: the first one that moved nothing, or all of them (not converged: -1).
int iterationsUsed(QRhi* rhi, NBodySim2D& sim)
{
    std::vector<uint32_t> flags;
    if (!readBack(rhi, sim.flagsBuffer(), flags, NBodySim2D::NUM_FLAGS))
        return -2;
    if (flags[NBodySim2D::OVERFLOW_FLAG] != 0)
        return -3;
    for (uint32_t k = 0; k < sim.params().iterations; ++k)
        if (flags[k] == 0)
            return static_cast<int>(k) + 1;
    return -1;
}

double maxResidual(QRhi* rhi, NBodySim2D& sim)
{
    std::vector<double> r;
    if (!readBack(rhi, sim.residualBuffer(), r, sim.numPoints()))
        return NAN;
    return *std::max_element(r.begin(), r.end());
}

QString i128String(i128 v)
{
    if (v == 0)
        return QStringLiteral("0");
    const bool neg = v < 0;
    unsigned __int128 m = neg ? static_cast<unsigned __int128>(-v) : static_cast<unsigned __int128>(v);
    QString s;
    while (m) {
        s.prepend(QChar(u'0' + static_cast<int>(m % 10)));
        m /= 10;
    }
    return neg ? QLatin1Char('-') + s : s;
}

// A checkpoint holds the exact state after a step: the predictor needs positions, the 128-bit
// velocities and the previous step's mean acceleration, so a resumed run continues bit for bit as
// if it had never stopped. It also keeps the starting invariants, so errors stay relative to t = 0.
struct CheckpointHeader {
    char magic[8] = { 'N', 'B', 'O', 'D', 'Y', 'C', 'K', '2' };
    uint32_t n = 0;
    uint32_t iterations = 0;
    uint64_t step = 0;
    double attraction = 0.0, softening = 0.0, time_step = 0.0, quantum = 0.0;
    double kinetic0 = 0.0, potential0 = 0.0, angular0 = 0.0;
    uint64_t px0[2] = {}, py0[2] = {}; // lo, hi
    double worst_energy = 0.0;
    double halo_gm = 0.0, halo_radius = 1.0;
    uint32_t momentum_exact = 1, overflow = 0;
    char scenario[16] = {};
};
static_assert(std::is_trivially_copyable_v<CheckpointHeader>);

struct Checkpoint {
    CheckpointHeader h;
    std::vector<double> pos, acc;
    std::vector<Vel128> vel;
};

bool saveCheckpoint(const QString& path, const Checkpoint& c)
{
    QSaveFile f(path); // writes a temporary file and renames it on commit: never a half-written checkpoint
    if (!f.open(QIODevice::WriteOnly))
        return false;
    auto put = [&](const void* p, size_t size) { return f.write(static_cast<const char*>(p), static_cast<qint64>(size)) == static_cast<qint64>(size); };
    if (!put(&c.h, sizeof(c.h)) || !put(c.pos.data(), c.pos.size() * sizeof(double)) || !put(c.vel.data(), c.vel.size() * sizeof(Vel128))
        || !put(c.acc.data(), c.acc.size() * sizeof(double)))
        return false;
    return f.commit();
}

bool loadCheckpoint(const QString& path, Checkpoint& c)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    auto get = [&](void* p, size_t size) { return f.read(static_cast<char*>(p), static_cast<qint64>(size)) == static_cast<qint64>(size); };
    const CheckpointHeader expected;
    if (!get(&c.h, sizeof(c.h)) || std::memcmp(c.h.magic, expected.magic, sizeof(expected.magic)) != 0 || c.h.n < 2)
        return false;
    const size_t n = c.h.n;
    if (static_cast<size_t>(f.size()) != sizeof(c.h) + n * (4 * sizeof(double) + sizeof(Vel128)))
        return false;
    c.pos.resize(2 * n);
    c.vel.resize(n);
    c.acc.resize(2 * n);
    return get(c.pos.data(), c.pos.size() * sizeof(double)) && get(c.vel.data(), c.vel.size() * sizeof(Vel128))
        && get(c.acc.data(), c.acc.size() * sizeof(double));
}

i128 fromWords(const uint64_t w[2])
{
    return make(w[0], w[1]);
}

void toWords(i128 v, uint64_t w[2])
{
    w[0] = lo(v);
    w[1] = hi(v);
}

bool initSimExact(QRhi& rhi, NBodySim2D& sim, const NBodyParams& params, double quantum, const std::vector<double>& pos,
                  const std::vector<Vel128>& vel, const std::vector<double>& acc)
{
    QRhiCommandBuffer* cb = nullptr;
    QString error;
    if (rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
        return false;
    const bool ok = sim.initExact(&rhi, cb, params, quantum, pos, vel, acc, error);
    rhi.endOffscreenFrame();
    if (!ok)
        std::fprintf(stderr, "%s\n", qPrintable(error));
    return ok;
}

// Largest Lyapunov exponent by Benettin's method: a shadow copy starts D0 away in phase space
// (positions and velocities, Euclidean norm over all 4N coordinates, in the scenario's units). Every
// `every` steps the separation d is measured, ln(d / D0) accumulated, and the shadow pulled back to
// distance D0 along the same direction, so the pair stays in the linear regime. lambda = sum / t.
int runLyapunov(QRhi& rhi, const Scenario& sc, double d0, uint32_t every, uint32_t steps, uint32_t seed, const QString& csv_path)
{
    const uint32_t n = sc.state.size();
    const size_t n2 = 2 * static_cast<size_t>(n);
    NBodySim2D a, b;
    const double quantum = velocityQuantum(sc.state, sc.params);
    const std::vector<double> zeros(n2, 0.0);
    if (!initSimExact(rhi, a, sc.params, quantum, sc.state.pos, toFixedPoint(sc.state.vel, quantum), zeros))
        return 2;

    std::mt19937_64 gen(seed * 0x9E3779B97F4A7C15ull + 1);
    std::normal_distribution<double> normal(0.0, 1.0);
    std::vector<double> dir(2 * n2);
    double norm = 0.0;
    for (double& x : dir) {
        x = normal(gen);
        norm += x * x;
    }
    std::vector<double> pos_b(n2), vel_b(n2);
    for (size_t i = 0; i < n2; ++i) {
        pos_b[i] = sc.state.pos[i] + d0 * dir[i] / std::sqrt(norm);
        vel_b[i] = sc.state.vel[i] + d0 * dir[n2 + i] / std::sqrt(norm);
    }
    if (!initSimExact(rhi, b, sc.params, quantum, pos_b, toFixedPoint(vel_b, quantum), zeros))
        return 2;

    GpuInvariants inv0;
    if (!measure(&rhi, a, inv0))
        return 2;
    // Henon's crossing time, with unit point masses: M = N, G = attraction.
    const double mass = static_cast<double>(n);
    const double t_cross = sc.params.attraction * std::pow(mass, 2.5) / std::pow(2.0 * std::fabs(inv0.energy()), 1.5);
    const double dt = sc.params.time_step;
    std::printf("lyapunov   N=%u, dt=%g, softening=%g, D0=%g, renormalised every %u steps, crossing time t_cr=%.4g\n", n, dt,
        sc.params.softening, d0, every, t_cross);

    std::unique_ptr<QFile> csv_file;
    std::unique_ptr<QTextStream> csv;
    if (!csv_path.isEmpty()) {
        csv_file = std::make_unique<QFile>(csv_path);
        if (!csv_file->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
            return 2;
        csv = std::make_unique<QTextStream>(csv_file.get());
        csv->setRealNumberPrecision(10);
        *csv << "step,time,t_over_tcross,log_growth,lambda,lambda_tcross,lambda_tcross_late\n";
    }
    std::printf("\n%8s %10s %9s %12s %12s %14s\n", "step", "t", "t/t_cr", "ln(d/D0)", "lambda", "lambda*t_cr");

    double sum = 0.0, sum_late = 0.0;
    uint32_t done = 0, late_start = steps / 2;
    const uint32_t print_every = std::max(every, steps / 40 / every * every);
    while (done < steps) {
        const uint32_t k = std::min(every, steps - done);
        double ms = 0.0;
        if (!runSteps(&rhi, a, k, ms) || !runSteps(&rhi, b, k, ms))
            return 2;
        done += k;
        std::vector<double> pa, pb;
        std::vector<Vel128> va, vb;
        if (!readBack(&rhi, a.positionBuffer(), pa, n2) || !readBack(&rhi, b.positionBuffer(), pb, n2) || !readBack(&rhi, a.velocityBuffer(), va, n)
            || !readBack(&rhi, b.velocityBuffer(), vb, n))
            return 2;
        double d2 = 0.0;
        for (size_t i = 0; i < n2; ++i)
            d2 += (pb[i] - pa[i]) * (pb[i] - pa[i]);
        for (size_t i = 0; i < n; ++i) {
            const double dx = toDouble(unpackX(vb[i]) - unpackX(va[i]), quantum);
            const double dy = toDouble(unpackY(vb[i]) - unpackY(va[i]), quantum);
            d2 += dx * dx + dy * dy;
        }
        const double d = std::sqrt(d2);
        const double growth = std::log(d / d0);
        sum += growth;
        if (done > late_start)
            sum_late += growth;
        const double t = done * dt;
        const double lambda = sum / t;
        const double lambda_late = done > late_start ? sum_late / ((done - late_start) * dt) : NAN;
        if (done % print_every == 0 || done == steps) {
            std::printf("%8u %10.4f %9.3f %12.4f %12.5g %14.5g\n", done, t, t / t_cross, growth, lambda, lambda * t_cross);
            std::fflush(stdout);
        }
        if (csv)
            *csv << done << ',' << t << ',' << t / t_cross << ',' << growth << ',' << lambda << ',' << lambda * t_cross << ','
                 << lambda_late * t_cross << '\n';

        // Pull the shadow back to distance D0 along the current separation.
        const double f = d0 / d;
        for (size_t i = 0; i < n2; ++i)
            pb[i] = pa[i] + (pb[i] - pa[i]) * f;
        for (size_t i = 0; i < n; ++i) {
            const i128 dx = fromDouble(toDouble(unpackX(vb[i]) - unpackX(va[i]), 1.0) * f, 1.0);
            const i128 dy = fromDouble(toDouble(unpackY(vb[i]) - unpackY(va[i]), 1.0) * f, 1.0);
            vb[i] = pack(unpackX(va[i]) + dx, unpackY(va[i]) + dy);
        }
        QRhiCommandBuffer* cb = nullptr;
        if (rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
            return 2;
        QRhiResourceUpdateBatch* rub = rhi.nextResourceUpdateBatch();
        rub->uploadStaticBuffer(b.positionBuffer(), pb.data());
        rub->uploadStaticBuffer(b.velocityBuffer(), vb.data());
        cb->resourceUpdate(rub);
        rhi.endOffscreenFrame();
    }
    const double t = steps * dt;
    const double lambda = sum / t;
    const double lambda_late = sum_late / ((steps - late_start) * dt);
    std::printf("\nlambda     %.5g per time unit = %.4g per crossing time (whole run)\n", lambda, lambda * t_cross);
    std::printf("           %.5g per time unit = %.4g per crossing time (second half)\n", lambda_late, lambda_late * t_cross);
    std::printf("lyapunov time 1/lambda = %.4g = %.4g crossing times\n", 1.0 / lambda_late, 1.0 / (lambda_late * t_cross));
    std::printf("horizon   an error of 1e-16 grows to O(1) after ln(1e16)/lambda = %.4g = %.4g crossing times\n",
        std::log(1e16) / lambda_late, std::log(1e16) / (lambda_late * t_cross));
    return 0;
}

} // namespace

int runSelfCheck(const QStringList& arguments)
{
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Headless measurement of the Vulkan N-body simulation (run under xvfb-run without a display)."));
    parser.addHelpOption();
    parser.addOptions({
        { QStringLiteral("check"), QStringLiteral("Run this check instead of the GUI.") },
        { QStringLiteral("scenario"), QStringLiteral("cluster (dimensionless, G M = 1, R = 1; default), merger (two clusters), galaxy (stellar disc in a fixed halo), galaxies (a cluster of galaxies) or app (the GUI's star cluster)."), QStringLiteral("name"), QStringLiteral("cluster") },
        { QStringLiteral("points"), QStringLiteral("Number of point masses (default 1024)."), QStringLiteral("n"), QStringLiteral("1024") },
        { QStringLiteral("steps"), QStringLiteral("Number of steps (default 200)."), QStringLiteral("n"), QStringLiteral("200") },
        { QStringLiteral("reports"), QStringLiteral("Number of measurements during the run (default 10)."), QStringLiteral("n"), QStringLiteral("10") },
        { QStringLiteral("iterations"), QStringLiteral("Maximum fixed-point iterations per step; the GPU stops early at an exact fixed point (default 8)."), QStringLiteral("n"), QStringLiteral("8") },
        { QStringLiteral("dt"), QStringLiteral("Time step (default: the scenario's)."), QStringLiteral("t"), QStringLiteral("0") },
        { QStringLiteral("virial"), QStringLiteral("cluster/merger: initial kinetic / |potential| energy (default 0.3)."), QStringLiteral("q"), QStringLiteral("0.3") },
        { QStringLiteral("rotation"), QStringLiteral("cluster/merger: rotation, fraction of the circular speed (default 0.3)."), QStringLiteral("f"), QStringLiteral("0.3") },
        { QStringLiteral("softening"), QStringLiteral("cluster/merger: Plummer softening length (default 0.01)."), QStringLiteral("eps"), QStringLiteral("0.01") },
        { QStringLiteral("snapshots"), QStringLiteral("Write the positions at every measurement to DIR/snap_<step>.csv."), QStringLiteral("dir") },
        { QStringLiteral("leapfrog"), QStringLiteral("Also run a textbook double-precision leapfrog on the CPU and report its energy error (small N).") },
        { QStringLiteral("seed"), QStringLiteral("Seed of the initial conditions (default 1)."), QStringLiteral("n"), QStringLiteral("1") },
        { QStringLiteral("reference"), QStringLiteral("CPU double-precision reference run: auto (up to 2048 points), on, off."), QStringLiteral("mode"), QStringLiteral("auto") },
        { QStringLiteral("time-reverse"), QStringLiteral("After the run, reverse all velocities, run as many steps back and compare with the start.") },
        { QStringLiteral("csv"), QStringLiteral("Write the measurements to this CSV file."), QStringLiteral("file") },
        { QStringLiteral("bench"), QStringLiteral("Only time the steps for each of these comma-separated point counts."), QStringLiteral("list") },
        { QStringLiteral("checkpoint"), QStringLiteral("Save the exact state to FILE at every measurement (atomically). If FILE exists, resume from it: "
                                                       "--steps is then the total to reach, and --csv is appended to."), QStringLiteral("file") },
        { QStringLiteral("halo-mass"), QStringLiteral("galaxy: G * M of the fixed Plummer halo, in units of the disc's (default 2)."), QStringLiteral("m"), QStringLiteral("2") },
        { QStringLiteral("halo-radius"), QStringLiteral("galaxy: core radius of the halo (default 1)."), QStringLiteral("a"), QStringLiteral("1") },
        { QStringLiteral("toomre"), QStringLiteral("galaxy: Toomre Q of the disc (default 1.2)."), QStringLiteral("q"), QStringLiteral("1.2") },
        { QStringLiteral("scale-length"), QStringLiteral("galaxy: exponential scale length of the disc (default 0.3)."), QStringLiteral("rd"), QStringLiteral("0.3") },
        { QStringLiteral("galaxies"), QStringLiteral("galaxies: number of galaxies in the cluster (default 6); the cluster halo is --halo-mass (default 30) and --halo-radius (default 10)."), QStringLiteral("k"), QStringLiteral("6") },
        { QStringLiteral("lyapunov"), QStringLiteral("Measure the largest Lyapunov exponent (Benettin's method): a second copy perturbed by D0 in phase space, "
                                                     "renormalised every --report-every steps (default 20)."), QStringLiteral("d0") },
        { QStringLiteral("report-every"), QStringLiteral("Measure (and checkpoint) every N steps instead of --reports times."), QStringLiteral("n") },
    });
    parser.process(arguments);

    const QString scenario_name = parser.value(QStringLiteral("scenario"));
    const uint32_t steps = parser.value(QStringLiteral("steps")).toUInt();
    const uint32_t reports = std::clamp(parser.value(QStringLiteral("reports")).toUInt(), 1u, std::max(1u, steps));
    const uint32_t iterations = parser.value(QStringLiteral("iterations")).toUInt();
    const double dt = parser.value(QStringLiteral("dt")).toDouble();
    const uint32_t seed = parser.value(QStringLiteral("seed")).toUInt();
    if (steps == 0 || iterations == 0 || (scenario_name != QLatin1String("cluster") && scenario_name != QLatin1String("merger") && scenario_name != QLatin1String("galaxy") && scenario_name != QLatin1String("galaxies") && scenario_name != QLatin1String("app"))) {
        std::fprintf(stderr, "Invalid arguments; see --check --help.\n");
        return 2;
    }
    const double virial = parser.value(QStringLiteral("virial")).toDouble();
    const double rotation = parser.value(QStringLiteral("rotation")).toDouble();
    const double softening = parser.value(QStringLiteral("softening")).toDouble();
    auto makeScenario = [&](uint32_t n) {
        if (scenario_name == QLatin1String("app"))
            return appScenario(n, seed, dt, iterations);
        if (scenario_name == QLatin1String("merger"))
            return mergerScenario(n, seed, dt, iterations, softening, virial, rotation);
        if (scenario_name == QLatin1String("galaxies"))
            return galaxiesScenario(n, std::max(1u, parser.value(QStringLiteral("galaxies")).toUInt()), seed, dt, iterations,
                parser.isSet(QStringLiteral("softening")) ? softening : 0.02,
                parser.isSet(QStringLiteral("halo-mass")) ? parser.value(QStringLiteral("halo-mass")).toDouble() : 30.0,
                parser.isSet(QStringLiteral("halo-radius")) ? parser.value(QStringLiteral("halo-radius")).toDouble() : 10.0,
                parser.value(QStringLiteral("toomre")).toDouble());
        if (scenario_name == QLatin1String("galaxy"))
            return galaxyScenario(n, seed, dt, iterations, parser.isSet(QStringLiteral("softening")) ? softening : 0.015,
                parser.value(QStringLiteral("halo-mass")).toDouble(), parser.value(QStringLiteral("halo-radius")).toDouble(),
                parser.value(QStringLiteral("toomre")).toDouble(), parser.value(QStringLiteral("scale-length")).toDouble());
        return clusterScenario(n, seed, dt, iterations, softening, virial, rotation);
    };

    QVulkanInstance inst;
    inst.setApiVersion(QVersionNumber(1, 2));
    inst.setExtensions(QRhiVulkanInitParams::preferredInstanceExtensions());
    if (!inst.create()) {
        std::fprintf(stderr, "Cannot create a Vulkan instance (error %d).\n", inst.errorCode());
        return 2;
    }
    QRhiVulkanInitParams init_params;
    init_params.inst = &inst;
    std::unique_ptr<QRhi> rhi(QRhi::create(QRhi::Vulkan, &init_params));
    if (!rhi) {
        std::fprintf(stderr, "Cannot create a Vulkan QRhi.\n");
        return 2;
    }
    std::printf("device     %s\n", rhi->driverInfo().deviceName.constData());

    auto initSim = [&](NBodySim2D& sim, const Scenario& sc) {
        QRhiCommandBuffer* cb = nullptr;
        QString error;
        if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
            return false;
        const bool ok = sim.init(rhi.get(), cb, sc.params, sc.state, error);
        rhi->endOffscreenFrame();
        if (!ok)
            std::fprintf(stderr, "%s\n", qPrintable(error));
        return ok;
    };

    if (parser.isSet(QStringLiteral("bench"))) {
        std::printf("scenario   %s, %u iterations/step, %u timed steps per size\n\n", qPrintable(scenario_name), iterations, steps);
        std::printf("%10s %14s %18s\n", "N", "ms/step", "pair evals/s");
        for (const QString& item : parser.value(QStringLiteral("bench")).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const uint32_t n = item.toUInt();
            NBodySim2D sim;
            if (n == 0 || !initSim(sim, makeScenario(n)))
                return 2;
            double ms = 0.0;
            if (!runSteps(rhi.get(), sim, 1, ms) || !runSteps(rhi.get(), sim, steps, ms)) // first step warms up
                return 2;
            const double pairs = static_cast<double>(n) * n * iterations;
            std::printf("%10u %14.3f %18.4e\n", n, ms, pairs / (ms * 1e-3));
            std::fflush(stdout);
        }
        return 0;
    }

    const QString checkpoint_path = parser.value(QStringLiteral("checkpoint"));
    std::optional<Checkpoint> resume;
    if (!checkpoint_path.isEmpty() && QFile::exists(checkpoint_path)) {
        resume.emplace();
        if (!loadCheckpoint(checkpoint_path, *resume)) {
            std::fprintf(stderr, "%s is not a valid checkpoint.\n", qPrintable(checkpoint_path));
            return 2;
        }
    }
    if (parser.isSet(QStringLiteral("lyapunov"))) {
        const uint32_t n = parser.value(QStringLiteral("points")).toUInt();
        const double d0 = parser.value(QStringLiteral("lyapunov")).toDouble();
        const uint32_t every = std::max(1u, parser.value(QStringLiteral("report-every")).toUInt() > 0 ? parser.value(QStringLiteral("report-every")).toUInt() : 20u);
        if (n < 2 || !(d0 > 0.0)) {
            std::fprintf(stderr, "--lyapunov needs D0 > 0 and at least 2 points.\n");
            return 2;
        }
        return runLyapunov(*rhi, makeScenario(n), d0, every, steps, seed, parser.value(QStringLiteral("csv")));
    }

    const uint32_t n = resume ? resume->h.n : parser.value(QStringLiteral("points")).toUInt();
    if (n < 2) {
        std::fprintf(stderr, "Need at least 2 points.\n");
        return 2;
    }
    const uint32_t start_step = resume ? static_cast<uint32_t>(resume->h.step) : 0;
    if (start_step >= steps) {
        std::printf("checkpoint %s is already at step %u of %u\n", qPrintable(checkpoint_path), start_step, steps);
        return 0;
    }
    const QString ref_mode = parser.value(QStringLiteral("reference"));
    // The CPU comparisons start from t = 0 and cannot be resumed; they do not model the galaxy's halo.
    const bool no_cpu = resume || scenario_name.startsWith(QLatin1String("galax"));
    const bool reference = !no_cpu && (ref_mode == QLatin1String("on") || (ref_mode == QLatin1String("auto") && n <= 2048));
    std::optional<Scenario> sc;
    NBodySim2D sim;
    GpuInvariants inv0;
    if (resume) {
        const CheckpointHeader& h = resume->h;
        NBodyParams p{ h.attraction, h.softening, h.time_step, h.iterations };
        p.halo_gm = h.halo_gm;
        p.halo_radius = h.halo_radius;
        QRhiCommandBuffer* cb = nullptr;
        QString error;
        if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
            return 2;
        const bool ok = sim.initExact(rhi.get(), cb, p, h.quantum, resume->pos, resume->vel, resume->acc, error);
        rhi->endOffscreenFrame();
        if (!ok) {
            std::fprintf(stderr, "%s\n", qPrintable(error));
            return 2;
        }
        inv0 = { h.kinetic0, h.potential0, h.angular0, fromWords(h.px0), fromWords(h.py0) };
    } else {
        sc = makeScenario(n);
        if (!initSim(sim, *sc))
            return 2;
    }
    const NBodyParams& params = sim.params();
    const double quantum = sim.velocityQuantum();
    const QString scenario_label = resume ? QString::fromLatin1(resume->h.scenario, qstrnlen(resume->h.scenario, sizeof(resume->h.scenario))) : scenario_name;
    std::printf("scenario   %s, N=%u, dt=%g, steps=%u, iterations=%u, softening=%g%s\n", qPrintable(scenario_label), n,
        params.time_step, steps, params.iterations, params.softening, resume ? "" : qPrintable(QStringLiteral(", seed=%1").arg(seed)));
    std::printf("velocity   128-bit fixed point, quantum 2^%d\n", std::ilogb(quantum));
    if (resume)
        std::printf("resumed    from %s at step %u (errors stay relative to step 0)\n", qPrintable(checkpoint_path), start_step);

    if (!resume) {
        if (!measure(rhi.get(), sim, inv0))
            return 2;
        std::printf("initial    E=%.17e  (KE=%.6e, PE=%.6e)  Lz=%.6e  P=(%s, %s) quanta\n", inv0.energy(), inv0.kinetic, inv0.potential,
            inv0.angular, qPrintable(i128String(inv0.px)), qPrintable(i128String(inv0.py)));
        const NBodyInvariants cpu = computeInvariants(sc->state.pos, toFixedPoint(sc->state.vel, quantum), sc->params, quantum);
        std::printf("           CPU double: E=%.17e  (GPU-CPU)/|E| = %.3e\n", cpu.energy(), (inv0.energy() - cpu.energy()) / std::fabs(cpu.energy()));
    }

    std::unique_ptr<NBodyReference> ref;
    if (reference)
        ref = std::make_unique<NBodyReference>(sc->params, sc->state, quantum);

    std::unique_ptr<LeapfrogReference> leap;
    double leap_e0 = 0.0;
    if (parser.isSet(QStringLiteral("leapfrog")) && !no_cpu) {
        leap = std::make_unique<LeapfrogReference>(sc->params, sc->state);
        leap_e0 = leap->energy();
    }
    const QString snapshot_dir = parser.value(QStringLiteral("snapshots"));

    std::unique_ptr<QFile> csv_file;
    std::unique_ptr<QTextStream> csv;
    if (parser.isSet(QStringLiteral("csv"))) {
        csv_file = std::make_unique<QFile>(parser.value(QStringLiteral("csv")));
        const bool append = resume && csv_file->exists() && csv_file->size() > 0;
        if (!csv_file->open(QIODevice::WriteOnly | QIODevice::Text | (append ? QIODevice::Append : QIODevice::Truncate))) {
            std::fprintf(stderr, "Cannot write %s\n", qPrintable(csv_file->fileName()));
            return 2;
        }
        csv = std::make_unique<QTextStream>(csv_file.get());
        if (!append)
            *csv << "phase,step,time,rel_energy_error,rel_angular_error,dpx_quanta,dpy_quanta,max_residual,iterations_used,ref_max_dev,ms_per_step,kinetic,potential,leapfrog_rel_energy_error,leapfrog_momentum\n";
        csv->setRealNumberPrecision(17);
    }

    const double e_scale = std::fabs(inv0.energy());
    const double l_scale = std::max(std::fabs(inv0.angular), 1e-300);
    double worst_e = resume ? resume->h.worst_energy : 0.0;
    bool momentum_exact = !resume || resume->h.momentum_exact != 0;
    double first_ref_dev = -1.0;
    double worst_residual = 0.0;
    bool unconverged = false;
    bool overflow = resume && resume->h.overflow != 0;

    std::printf("\n%7s %8s %13s %13s %10s %12s %5s %13s %10s\n", "phase", "step", "dE/|E0|", "dL/|L0|", "dP[quanta]", "residual", "iters", "max|x-xref|", "ms/step");
    auto report = [&](const char* phase, uint32_t step_no, double ms, double ref_dev) {
        double leap_de = NAN, leap_p = NAN;
        if (leap && qstrcmp(phase, "reverse") != 0) {
            leap_de = (leap->energy() - leap_e0) / std::fabs(leap_e0);
            leap_p = leap->momentumMagnitude();
        }
        if (!snapshot_dir.isEmpty()) {
            std::vector<double> p;
            if (!readBack(rhi.get(), sim.positionBuffer(), p, 2 * static_cast<size_t>(n)))
                return false;
            QFile f(QStringLiteral("%1/snap_%2.csv").arg(snapshot_dir).arg(step_no, 7, 10, QLatin1Char('0')));
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
                return false;
            QTextStream ts(&f);
            ts.setRealNumberPrecision(9);
            for (uint32_t i = 0; i < n; ++i)
                ts << p[2 * i] << ',' << p[2 * i + 1] << '\n';
        }
        GpuInvariants inv;
        if (!measure(rhi.get(), sim, inv))
            return false;
        const double de = (inv.energy() - inv0.energy()) / e_scale;
        const double dl = (inv.angular - inv0.angular) / l_scale;
        const i128 dpx = inv.px - inv0.px;
        const i128 dpy = inv.py - inv0.py;
        const double res = maxResidual(rhi.get(), sim);
        const int used = step_no == 0 ? 0 : iterationsUsed(rhi.get(), sim);
        unconverged = unconverged || used == -1;
        overflow = overflow || used == -3;
        worst_e = std::max(worst_e, std::fabs(de));
        worst_residual = std::max(worst_residual, res);
        momentum_exact = momentum_exact && dpx == 0 && dpy == 0;
        char ref_text[32] = "-";
        if (ref_dev >= 0.0)
            std::snprintf(ref_text, sizeof(ref_text), "%.3e", ref_dev);
        const QString dp = (dpx == 0 && dpy == 0) ? QStringLiteral("0 (exact)") : i128String(dpx) + QLatin1Char(',') + i128String(dpy);
        std::printf("%7s %8u %13.3e %13.3e %10s %12.3e %5d %13s %10.2f\n", phase, step_no, de, dl, qPrintable(dp), res, used, ref_text, ms);
        if (leap && !std::isnan(leap_de))
            std::printf("%7s %8s %13.3e   (CPU leapfrog: dE/|E0|; |P| = %.3e)\n", "", "", leap_de, leap_p);
        std::fflush(stdout);
        if (csv)
            *csv << phase << ',' << step_no << ',' << step_no * params.time_step << ',' << de << ',' << dl << ','
                 << i128String(dpx) << ',' << i128String(dpy) << ',' << res << ',' << used << ',' << ref_dev << ',' << ms << ','
                 << inv.kinetic << ',' << inv.potential << ',' << leap_de << ',' << leap_p << '\n';
        if (csv)
            csv->flush();
        return true;
    };

    auto checkpoint = [&](uint32_t step_no) {
        if (checkpoint_path.isEmpty())
            return true;
        Checkpoint c;
        if (!readBack(rhi.get(), sim.positionBuffer(), c.pos, 2 * static_cast<size_t>(n)) || !readBack(rhi.get(), sim.velocityBuffer(), c.vel, n)
            || !readBack(rhi.get(), sim.accelerationBuffer(), c.acc, 2 * static_cast<size_t>(n)))
            return false;
        CheckpointHeader& h = c.h;
        h.n = n;
        h.iterations = params.iterations;
        h.step = step_no;
        h.attraction = params.attraction;
        h.softening = params.softening;
        h.time_step = params.time_step;
        h.quantum = quantum;
        h.kinetic0 = inv0.kinetic;
        h.potential0 = inv0.potential;
        h.angular0 = inv0.angular;
        toWords(inv0.px, h.px0);
        toWords(inv0.py, h.py0);
        h.worst_energy = worst_e;
        h.momentum_exact = momentum_exact ? 1 : 0;
        h.overflow = overflow ? 1 : 0;
        h.halo_gm = params.halo_gm;
        h.halo_radius = params.halo_radius;
        const QByteArray name = scenario_label.toLatin1().left(sizeof(h.scenario) - 1);
        std::memcpy(h.scenario, name.constData(), static_cast<size_t>(name.size()));
        if (!saveCheckpoint(checkpoint_path, c)) {
            std::fprintf(stderr, "Cannot write the checkpoint %s\n", qPrintable(checkpoint_path));
            return false;
        }
        return true;
    };

    if (!resume && (!report("start", 0, 0.0, reference ? 0.0 : -1.0) || !checkpoint(0)))
        return 2;

    // Measurement points: every --report-every steps, or --reports evenly spaced ones.
    const uint32_t report_every = parser.value(QStringLiteral("report-every")).toUInt();
    auto nextTarget = [&](uint32_t done_steps, uint32_t r) {
        if (report_every > 0)
            return std::min(steps, (done_steps / report_every + 1) * report_every);
        return static_cast<uint32_t>(static_cast<uint64_t>(steps) * r / reports);
    };
    uint32_t done = start_step;
    for (uint32_t r = 1; done < steps; ++r) {
        const uint32_t target = nextTarget(done, r);
        if (target <= done)
            continue;
        double ms = 0.0;
        if (!runSteps(rhi.get(), sim, target - done, ms))
            return 2;
        double ref_dev = -1.0;
        if (leap)
            for (uint32_t s = done; s < target; ++s)
                leap->step();
        if (ref) {
            for (uint32_t s = done; s < target; ++s)
                ref->step();
            std::vector<double> pos;
            if (!readBack(rhi.get(), sim.positionBuffer(), pos, 2 * static_cast<size_t>(n)))
                return 2;
            ref_dev = 0.0;
            for (size_t i = 0; i < pos.size(); ++i)
                ref_dev = std::max(ref_dev, std::fabs(pos[i] - ref->positions()[i]));
            if (first_ref_dev < 0.0)
                first_ref_dev = ref_dev;
        }
        done = target;
        if (!report("forward", done, ms, ref_dev) || !checkpoint(done))
            return 2;
    }

    double reverse_dev = -1.0;
    if (parser.isSet(QStringLiteral("time-reverse")) && !resume && checkpoint_path.isEmpty()) {
        // Exact time reversal: negate the fixed-point velocities (exact), integrate back.
        std::vector<Vel128> vel;
        if (!readBack(rhi.get(), sim.velocityBuffer(), vel, n))
            return 2;
        for (Vel128& v : vel)
            v = pack(-unpackX(v), -unpackY(v));
        QRhiCommandBuffer* cb = nullptr;
        if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
            return 2;
        QRhiResourceUpdateBatch* rub = rhi->nextResourceUpdateBatch();
        rub->uploadStaticBuffer(sim.velocityBuffer(), vel.data());
        cb->resourceUpdate(rub);
        rhi->endOffscreenFrame();
        inv0.px = -inv0.px;
        inv0.py = -inv0.py;
        inv0.angular = -inv0.angular;
        done = 0;
        for (uint32_t r = 1; r <= reports; ++r) {
            const uint32_t target = static_cast<uint32_t>(static_cast<uint64_t>(steps) * r / reports);
            double ms = 0.0;
            if (!runSteps(rhi.get(), sim, target - done, ms))
                return 2;
            done = target;
            if (!report("reverse", steps + done, ms, -1.0))
                return 2;
        }
        std::vector<double> pos;
        if (!readBack(rhi.get(), sim.positionBuffer(), pos, 2 * static_cast<size_t>(n)))
            return 2;
        reverse_dev = 0.0;
        for (size_t i = 0; i < pos.size(); ++i)
            reverse_dev = std::max(reverse_dev, std::fabs(pos[i] - sc->state.pos[i]));
    }

    // Pass criteria.
    constexpr double ENERGY_TOL = 1e-11;    // worst |dE / E0| over the run
    constexpr double REFERENCE_TOL = 1e-10; // GPU vs CPU positions at the first measurement
    const bool energy_ok = worst_e <= ENERGY_TOL;
    const bool ref_ok = !reference || (first_ref_dev >= 0.0 && first_ref_dev <= REFERENCE_TOL);
    const bool halo = params.halo_gm > 0.0;
    if (halo)
        std::printf("\nmomentum   exchanged with the fixed halo (not conserved by design); angular momentum and energy are\n");
    else
        std::printf("\nmomentum   %s\n", momentum_exact ? "conserved exactly (bit for bit) at every measurement" : "NOT exact");
    std::printf("energy     worst |dE/E0| = %.3e (limit %.0e)\n", worst_e, ENERGY_TOL);
    std::printf("solver     worst last-iteration change of x' = %.3e\n", worst_residual);
    if (unconverged)
        std::printf("           (some measured steps used all iterations without reaching an exact fixed point: -1)\n");
    if (overflow)
        std::printf("OVERFLOW   a pair impulse exceeded 2^92 quanta in one step (-3): momentum exactness not guaranteed; reduce dt\n");
    if (reference)
        std::printf("reference  max |x_gpu - x_cpu| at the first measurement = %.3e (limit %.0e)\n", first_ref_dev, REFERENCE_TOL);
    if (reverse_dev >= 0.0)
        std::printf("reversal   max |x_back - x_start| = %.3e\n", reverse_dev);
    const bool pass = (momentum_exact || halo) && energy_ok && ref_ok && !overflow;
    std::printf("result     %s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
