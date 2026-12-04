#ifndef NBODYSIM2D_H
#define NBODYSIM2D_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class QRhi;
class QRhiBuffer;
class QRhiCommandBuffer;
class QRhiComputePipeline;
class QRhiShaderResourceBindings;

class NBodySim2D {
public:
    static constexpr uint32_t MAX_POINTS = 100;

    NBodySim2D();
    ~NBodySim2D();

    static std::vector<float> generateRandomLocations(uint32_t num_points, float max_value);

    bool init(QRhi* rhi, QRhiCommandBuffer* cb, uint32_t num_points, float attraction, float radius,
        float time_step, float max_pos, float max_vel, float max_start_vel, std::string& error_message);
    void step(QRhiCommandBuffer* cb);
    void release();

    QRhiBuffer* positionBuffer() const;
    uint32_t numPoints() const;

private:
    QRhi* m_rhi = nullptr;
    uint32_t m_num_points = 0;
    int m_workgroups = 0;
    std::unique_ptr<QRhiBuffer> m_pos;
    std::unique_ptr<QRhiBuffer> m_vel;
    std::unique_ptr<QRhiBuffer> m_acc;
    std::unique_ptr<QRhiBuffer> m_params_gravity;
    std::unique_ptr<QRhiBuffer> m_params_positions;
    std::unique_ptr<QRhiBuffer> m_params_velocities;
    std::unique_ptr<QRhiBuffer> m_params_conserve;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb_gravity;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb_positions;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb_velocities;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb_conserve;
    std::unique_ptr<QRhiComputePipeline> m_pipe_gravity;
    std::unique_ptr<QRhiComputePipeline> m_pipe_positions;
    std::unique_ptr<QRhiComputePipeline> m_pipe_velocities;
    std::unique_ptr<QRhiComputePipeline> m_pipe_conserve;
};

#endif // NBODYSIM2D_H
