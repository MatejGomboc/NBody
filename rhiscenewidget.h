#ifndef RHISCENEWIDGET_H
#define RHISCENEWIDGET_H

#include <QRhiWidget>
#include <cstdint>
#include <memory>
#include "nbodyreference.h"

class QRhi;
class QRhiBuffer;
class QRhiCommandBuffer;
class QRhiGraphicsPipeline;
class QRhiShaderResourceBindings;
class NBodySim2D;

// Steps the simulation on the GPU each frame and draws the points straight from its render buffer.
class RhiSceneWidget : public QRhiWidget {
    Q_OBJECT

public:
    explicit RhiSceneWidget(QWidget* parent = nullptr);
    ~RhiSceneWidget() override;

    void configure(const NBodyParams& params, const NBodyState& state, double view_radius);
    uint64_t stepCount() const { return m_steps; }

signals:
    void errorOccurred(const QString& error_message);
    void simulationReady();

protected:
    void initialize(QRhiCommandBuffer* cb) override;
    void render(QRhiCommandBuffer* cb) override;
    void releaseResources() override;
    void wheelEvent(QWheelEvent* event) override;

private:
    QRhi* m_rhi = nullptr;
    std::unique_ptr<NBodySim2D> m_sim;
    std::unique_ptr<QRhiBuffer> m_ubuf;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    NBodyParams m_params;
    NBodyState m_state;
    double m_view_radius = 1.0;
    uint64_t m_steps = 0;
    bool m_configured = false;
};

#endif // RHISCENEWIDGET_H
