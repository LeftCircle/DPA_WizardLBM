#pragma once

#include "lbm_core/d3_cell_ops.h"

#include <cstddef>
#include <memory>
#include <vector>

namespace dpa_lbm::cuda {

// Shared runtime probe; false when the driver cannot enumerate a CUDA GPU.
bool device_available() noexcept;

// Unforced periodic BGK, FP64. Public population order matches the CPU
// solver; device populations remain direction-major between steps.
// Each instance has its own stream and buffers, on the current device.
template<int Q>
class PeriodicD3 {
    static_assert(Q == 19 || Q == 27, "Unsupported 3D stencil");
public:
    PeriodicD3(int nx, int ny, int nz, double tau);
    ~PeriodicD3();
    PeriodicD3(const PeriodicD3&) = delete;
    PeriodicD3& operator=(const PeriodicD3&) = delete;

    void upload(const std::vector<double>& populations);
    // Enqueue steps; synchronize or download to detect runtime errors.
    void step(std::size_t count = 1);
    void synchronize() const;
    std::vector<double> download_populations() const;
    std::vector<cell_ops::Moments3<double>> download_moments() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

using PeriodicD3Q19 = PeriodicD3<19>;
using PeriodicD3Q27 = PeriodicD3<27>;

extern template class PeriodicD3<19>;
extern template class PeriodicD3<27>;

} // namespace dpa_lbm::cuda
