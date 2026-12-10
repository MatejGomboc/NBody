#include <QVulkanFunctions>
#include <QVulkanInstance>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>
#include <rhi/qshader.h>
#include <cstddef>
#include <cstring>
#include <vector>
#include "nbodysim2d.h"
#include "shaderloader.h"

namespace {

constexpr uint32_t WORKGROUP_SIZE = 128; // WORKGROUP_SIZE in shaders/common.slang

// Mirrors SimParams in shaders/common.slang (std140).
struct SimParams {
    double dt;
    double G;
    double eps2;
    double vQuantum;
    double vScale;
    double splitHiA, splitHiB;
    double splitLoA, splitLoB;
    double haloGM, haloA2;
    uint32_t n;
    uint32_t pad;
};
static_assert(offsetof(SimParams, vScale) == 32);
static_assert(offsetof(SimParams, n) == 88);
static_assert(sizeof(SimParams) == 96);

}

NBodySim2D::NBodySim2D() = default;
NBodySim2D::~NBodySim2D() = default;

bool NBodySim2D::init(QRhi* rhi, QRhiCommandBuffer* cb, const NBodyParams& params, const NBodyState& state, QString& error_message)
{
    if (state.size() == 0 || state.vel.size() != state.pos.size()) {
        error_message = QStringLiteral("The initial state needs at least one point and as many velocities as positions.");
        return false;
    }
    const double quantum = ::velocityQuantum(state, params);
    const std::vector<double> zeros(state.pos.size(), 0.0); // the first predictor is x + dt v; the iterations correct it
    return initExact(rhi, cb, params, quantum, state.pos, toFixedPoint(state.vel, quantum), zeros, error_message);
}

bool NBodySim2D::initExact(QRhi* rhi, QRhiCommandBuffer* cb, const NBodyParams& params, double quantum,
                           const std::vector<double>& pos, const std::vector<Vel128>& vel, const std::vector<double>& acc,
                           QString& error_message)
{
    const uint32_t n = static_cast<uint32_t>(pos.size() / 2);
    if (n == 0 || pos.size() != 2 * static_cast<size_t>(n) || vel.size() != n || acc.size() != pos.size() || !(quantum > 0.0)) {
        error_message = QStringLiteral("The state needs at least one point, matching array sizes and a positive velocity quantum.");
        return false;
    }
    if (!(params.softening > 0.0) || !(params.time_step > 0.0) || params.iterations == 0 || params.iterations > MAX_ITERATIONS) {
        error_message = QStringLiteral("Softening and time step must be positive and the iteration count within 1..%1.").arg(MAX_ITERATIONS);
        return false;
    }
    if (!rhi->isFeatureSupported(QRhi::Compute)) {
        error_message = QStringLiteral("The Vulkan device does not support compute shaders.");
        return false;
    }
    // The kernels need 64-bit floats and integers. QRhi enables every feature the device supports,
    // so it is enough to check that these two are supported.
    if (const auto* nh = static_cast<const QRhiVulkanNativeHandles*>(rhi->nativeHandles()); nh && nh->inst && nh->physDev) {
        VkPhysicalDeviceFeatures features {};
        nh->inst->functions()->vkGetPhysicalDeviceFeatures(nh->physDev, &features);
        if (!features.shaderFloat64 || !features.shaderInt64) {
            error_message = QStringLiteral("The Vulkan device lacks shaderFloat64 or shaderInt64, which the double-precision kernels need.");
            return false;
        }
    }

    m_rhi = rhi;
    m_params = params;
    m_num_points = n;
    m_workgroups = static_cast<int>((n + WORKGROUP_SIZE - 1) / WORKGROUP_SIZE);
    m_quantum = quantum;

    auto newBuffer = [&](QRhiBuffer::UsageFlags usage, quint32 size) {
        auto b = std::unique_ptr<QRhiBuffer>(rhi->newBuffer(QRhiBuffer::Immutable, usage, size));
        if (!b->create()) {
            error_message = QStringLiteral("Cannot create a buffer of %1 bytes.").arg(size);
            b.reset();
        }
        return b;
    };
    const quint32 d2 = n * 2 * sizeof(double);
    m_pos = newBuffer(QRhiBuffer::StorageBuffer, d2);
    m_vel = newBuffer(QRhiBuffer::StorageBuffer, n * sizeof(Vel128));
    m_acc = newBuffer(QRhiBuffer::StorageBuffer, d2);
    m_pos_a = newBuffer(QRhiBuffer::StorageBuffer, d2);
    m_pos_b = newBuffer(QRhiBuffer::StorageBuffer, d2);
    m_vel_new = newBuffer(QRhiBuffer::StorageBuffer, n * sizeof(Vel128));
    m_residual = newBuffer(QRhiBuffer::StorageBuffer, n * sizeof(double));
    m_render = newBuffer(QRhiBuffer::StorageBuffer, n * 2 * sizeof(float));
    m_diag = newBuffer(QRhiBuffer::StorageBuffer, n * 4 * sizeof(double));
    m_params_buf = newBuffer(QRhiBuffer::UniformBuffer, sizeof(SimParams));
    m_flags = newBuffer(QRhiBuffer::StorageBuffer, NUM_FLAGS * sizeof(uint32_t));
    m_iter_stride = rhi->ubufAligned(sizeof(uint32_t));
    m_iter_buf = newBuffer(QRhiBuffer::UniformBuffer, MAX_ITERATIONS * m_iter_stride);
    for (const auto* b : { &m_pos, &m_vel, &m_acc, &m_pos_a, &m_pos_b, &m_vel_new, &m_residual, &m_render, &m_diag, &m_params_buf, &m_flags, &m_iter_buf })
        if (!*b)
            return false;

    using B = QRhiShaderResourceBinding;
    const auto cs = B::ComputeStage;
    const B params_binding = B::uniformBuffer(9, cs, m_params_buf.get());
    struct PipeDesc {
        const char* shader;
        std::vector<B> bindings;
    };
    const auto iterate = [&](QRhiBuffer* in, QRhiBuffer* out) {
        return std::vector<B>{ B::bufferLoad(0, cs, m_pos.get()), B::bufferLoad(1, cs, m_vel.get()),
            B::bufferLoad(3, cs, in), B::bufferStore(4, cs, out), B::bufferStore(5, cs, m_vel_new.get()),
            B::bufferStore(6, cs, m_residual.get()), params_binding, B::bufferLoadStore(10, cs, m_flags.get()),
            B::uniformBufferWithDynamicOffset(11, cs, m_iter_buf.get(), sizeof(uint32_t)) };
    };
    const auto commit = [&](QRhiBuffer* final_pos) {
        return std::vector<B>{ B::bufferLoadStore(0, cs, m_pos.get()), B::bufferLoadStore(1, cs, m_vel.get()),
            B::bufferStore(2, cs, m_acc.get()), B::bufferLoad(3, cs, final_pos), B::bufferLoad(5, cs, m_vel_new.get()),
            B::bufferStore(7, cs, m_render.get()), params_binding };
    };
    const PipeDesc descs[PipeCount] = {
        { "predict.spv", { B::bufferLoad(0, cs, m_pos.get()), B::bufferLoad(1, cs, m_vel.get()), B::bufferLoad(2, cs, m_acc.get()),
                              B::bufferStore(4, cs, m_pos_a.get()), params_binding, B::bufferStore(10, cs, m_flags.get()) } },
        { "iterate.spv", iterate(m_pos_a.get(), m_pos_b.get()) },
        { "iterate.spv", iterate(m_pos_b.get(), m_pos_a.get()) },
        { "commit.spv", commit(m_pos_a.get()) },
        { "commit.spv", commit(m_pos_b.get()) },
        { "diagnostics.spv", { B::bufferLoad(0, cs, m_pos.get()), B::bufferLoad(1, cs, m_vel.get()),
                                  B::bufferStore(8, cs, m_diag.get()), params_binding } },
    };
    for (int p = 0; p < PipeCount; ++p) {
        const QShader shader = loadSpirvShader(QString::fromLatin1(descs[p].shader), QShader::ComputeStage, error_message);
        if (!shader.isValid())
            return false;
        m_srb[p].reset(rhi->newShaderResourceBindings());
        m_srb[p]->setBindings(descs[p].bindings.cbegin(), descs[p].bindings.cend());
        if (!m_srb[p]->create()) {
            error_message = QStringLiteral("Cannot create shader resource bindings for %1.").arg(QLatin1StringView(descs[p].shader));
            return false;
        }
        m_pipe[p].reset(rhi->newComputePipeline());
        m_pipe[p]->setShaderStage({ QRhiShaderStage::Compute, shader });
        m_pipe[p]->setShaderResourceBindings(m_srb[p].get());
        if (!m_pipe[p]->create()) {
            error_message = QStringLiteral("Cannot create the compute pipeline for %1.").arg(QLatin1StringView(descs[p].shader));
            return false;
        }
    }

    const SimParams sp{ params.time_step, params.attraction, params.softening * params.softening, m_quantum, 1.0 / m_quantum,
        0x1.8p98, 0x1.8p98, 0x1.8p52, 0x1.8p52, params.halo_gm, params.halo_radius * params.halo_radius, n, 0 };
    std::vector<float> render(2 * static_cast<size_t>(n));
    for (size_t i = 0; i < render.size(); ++i)
        render[i] = static_cast<float>(pos[i]);

    QRhiResourceUpdateBatch* rub = rhi->nextResourceUpdateBatch();
    rub->uploadStaticBuffer(m_params_buf.get(), &sp);
    rub->uploadStaticBuffer(m_pos.get(), pos.data());
    rub->uploadStaticBuffer(m_vel.get(), vel.data());
    rub->uploadStaticBuffer(m_acc.get(), acc.data());
    rub->uploadStaticBuffer(m_render.get(), render.data());
    std::vector<char> iter(MAX_ITERATIONS * m_iter_stride, 0);
    for (uint32_t k = 0; k < MAX_ITERATIONS; ++k)
        std::memcpy(iter.data() + k * m_iter_stride, &k, sizeof(k));
    rub->uploadStaticBuffer(m_iter_buf.get(), iter.data());
    cb->resourceUpdate(rub);
    return true;
}

void NBodySim2D::step(QRhiCommandBuffer* cb)
{
    // One compute pass per dispatch, so QRhi puts a buffer barrier between consecutive dispatches.
    auto run = [&](Pipe p, int k = -1) {
        cb->beginComputePass();
        cb->setComputePipeline(m_pipe[p].get());
        if (k >= 0) {
            const QRhiCommandBuffer::DynamicOffset offset(11, static_cast<quint32>(k) * m_iter_stride);
            cb->setShaderResources(m_srb[p].get(), 1, &offset);
        } else {
            cb->setShaderResources(m_srb[p].get());
        }
        cb->dispatch(m_workgroups, 1, 1);
        cb->endComputePass();
    };
    run(Predict);
    for (uint32_t k = 0; k < m_params.iterations; ++k)
        run(k % 2 == 0 ? IterateAB : IterateBA, static_cast<int>(k));
    run(m_params.iterations % 2 == 1 ? CommitB : CommitA);
}

void NBodySim2D::diagnostics(QRhiCommandBuffer* cb)
{
    cb->beginComputePass();
    cb->setComputePipeline(m_pipe[Diagnostics].get());
    cb->setShaderResources(m_srb[Diagnostics].get());
    cb->dispatch(m_workgroups, 1, 1);
    cb->endComputePass();
}

void NBodySim2D::release()
{
    for (auto& p : m_pipe)
        p.reset();
    for (auto& s : m_srb)
        s.reset();
    for (auto* b : { &m_pos, &m_vel, &m_acc, &m_pos_a, &m_pos_b, &m_vel_new, &m_residual, &m_render, &m_diag, &m_params_buf, &m_flags, &m_iter_buf })
        b->reset();
    m_rhi = nullptr;
    m_num_points = 0;
    m_workgroups = 0;
}
