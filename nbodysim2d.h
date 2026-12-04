#ifndef NBODYSIM2D_H
#define NBODYSIM2D_H

#include <QString>
#include <cstdint>
#include <memory>
#include <vector>
#include "nbodyreference.h"

class QRhi;
class QRhiBuffer;
class QRhiCommandBuffer;
class QRhiComputePipeline;
class QRhiShaderResourceBindings;

// 2D N-body simulation running as Vulkan compute (QRhi) on interleaved float2 buffers.
// One step = positions (half-kick, drift, walls) -> kick (forces, half-kick, PE) -> conserve (optional).
class NBodySim2D {
public:
    NBodySim2D();
    ~NBodySim2D();

    static std::vector<float> generateRandomLocations(uint32_t num_points, float max_value);

    // Uploads the initial state and records the initial force pass into cb.
    // positions and velocities are interleaved (x, y) and must have the same, non-zero, even size.
    bool init(QRhi* rhi, QRhiCommandBuffer* cb, const NBodyParams& params,
        const std::vector<float>& positions, const std::vector<float>& velocities, QString& error_message);
    void step(QRhiCommandBuffer* cb);
    void release();

    // When enabled (default), every step projects velocities so total energy and momentum equal their
    // initial values. Disable it to observe the raw integrator.
    void setConserve(bool conserve);

    QRhiBuffer* positionBuffer() const;
    QRhiBuffer* velocityBuffer() const;
    uint32_t numPoints() const;

private:
    QRhi* m_rhi = nullptr;
    uint32_t m_num_points = 0;
    int m_workgroups = 0;
    bool m_conserve = true;
    std::unique_ptr<QRhiBuffer> m_pos;
    std::unique_ptr<QRhiBuffer> m_vel;
    std::unique_ptr<QRhiBuffer> m_acc;
    std::unique_ptr<QRhiBuffer> m_pe_partial;
    std::unique_ptr<QRhiBuffer> m_params_gravity;
    std::unique_ptr<QRhiBuffer> m_params_positions;
    std::unique_ptr<QRhiBuffer> m_params_kick;
    std::unique_ptr<QRhiBuffer> m_params_conserve;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb_gravity;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb_positions;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb_kick;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb_conserve;
    std::unique_ptr<QRhiComputePipeline> m_pipe_gravity;
    std::unique_ptr<QRhiComputePipeline> m_pipe_positions;
    std::unique_ptr<QRhiComputePipeline> m_pipe_kick;
    std::unique_ptr<QRhiComputePipeline> m_pipe_conserve;
};

#endif // NBODYSIM2D_H
