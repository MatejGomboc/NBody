#include <QWheelEvent>
#include <rhi/qrhi.h>
#include <rhi/qshader.h>
#include <cmath>
#include "rhiscenewidget.h"
#include "nbodysim2d.h"
#include "shaderloader.h"

RhiSceneWidget::RhiSceneWidget(QWidget* parent) :
    QRhiWidget(parent)
{
    setApi(QRhiWidget::Api::Vulkan);
}

RhiSceneWidget::~RhiSceneWidget()
{
    releaseResources();
}

void RhiSceneWidget::configure(const NBodyParams& params, const NBodyState& state, double view_radius)
{
    m_params = params;
    m_state = state;
    m_view_radius = view_radius;
    m_configured = true;
    update();
}

void RhiSceneWidget::wheelEvent(QWheelEvent* event)
{
    m_view_radius *= std::pow(0.999, event->angleDelta().y());
    event->accept();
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
    QString error;
    if (!m_sim->init(m_rhi, cb, m_params, m_state, error)) {
        emit errorOccurred(error);
        return;
    }

    m_ubuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    if (!m_ubuf->create()) {
        emit errorOccurred(QStringLiteral("Cannot create uniform buffer."));
        return;
    }

    m_srb.reset(m_rhi->newShaderResourceBindings());
    m_srb->setBindings({
        QRhiShaderResourceBinding::bufferLoad(0, QRhiShaderResourceBinding::VertexStage, m_sim->renderBuffer()),
        QRhiShaderResourceBinding::uniformBuffer(1, QRhiShaderResourceBinding::VertexStage, m_ubuf.get()),
    });
    if (!m_srb->create()) {
        emit errorOccurred(QStringLiteral("Cannot create shader resource bindings."));
        return;
    }

    const QShader vs = loadSpirvShader(QStringLiteral("points_vert.spv"), QShader::VertexStage, error);
    const QShader fs = vs.isValid() ? loadSpirvShader(QStringLiteral("points_frag.spv"), QShader::FragmentStage, error) : QShader();
    if (!vs.isValid() || !fs.isValid()) {
        emit errorOccurred(error);
        return;
    }

    m_pipeline.reset(m_rhi->newGraphicsPipeline());
    QRhiGraphicsPipeline::TargetBlend blend; // additive, so dense regions glow
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::One;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::One;
    m_pipeline->setTargetBlends({ blend });
    m_pipeline->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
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
    ++m_steps;

    QRhiResourceUpdateBatch* rub = m_rhi->nextResourceUpdateBatch();
    const QSize out = colorTexture()->pixelSize();
    const float w = static_cast<float>(out.width());
    const float h = static_cast<float>(out.height());
    const float r = static_cast<float>(m_view_radius);
    const float x_scale = w > h ? h / w / r : 1.0f / r;
    const float y_scale = h > w ? w / h / r : 1.0f / r;
    const float ubo[6] = { x_scale, y_scale, 2.0f / w, 2.0f / h, 2.0f, 0.0f };
    rub->updateDynamicBuffer(m_ubuf.get(), 0, sizeof(ubo), ubo);

    cb->beginPass(renderTarget(), QColor(Qt::black), QRhiDepthStencilClearValue(1.0f, 0), rub);
    cb->setGraphicsPipeline(m_pipeline.get());
    cb->setViewport(QRhiViewport(0.0f, 0.0f, w, h));
    cb->setShaderResources(m_srb.get());
    cb->draw(6u * m_sim->numPoints());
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
