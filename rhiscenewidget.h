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

class RhiSceneWidget : public QRhiWidget {
    Q_OBJECT

public:
    explicit RhiSceneWidget(QWidget* parent = nullptr);
    ~RhiSceneWidget() override;

    bool configure(uint32_t num_points, const NBodyParams& params, float max_start_pos, float max_start_vel,
        float zoom, QString& error_message);
    void setZoom(float zoom);

signals:
    void errorOccurred(const QString& error_message);
    void simulationReady();

protected:
    void initialize(QRhiCommandBuffer* cb) override;
    void render(QRhiCommandBuffer* cb) override;
    void releaseResources() override;

private:
    QRhi* m_rhi = nullptr;
    std::unique_ptr<NBodySim2D> m_sim;
    std::unique_ptr<QRhiBuffer> m_ubuf;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    uint32_t m_num_points = 0;
    NBodyParams m_params;
    float m_max_start_pos = 0.0f;
    float m_max_start_vel = 0.0f;
    float m_zoom = 1.0f;
    bool m_configured = false;
};

#endif // RHISCENEWIDGET_H
