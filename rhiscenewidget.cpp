#include <QByteArray>
#include <QCoreApplication>
#include <QFile>
#include <QShader>
#include <QString>
#include <rhi/qrhi.h>
#include "rhiscenewidget.h"
#include "nbodysim2d.h"

namespace {

QString shaderDirPath()
{
    const QByteArray env = qgetenv("NBODY_SHADER_DIR");
    if (!env.isEmpty())
        return QString::fromLocal8Bit(env);
    return QCoreApplication::applicationDirPath() + QStringLiteral("/shaders");
}

QShader loadSpirvShader(const QString& file_name, QShader::Stage stage, QString& error_message)
{
    QFile f(shaderDirPath() + QLatin1Char('/') + file_name);
    if (!f.open(QIODevice::ReadOnly)) {
        error_message = QStringLiteral("Cannot open shader file %1").arg(file_name);
        return QShader();
    }
    const QByteArray data = f.readAll();
    QShader shader;
    shader.setStage(stage);
    shader.setShader(QShaderKey(QShader::SpirvShader, QShader::StandardShader), QShaderCode(data));
    if (!shader.isValid())
        error_message = QStringLiteral("Invalid SPIR-V shader %1").arg(file_name);
    return shader;
}

}

RhiSceneWidget::RhiSceneWidget(QWidget* parent) :
    QRhiWidget(parent)
{
    setApi(QRhiWidget::Api::Vulkan);
}

RhiSceneWidget::~RhiSceneWidget()
{
    releaseResources();
}

bool RhiSceneWidget::configure(uint32_t num_points, float attraction, float radius, float time_step,
    float max_pos, float max_vel, float max_start_vel, float zoom, QString& error_message)
{
    if (num_points == 0 || num_points > NBodySim2D::MAX_POINTS) {
        error_message = QStringLiteral("Number of points must be in [1, %1].").arg(NBodySim2D::MAX_POINTS);
        return false;
    }
    m_num_points = num_points;
    m_attraction = attraction;
    m_radius = radius;
    m_time_step = time_step;
    m_max_pos = max_pos;
    m_max_vel = max_vel;
    m_max_start_vel = max_start_vel;
    m_zoom = zoom;
    m_configured = true;
    update();
    return true;
}

void RhiSceneWidget::setZoom(float zoom)
{
    m_zoom = zoom;
}

void RhiSceneWidget::initialize(QRhiCommandBuffer* cb)
{
    if (m_rhi != rhi()) {
        releaseResources();
        m_rhi = rhi();
    }

    if (!m_configured || m_sim)
        return;

    m_sim = std::make_unique<NBodySim2D>();
    std::string sim_error;
    if (!m_sim->init(m_rhi, cb, m_num_points, m_attraction, m_radius, m_time_step,
            m_max_pos, m_max_vel, m_max_start_vel, sim_error)) {
        emit errorOccurred(QString::fromStdString(sim_error));
        return;
    }

    m_ubuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 64));
    if (!m_ubuf->create()) {
        emit errorOccurred(QStringLiteral("Cannot create uniform buffer."));
        return;
    }

    m_srb.reset(m_rhi->newShaderResourceBindings());
    m_srb->setBindings({
        QRhiShaderResourceBinding::storageBuffer(0, QRhiShaderResourceBinding::VertexStage, m_sim->positionBuffer()),
        QRhiShaderResourceBinding::uniformBuffer(1, QRhiShaderResourceBinding::VertexStage, m_ubuf.get()),
    });
    if (!m_srb->create()) {
        emit errorOccurred(QStringLiteral("Cannot create shader resource bindings."));
        return;
    }

    QString shader_error;
    const QShader vs = loadSpirvShader(QStringLiteral("points_vert.spv"), QShader::VertexStage, shader_error);
    if (!vs.isValid()) {
        emit errorOccurred(shader_error);
        return;
    }
    const QShader fs = loadSpirvShader(QStringLiteral("points_frag.spv"), QShader::FragmentStage, shader_error);
    if (!fs.isValid()) {
        emit errorOccurred(shader_error);
        return;
    }

    m_pipeline.reset(m_rhi->newGraphicsPipeline());
    m_pipeline->setShaderStages({
        { QRhiShaderStage::Vertex, vs },
        { QRhiShaderStage::Fragment, fs },
    });
    m_pipeline->setVertexInputLayout(QRhiVertexInputLayout());
    m_pipeline->setShaderResourceBindings(m_srb.get());
    m_pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    if (!m_pipeline->create()) {
        emit errorOccurred(QStringLiteral("Cannot create graphics pipeline."));
        return;
    }

    emit simulationReady();
}

void RhiSceneWidget::render(QRhiCommandBuffer* cb)
{
    if (!m_sim || !m_pipeline)
        return;

    m_sim->step(cb);

    QRhiResourceUpdateBatch* rub = m_rhi->nextResourceUpdateBatch();
    const QSize out = colorTexture()->pixelSize();
    const float w = static_cast<float>(out.width());
    const float h = static_cast<float>(out.height());
    const float x_scale = w > h ? h / w / m_zoom : 1.0f / m_zoom;
    const float y_scale = h > w ? w / h / m_zoom : 1.0f / m_zoom;
    const float ubo[6] = { x_scale, y_scale, 2.0f / w, 2.0f / h, 2.0f, 0.0f };
    rub->updateDynamicBuffer(m_ubuf.get(), 0, sizeof(ubo), ubo);

    cb->beginPass(renderTarget(), QColor(Qt::black), QRhiDepthStencilClearValue(1.0f, 0), rub);
    cb->setGraphicsPipeline(m_pipeline.get());
    cb->setViewport(QRhiViewport(0.0f, 0.0f, w, h));
    cb->setShaderResources(m_srb.get());
    cb->draw(6u * m_num_points);
    cb->endPass();
}

void RhiSceneWidget::releaseResources()
{
    m_pipeline.reset();
    m_srb.reset();
    m_ubuf.reset();
    if (m_sim)
        m_sim->release();
    m_sim.reset();
    m_rhi = nullptr;
}
