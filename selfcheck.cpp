#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QVersionNumber>
#include <QVulkanInstance>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <rhi/qrhi.h>
#include "nbodysim2d.h"
#include "selfcheck.h"
#include "simconfig.h"

namespace {

struct Scenario {
    NBodyParams params;
    float max_start_pos = 0.0f;
    float max_start_vel = 0.0f;
};

// "app": the GUI's constants. Gravity is negligible there (free-fall time ~1e11 years), so this
// mostly exercises the drift, walls and bookkeeping.
Scenario appScenario()
{
    using namespace SimConfig;
    return { { ATTRACTION, RADIUS, TIME_STEP, MAX_DISTANCE, MAX_VELOCITY }, MAX_START_DISTANCE, MAX_START_VELOCITY };
}

// "bound": a gravity-dominated cluster in dimensionless units, G*M = 1/N, so the potential energy is
// O(N) and the dynamical time is O(1). Sub-virial start, so the cluster contracts.
Scenario boundScenario(uint32_t n)
{
    return { { 1.0f / static_cast<float>(n), 0.01f, 0.001f, 4.0f, 100.0f }, 1.0f, 0.5f };
}

std::vector<float> uniform(std::mt19937& gen, uint32_t n, float max_value)
{
    std::uniform_real_distribution<float> dist(-max_value, max_value);
    std::vector<float> v(static_cast<size_t>(n) * 2);
    std::generate(v.begin(), v.end(), [&] { return dist(gen); });
    return v;
}

bool readBack(QRhi* rhi, const NBodySim2D& sim, std::vector<float>& pos, std::vector<float>& vel)
{
    QRhiCommandBuffer* cb = nullptr;
    if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
        return false;
    QRhiReadbackResult rp, rv;
    QRhiResourceUpdateBatch* rub = rhi->nextResourceUpdateBatch();
    const quint32 size = sim.numPoints() * 2 * sizeof(float);
    rub->readBackBuffer(sim.positionBuffer(), 0, size, &rp);
    rub->readBackBuffer(sim.velocityBuffer(), 0, size, &rv);
    cb->resourceUpdate(rub);
    if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) // waits for the GPU
        return false;
    if (rp.data.size() != static_cast<qsizetype>(size) || rv.data.size() != static_cast<qsizetype>(size))
        return false;
    pos.resize(sim.numPoints() * 2);
    vel.resize(sim.numPoints() * 2);
    std::memcpy(pos.data(), rp.data.constData(), size);
    std::memcpy(vel.data(), rv.data.constData(), size);
    return true;
}

double maxDeviation(const std::vector<float>& gpu, const std::vector<double>& ref)
{
    double m = 0.0;
    for (size_t i = 0; i < gpu.size(); ++i)
        m = std::max(m, std::fabs(gpu[i] - ref[i]));
    return m;
}

double sumSpeed(const std::vector<float>& vel)
{
    double s = 0.0;
    for (size_t i = 0; i < vel.size(); i += 2)
        s += std::hypot(static_cast<double>(vel[i]), static_cast<double>(vel[i + 1]));
    return s;
}

}

int runSelfCheck(const QStringList& arguments)
{
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Headless check of the Vulkan N-body simulation."));
    parser.addHelpOption();
    parser.addOptions({
        { QStringLiteral("check"), QStringLiteral("Run this check instead of the GUI.") },
        { QStringLiteral("scenario"), QStringLiteral("bound (gravity-dominated, default) or app (the GUI's constants)."), QStringLiteral("name"), QStringLiteral("bound") },
        { QStringLiteral("points"), QStringLiteral("Number of point masses (default 1000)."), QStringLiteral("n"), QStringLiteral("1000") },
        { QStringLiteral("steps"), QStringLiteral("Number of steps (default 200)."), QStringLiteral("n"), QStringLiteral("200") },
        { QStringLiteral("reports"), QStringLiteral("Number of read-backs during the run (default 10)."), QStringLiteral("n"), QStringLiteral("10") },
        { QStringLiteral("seed"), QStringLiteral("Seed of the initial conditions (default 1)."), QStringLiteral("n"), QStringLiteral("1") },
        { QStringLiteral("no-conserve"), QStringLiteral("Skip the energy/momentum projection: report the raw integrator's drift (not pass/fail).") },
        { QStringLiteral("no-reference"), QStringLiteral("Skip the CPU double-precision reference run (on by default up to 4096 points).") },
    });
    parser.process(arguments);

    const QString scenario_name = parser.value(QStringLiteral("scenario"));
    const uint32_t n = parser.value(QStringLiteral("points")).toUInt();
    const uint32_t steps = parser.value(QStringLiteral("steps")).toUInt();
    const uint32_t reports = std::max(1u, std::min(parser.value(QStringLiteral("reports")).toUInt(), std::max(1u, steps)));
    const uint32_t seed = parser.value(QStringLiteral("seed")).toUInt();
    const bool conserve = !parser.isSet(QStringLiteral("no-conserve"));
    const bool reference = !parser.isSet(QStringLiteral("no-reference")) && n <= 4096;
    if (n == 0 || steps == 0 || (scenario_name != QLatin1String("bound") && scenario_name != QLatin1String("app"))) {
        std::fprintf(stderr, "Invalid arguments; see --check --help.\n");
        return 2;
    }
    const Scenario sc = scenario_name == QLatin1String("app") ? appScenario() : boundScenario(n);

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

    std::mt19937 gen(seed);
    const std::vector<float> pos0 = uniform(gen, n, sc.max_start_pos);
    const std::vector<float> vel0 = uniform(gen, n, sc.max_start_vel);
    const NBodyInvariants inv0 = computeInvariants(pos0, vel0, sc.params.attraction, sc.params.radius);
    const double speed0 = sumSpeed(vel0);

    std::printf("device    %s\n", rhi->driverInfo().deviceName.constData());
    std::printf("scenario  %s, N=%u, steps=%u, seed=%u, conserve=%s, reference=%s\n", qPrintable(scenario_name), n, steps, seed,
        conserve ? "on" : "off", reference ? "on" : "off");
    std::printf("initial   E=%.9e (KE=%.6e, PE=%.6e), P=(%.6e, %.6e)\n", inv0.energy(), inv0.kinetic, inv0.potential, inv0.px, inv0.py);

    NBodySim2D sim;
    sim.setConserve(conserve);
    QRhiCommandBuffer* cb = nullptr;
    QString error;
    if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess) {
        std::fprintf(stderr, "Cannot begin an offscreen frame.\n");
        return 2;
    }
    const bool init_ok = sim.init(rhi.get(), cb, sc.params, pos0, vel0, error);
    rhi->endOffscreenFrame();
    if (!init_ok) {
        std::fprintf(stderr, "%s\n", qPrintable(error));
        return 2;
    }

    std::unique_ptr<NBodyReference> ref;
    if (reference)
        ref = std::make_unique<NBodyReference>(sc.params, pos0, vel0, conserve);

    // Tolerances for the float32 GPU state, evaluated in double on the CPU.
    constexpr double ENERGY_TOL = 1e-5; // |E - E0| / |E0|, with the projection on
    constexpr double MOMENTUM_TOL = 1e-5; // |P - P0| / sum|v0|, with the projection on
    constexpr double REFERENCE_TOL = 1e-4; // max |x_gpu - x_ref| / max_start_pos, first read-back only
    const double energy_scale = std::max(std::fabs(inv0.energy()), 1e-300);

    std::printf("\n%8s %14s %14s %14s %12s\n", "step", "dE/|E0|", "|dP|/sum|v0|", "max|dx|/L", "ms/step");
    bool pass = true;
    uint32_t done = 0;
    std::vector<float> pos, vel;
    for (uint32_t r = 1; r <= reports; ++r) {
        const uint32_t target = static_cast<uint32_t>(static_cast<uint64_t>(steps) * r / reports);
        QElapsedTimer timer;
        timer.start();
        if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess) {
            std::fprintf(stderr, "Cannot begin an offscreen frame.\n");
            return 2;
        }
        for (uint32_t s = done; s < target; ++s)
            sim.step(cb);
        rhi->endOffscreenFrame(); // waits for the GPU
        const double ms_per_step = static_cast<double>(timer.nsecsElapsed()) * 1e-6 / std::max(1u, target - done);
        if (ref)
            for (uint32_t s = done; s < target; ++s)
                ref->step();
        done = target;

        if (!readBack(rhi.get(), sim, pos, vel)) {
            std::fprintf(stderr, "Read-back failed.\n");
            return 2;
        }
        const NBodyInvariants inv = computeInvariants(pos, vel, sc.params.attraction, sc.params.radius);
        const double de = (inv.energy() - inv0.energy()) / energy_scale;
        const double dp = std::hypot(inv.px - inv0.px, inv.py - inv0.py) / speed0;
        const double dx = ref ? maxDeviation(pos, ref->positions()) / sc.max_start_pos : 0.0;
        const bool finite = std::isfinite(de) && std::isfinite(dp);

        char dx_text[32] = "-";
        if (ref)
            std::snprintf(dx_text, sizeof(dx_text), "%.3e", dx);
        std::printf("%8u %14.3e %14.3e %14s %12.3f\n", done, de, dp, dx_text, ms_per_step);

        if (!finite)
            pass = false;
        if (conserve && (std::fabs(de) > ENERGY_TOL || dp > MOMENTUM_TOL))
            pass = false;
        if (ref && r == 1 && dx > REFERENCE_TOL)
            pass = false;
    }

    std::printf("\nchecks: %s%s%s\n", conserve ? "energy and momentum held by the projection" : "state stays finite (drift is informational)",
        reference ? ", GPU matches the CPU double reference at the first read-back" : "", pass ? "  -> PASS" : "  -> FAIL");
    return pass ? 0 : 1;
}
