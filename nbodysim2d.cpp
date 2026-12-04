#include <QByteArray>
#include <QCoreApplication>
#include <QFile>
#include <QShader>
#include <QString>
#include <cmath>
#include <random>
#include <algorithm>
#include <functional>
#include <rhi/qrhi.h>
#include "nbodysim2d.h"

namespace {

struct ParamsGravity { float attr; float rad; uint32_t n; float pad; };
struct ParamsPositions { float dt; float maxPos; float maxVel; uint32_t n; };
struct ParamsKick { float dt; float maxVel; float attr; float rad; uint32_t n; };
struct ParamsConserve { float attr; float rad; float targetEnergy; uint32_t n; uint32_t gw; float meanX; float meanY; };

QString shaderDirPath()
{
    const QByteArray env = qgetenv("NBODY_SHADER_DIR");
    if (!env.isEmpty())
        return QString::fromLocal8Bit(env);
    return QCoreApplication::applicationDirPath() + QStringLiteral("/shaders");
}

QShader loadSpirvShader(const QString& file_name, QShader::Stage stage, std::string& error_message)
{
    QFile f(shaderDirPath() + QLatin1Char('/') + file_name);
    if (!f.open(QIODevice::ReadOnly)) {
        error_message = "Cannot open shader file " + file_name.toStdString();
        return QShader();
    }
    const QByteArray data = f.readAll();
    QShader shader;
    shader.setStage(stage);
    shader.setShader(QShaderKey(QShader::SpirvShader, QShader::StandardShader), QShaderCode(data));
    if (!shader.isValid())
        error_message = "Invalid SPIR-V shader " + file_name.toStdString();
    return shader;
}

}

NBodySim2D::NBodySim2D() = default;
NBodySim2D::~NBodySim2D() = default;

std::vector<float> NBodySim2D::generateRandomLocations(uint32_t num_points, float max_value)
{
    std::vector<float> vertices_data(num_points * 2);
    std::random_device rand_device;
    std::seed_seq rand_seed{ rand_device(), rand_device(), rand_device(), rand_device(), rand_device() };
    std::mt19937 rand_gen(rand_seed);
    std::uniform_real_distribution<float> rand_dist(-max_value, max_value);
    std::generate(vertices_data.begin(), vertices_data.end(), std::bind(rand_dist, rand_gen));
    return vertices_data;
}

bool NBodySim2D::init(QRhi* rhi, QRhiCommandBuffer* cb, uint32_t num_points, float attraction, float radius,
    float time_step, float max_pos, float max_vel, float max_start_vel, std::string& error_message)
{
    if (num_points == 0) {
        error_message = "Number of points must be positive.";
        return false;
    }

    m_rhi = rhi;
    m_num_points = num_points;
    m_workgroups = static_cast<int>((num_points + 127) / 128);
    const quint32 buf_size = num_points * 2 * sizeof(float);

    auto newStorage = [&](quint32 size) {
        auto b = std::unique_ptr<QRhiBuffer>(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::StorageBuffer, size));
        if (!b->create()) {
            error_message = "Cannot create storage buffer.";
            return std::unique_ptr<QRhiBuffer>();
        }
        return b;
    };
    auto newUniform = [&]() {
        auto b = std::unique_ptr<QRhiBuffer>(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::UniformBuffer, 64));
        if (!b->create()) {
            error_message = "Cannot create uniform buffer.";
            return std::unique_ptr<QRhiBuffer>();
        }
        return b;
    };

    m_pos = newStorage(buf_size);
    m_vel = newStorage(buf_size);
    m_acc = newStorage(buf_size);
    m_pe_partial = newStorage(static_cast<quint32>(m_workgroups) * 128 * sizeof(float));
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

    m_srb_gravity.reset(rhi->newShaderResourceBindings());
    m_srb_gravity->setBindings({
        QRhiShaderResourceBinding::storageBuffer(0, QRhiShaderResourceBinding::ComputeStage, m_pos.get()),
        QRhiShaderResourceBinding::storageBuffer(2, QRhiShaderResourceBinding::ComputeStage, m_acc.get()),
        QRhiShaderResourceBinding::uniformBuffer(3, QRhiShaderResourceBinding::ComputeStage, m_params_gravity.get()),
    });
    if (!m_srb_gravity->create()) { error_message = "Cannot create shader resource bindings (gravity)."; return false; }

    m_srb_positions.reset(rhi->newShaderResourceBindings());
    m_srb_positions->setBindings({
        QRhiShaderResourceBinding::storageBuffer(0, QRhiShaderResourceBinding::ComputeStage, m_pos.get()),
        QRhiShaderResourceBinding::storageBuffer(1, QRhiShaderResourceBinding::ComputeStage, m_vel.get()),
        QRhiShaderResourceBinding::storageBuffer(2, QRhiShaderResourceBinding::ComputeStage, m_acc.get()),
        QRhiShaderResourceBinding::uniformBuffer(3, QRhiShaderResourceBinding::ComputeStage, m_params_positions.get()),
    });
    if (!m_srb_positions->create()) { error_message = "Cannot create shader resource bindings (positions)."; return false; }

    m_srb_kick.reset(rhi->newShaderResourceBindings());
    m_srb_kick->setBindings({
        QRhiShaderResourceBinding::storageBuffer(0, QRhiShaderResourceBinding::ComputeStage, m_pos.get()),
        QRhiShaderResourceBinding::storageBuffer(1, QRhiShaderResourceBinding::ComputeStage, m_vel.get()),
        QRhiShaderResourceBinding::uniformBuffer(3, QRhiShaderResourceBinding::ComputeStage, m_params_kick.get()),
        QRhiShaderResourceBinding::storageBuffer(4, QRhiShaderResourceBinding::ComputeStage, m_pe_partial.get()),
    });
    if (!m_srb_kick->create()) { error_message = "Cannot create shader resource bindings (kick)."; return false; }

    m_srb_conserve.reset(rhi->newShaderResourceBindings());
    m_srb_conserve->setBindings({
        QRhiShaderResourceBinding::storageBuffer(1, QRhiShaderResourceBinding::ComputeStage, m_vel.get()),
        QRhiShaderResourceBinding::uniformBuffer(3, QRhiShaderResourceBinding::ComputeStage, m_params_conserve.get()),
        QRhiShaderResourceBinding::storageBuffer(4, QRhiShaderResourceBinding::ComputeStage, m_pe_partial.get()),
    });
    if (!m_srb_conserve->create()) { error_message = "Cannot create shader resource bindings (conserve)."; return false; }

    auto newPipeline = [&](const QShader& shader, QRhiShaderResourceBindings* srb, std::unique_ptr<QRhiComputePipeline>& pipe) {
        pipe.reset(rhi->newComputePipeline());
        pipe->setShaderStages({ { QRhiShaderStage::Compute, shader } });
        pipe->setShaderResourceBindings(srb);
        if (!pipe->create()) {
            error_message = "Cannot create compute pipeline.";
            return false;
        }
        return true;
    };
    if (!newPipeline(shader_gravity, m_srb_gravity.get(), m_pipe_gravity)) return false;
    if (!newPipeline(shader_positions, m_srb_positions.get(), m_pipe_positions)) return false;
    if (!newPipeline(shader_kick, m_srb_kick.get(), m_pipe_kick)) return false;
    if (!newPipeline(shader_conserve, m_srb_conserve.get(), m_pipe_conserve)) return false;

    const std::vector<float> positions = generateRandomLocations(num_points, max_pos);
    const std::vector<float> velocities = generateRandomLocations(num_points, max_start_vel);
    const ParamsGravity pcg{ attraction, radius, num_points, 0.0f };
    const ParamsPositions pcp{ time_step, max_pos, max_vel, num_points };
    const ParamsKick pck{ time_step, max_vel, attraction, radius, num_points };

    double ke0 = 0.0;
    double pe0 = 0.0;
    double px0 = 0.0;
    double py0 = 0.0;
    for (uint32_t i = 0; i < num_points; ++i) {
        const double vx = velocities[2 * i];
        const double vy = velocities[2 * i + 1];
        ke0 += 0.5 * (vx * vx + vy * vy);
        px0 += vx;
        py0 += vy;
    }
    for (uint32_t i = 0; i < num_points; ++i) {
        for (uint32_t j = i + 1; j < num_points; ++j) {
            const double dx = static_cast<double>(positions[2 * j]) - positions[2 * i];
            const double dy = static_cast<double>(positions[2 * j + 1]) - positions[2 * i + 1];
            const double dist = std::hypot(dx, dy);
            if (dist > radius)
                pe0 -= static_cast<double>(attraction) / dist;
        }
    }
    const ParamsConserve pcc{ attraction, radius, static_cast<float>(ke0 + pe0), num_points,
        static_cast<uint32_t>(m_workgroups) * 128, static_cast<float>(px0 / num_points), static_cast<float>(py0 / num_points) };

    QRhiResourceUpdateBatch* rub = rhi->nextResourceUpdateBatch();
    rub->uploadStaticBuffer(m_pos.get(), positions.data());
    rub->uploadStaticBuffer(m_vel.get(), velocities.data());
    rub->uploadStaticBuffer(m_params_gravity.get(), 0, sizeof(pcg), &pcg);
    rub->uploadStaticBuffer(m_params_positions.get(), 0, sizeof(pcp), &pcp);
    rub->uploadStaticBuffer(m_params_kick.get(), 0, sizeof(pck), &pck);
    rub->uploadStaticBuffer(m_params_conserve.get(), 0, sizeof(pcc), &pcc);
    cb->resourceUpdate(rub);

    cb->beginComputePass();
    cb->setComputePipeline(m_pipe_gravity.get());
    cb->setShaderResources(m_srb_gravity.get());
    cb->dispatch(m_workgroups, 1, 1);
    cb->endComputePass();

    return true;
}

void NBodySim2D::step(QRhiCommandBuffer* cb)
{
    auto run = [&](QRhiComputePipeline* pipe, QRhiShaderResourceBindings* srb) {
        cb->beginComputePass();
        cb->setComputePipeline(pipe);
        cb->setShaderResources(srb);
        cb->dispatch(m_workgroups, 1, 1);
        cb->endComputePass();
    };
    run(m_pipe_positions.get(), m_srb_positions.get());
    run(m_pipe_kick.get(), m_srb_kick.get());
    cb->beginComputePass();
    cb->setComputePipeline(m_pipe_conserve.get());
    cb->setShaderResources(m_srb_conserve.get());
    cb->dispatch(1, 1, 1);
    cb->endComputePass();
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

uint32_t NBodySim2D::numPoints() const
{
    return m_num_points;
}
