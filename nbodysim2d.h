#ifndef NBODYSIM2D_H
#define NBODYSIM2D_H

#include <QString>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>
#include "nbodyreference.h"

class QRhi;
class QRhiBuffer;
class QRhiCommandBuffer;
class QRhiComputePipeline;
class QRhiShaderResourceBindings;

// 2D N-body simulation as Vulkan compute (QRhi), double precision, with an energy- and
// momentum-conserving implicit (discrete-gradient) step and 128-bit fixed-point velocities.
//
// One step = predict -> iterate x K (ping-pong) -> commit. diagnostics() records a pass that fills
// diagnosticsBuffer() with per-point kinetic and potential energy and angular momentum.
class NBodySim2D {
public:
    NBodySim2D();
    ~NBodySim2D();

    bool init(QRhi* rhi, QRhiCommandBuffer* cb, const NBodyParams& params, const NBodyState& state, QString& error_message);
    // Starts from an exact saved state: positions, 128-bit velocities in units of quantum, and the
    // previous step's mean acceleration (the predictor's input). init() calls it.
    bool initExact(QRhi* rhi, QRhiCommandBuffer* cb, const NBodyParams& params, double quantum,
                   const std::vector<double>& pos, const std::vector<Vel128>& vel, const std::vector<double>& acc,
                   QString& error_message);
    void step(QRhiCommandBuffer* cb);
    void diagnostics(QRhiCommandBuffer* cb);
    void release();

    uint32_t numPoints() const { return m_num_points; }
    double velocityQuantum() const { return m_quantum; }
    const NBodyParams& params() const { return m_params; }

    QRhiBuffer* renderBuffer() const { return m_render.get(); }       // float2 per point
    QRhiBuffer* positionBuffer() const { return m_pos.get(); }        // double2 per point
    QRhiBuffer* velocityBuffer() const { return m_vel.get(); }        // Vel128 per point
    QRhiBuffer* accelerationBuffer() const { return m_acc.get(); }   // double2 per point: last step's mean acceleration
    QRhiBuffer* residualBuffer() const { return m_residual.get(); }   // double per point: last iteration's |dx'|
    QRhiBuffer* diagnosticsBuffer() const { return m_diag.get(); }    // 4 doubles per point: KE, PE, Lz, 0
    QRhiBuffer* flagsBuffer() const { return m_flags.get(); }         // uint per iteration: != 0 if it moved x'

    static constexpr uint32_t MAX_ITERATIONS = 32; // MAX_ITERATIONS in shaders/common.slang
    static constexpr uint32_t OVERFLOW_FLAG = MAX_ITERATIONS; // index in flagsBuffer()
    static constexpr uint32_t NUM_FLAGS = MAX_ITERATIONS + 1;

private:
    enum Pipe { Predict, IterateAB, IterateBA, CommitA, CommitB, Diagnostics, PipeCount };

    QRhi* m_rhi = nullptr;
    NBodyParams m_params;
    double m_quantum = 0.0;
    uint32_t m_num_points = 0;
    int m_workgroups = 0;
    std::unique_ptr<QRhiBuffer> m_pos;
    std::unique_ptr<QRhiBuffer> m_vel;
    std::unique_ptr<QRhiBuffer> m_acc;
    std::unique_ptr<QRhiBuffer> m_pos_a;
    std::unique_ptr<QRhiBuffer> m_pos_b;
    std::unique_ptr<QRhiBuffer> m_vel_new;
    std::unique_ptr<QRhiBuffer> m_residual;
    std::unique_ptr<QRhiBuffer> m_render;
    std::unique_ptr<QRhiBuffer> m_diag;
    std::unique_ptr<QRhiBuffer> m_params_buf;
    std::unique_ptr<QRhiBuffer> m_flags;
    std::unique_ptr<QRhiBuffer> m_iter_buf;
    quint32 m_iter_stride = 0;
    std::array<std::unique_ptr<QRhiShaderResourceBindings>, PipeCount> m_srb;
    std::array<std::unique_ptr<QRhiComputePipeline>, PipeCount> m_pipe;
};

#endif // NBODYSIM2D_H
