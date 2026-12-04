#include <rhi/qshader.h>
#include <algorithm>
#include <cstddef>
#include <random>
#include <rhi/qrhi.h>
#include "nbodysim2d.h"
#include "shaderloader.h"

namespace {

constexpr uint32_t WORKGROUP_SIZE = 128; // must match [numthreads] in the compute shaders

// These mirror the cbuffer declarations in shaders/*.slang, which slangc lays out with std140
// rules: a float2 starts on an 8-byte boundary. The static_asserts pin the offsets the SPIR-V uses.
struct ParamsGravity { float attr; float rad; uint32_t n; float pad; };
struct ParamsPositions { float dt; float maxPos; float maxVel; uint32_t n; };
struct ParamsKick { float dt; float maxVel; float attr; float rad; uint32_t n; };
struct ParamsConserve { float attr; float rad; float targetEnergy; uint32_t n; uint32_t gw; float pad; float meanX; float meanY; };
static_assert(offsetof(ParamsConserve, gw) == 16);
static_assert(offsetof(ParamsConserve, meanX) == 24); // float2 targetMean
static_assert(offsetof(ParamsKick, n) == 16);

}

NBodySim2D::NBodySim2D() = default;
NBodySim2D::~NBodySim2D() = default;

std::vector<float> NBodySim2D::generateRandomLocations(uint32_t num_points, float max_value)
{
    std::vector<float> data(static_cast<size_t>(num_points) * 2);
    std::random_device rand_device;
    std::seed_seq rand_seed{ rand_device(), rand_device(), rand_device(), rand_device(), rand_device() };
    std::mt19937 rand_gen(rand_seed);
    std::uniform_real_distribution<float> rand_dist(-max_value, max_value);
    std::generate(data.begin(), data.end(), [&] { return rand_dist(rand_gen); });
    return data;
}

bool NBodySim2D::init(QRhi* rhi, QRhiCommandBuffer* cb, const NBodyParams& params,
    const std::vector<float>& positions, const std::vector<float>& velocities, QString& error_message)
{
    if (positions.empty() || positions.size() % 2 != 0 || positions.size() != velocities.size()) {
        error_message = QStringLiteral("Initial positions and velocities must be non-empty (x, y) pairs of equal count.");
        return false;
    }
    const uint32_t num_points = static_cast<uint32_t>(positions.size() / 2);

    m_rhi = rhi;
    m_num_points = num_points;
    m_workgroups = static_cast<int>((num_points + WORKGROUP_SIZE - 1) / WORKGROUP_SIZE);
    const uint32_t num_threads = static_cast<uint32_t>(m_workgroups) * WORKGROUP_SIZE;
    const quint32 buf_size = num_points * 2 * sizeof(float);

    auto newStorage = [&](quint32 size) {
        auto b = std::unique_ptr<QRhiBuffer>(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::StorageBuffer, size));
        if (!b->create()) {
            error_message = QStringLiteral("Cannot create storage buffer.");
            b.reset();
        }
        return b;
    };
    auto newUniform = [&]() {
        auto b = std::unique_ptr<QRhiBuffer>(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::UniformBuffer, 64));
        if (!b->create()) {
            error_message = QStringLiteral("Cannot create uniform buffer.");
            b.reset();
        }
        return b;
    };

    m_pos = newStorage(buf_size);
    m_vel = newStorage(buf_size);
    m_acc = newStorage(buf_size);
    m_pe_partial = newStorage(num_threads * sizeof(float)); // one slot per kick thread
    m_params_gravity = newUniform();
    m_params_positions = newUniform();
    m_params_kick = newUniform();
    m_params_conserve = newUniform();
    if (!m_pos || !m_vel || !m_acc || !m_pe_partial || !m_params_gravity || !m_params_positions || !m_params_kick || !m_params_conserve)
        return false;

    const QShader shader_gravity = loadSpirvShader(QStringLiteral("gravity.spv"), QShader::ComputeStage, error_message);
    if (!shader_gravity.isValid()) return false;
    const QShader shader_positions = loadSpirvShader(QStringLiteral("positions.spv"), QShader::ComputeStage, error_message);
    if (!shader_positions.isValid()) return false;
    const QShader shader_kick = loadSpirvShader(QStringLiteral("kick.spv"), QShader::ComputeStage, error_message);
    if (!shader_kick.isValid()) return false;
    const QShader shader_conserve = loadSpirvShader(QStringLiteral("conserve.spv"), QShader::ComputeStage, error_message);
    if (!shader_conserve.isValid()) return false;

    using B = QRhiShaderResourceBinding;
    const auto cs = B::ComputeStage;
    auto newSrb = [&](std::unique_ptr<QRhiShaderResourceBindings>& srb, std::initializer_list<B> bindings, const char* name) {
        srb.reset(rhi->newShaderResourceBindings());
        srb->setBindings(bindings);
        if (!srb->create()) {
            error_message = QStringLiteral("Cannot create shader resource bindings (%1).").arg(QLatin1StringView(name));
            return false;
        }
        return true;
    };
    if (!newSrb(m_srb_gravity, {
            B::bufferLoad(0, cs, m_pos.get()),
            B::bufferStore(2, cs, m_acc.get()),
            B::uniformBuffer(3, cs, m_params_gravity.get()) }, "gravity"))
        return false;
    if (!newSrb(m_srb_positions, {
            B::bufferLoadStore(0, cs, m_pos.get()),
            B::bufferLoadStore(1, cs, m_vel.get()),
            B::bufferLoad(2, cs, m_acc.get()),
            B::uniformBuffer(3, cs, m_params_positions.get()) }, "positions"))
        return false;
    if (!newSrb(m_srb_kick, {
            B::bufferLoad(0, cs, m_pos.get()),
            B::bufferLoadStore(1, cs, m_vel.get()),
            B::bufferStore(2, cs, m_acc.get()),
            B::uniformBuffer(3, cs, m_params_kick.get()),
            B::bufferStore(4, cs, m_pe_partial.get()) }, "kick"))
        return false;
    if (!newSrb(m_srb_conserve, {
            B::bufferLoadStore(1, cs, m_vel.get()),
            B::uniformBuffer(3, cs, m_params_conserve.get()),
            B::bufferLoad(4, cs, m_pe_partial.get()) }, "conserve"))
        return false;

    auto newPipeline = [&](const QShader& shader, QRhiShaderResourceBindings* srb, std::unique_ptr<QRhiComputePipeline>& pipe) {
        pipe.reset(rhi->newComputePipeline());
        pipe->setShaderStage({ QRhiShaderStage::Compute, shader });
        pipe->setShaderResourceBindings(srb);
        if (!pipe->create()) {
            error_message = QStringLiteral("Cannot create compute pipeline.");
            return false;
        }
        return true;
    };
    if (!newPipeline(shader_gravity, m_srb_gravity.get(), m_pipe_gravity)) return false;
    if (!newPipeline(shader_positions, m_srb_positions.get(), m_pipe_positions)) return false;
    if (!newPipeline(shader_kick, m_srb_kick.get(), m_pipe_kick)) return false;
    if (!newPipeline(shader_conserve, m_srb_conserve.get(), m_pipe_conserve)) return false;

    // Conservation targets in double precision on the CPU (O(N^2) once, at start-up).
    const NBodyInvariants inv = computeInvariants(positions, velocities, params.attraction, params.radius);

    const ParamsGravity pcg{ params.attraction, params.radius, num_points, 0.0f };
    const ParamsPositions pcp{ params.time_step, params.max_pos, params.max_vel, num_points };
    const ParamsKick pck{ params.time_step, params.max_vel, params.attraction, params.radius, num_points };
    const ParamsConserve pcc{ params.attraction, params.radius, static_cast<float>(inv.energy()), num_points, num_threads, 0.0f,
        static_cast<float>(inv.px / num_points), static_cast<float>(inv.py / num_points) };

    QRhiResourceUpdateBatch* rub = rhi->nextResourceUpdateBatch();
    rub->uploadStaticBuffer(m_pos.get(), positions.data());
    rub->uploadStaticBuffer(m_vel.get(), velocities.data());
    rub->uploadStaticBuffer(m_params_gravity.get(), 0, sizeof(pcg), &pcg);
    rub->uploadStaticBuffer(m_params_positions.get(), 0, sizeof(pcp), &pcp);
    rub->uploadStaticBuffer(m_params_kick.get(), 0, sizeof(pck), &pck);
    rub->uploadStaticBuffer(m_params_conserve.get(), 0, sizeof(pcc), &pcc);

    cb->beginComputePass(rub);
    cb->setComputePipeline(m_pipe_gravity.get());
    cb->setShaderResources(m_srb_gravity.get());
    cb->dispatch(m_workgroups, 1, 1);
    cb->endComputePass();

    return true;
}

void NBodySim2D::step(QRhiCommandBuffer* cb)
{
    // One compute pass per dispatch, so QRhi inserts the buffer barriers between them.
    auto run = [&](QRhiComputePipeline* pipe, QRhiShaderResourceBindings* srb, int groups) {
        cb->beginComputePass();
        cb->setComputePipeline(pipe);
        cb->setShaderResources(srb);
        cb->dispatch(groups, 1, 1);
        cb->endComputePass();
    };
    run(m_pipe_positions.get(), m_srb_positions.get(), m_workgroups);
    run(m_pipe_kick.get(), m_srb_kick.get(), m_workgroups);
    if (m_conserve)
        run(m_pipe_conserve.get(), m_srb_conserve.get(), 1);
}

void NBodySim2D::setConserve(bool conserve)
{
    m_conserve = conserve;
}

void NBodySim2D::release()
{
    m_pipe_gravity.reset();
    m_pipe_positions.reset();
    m_pipe_kick.reset();
    m_pipe_conserve.reset();
    m_srb_gravity.reset();
    m_srb_positions.reset();
    m_srb_kick.reset();
    m_srb_conserve.reset();
    m_params_gravity.reset();
    m_params_positions.reset();
    m_params_kick.reset();
    m_params_conserve.reset();
    m_pos.reset();
    m_vel.reset();
    m_acc.reset();
    m_pe_partial.reset();
    m_rhi = nullptr;
    m_num_points = 0;
    m_workgroups = 0;
}

QRhiBuffer* NBodySim2D::positionBuffer() const
{
    return m_pos.get();
}

QRhiBuffer* NBodySim2D::velocityBuffer() const
{
    return m_vel.get();
}

uint32_t NBodySim2D::numPoints() const
{
    return m_num_points;
}
