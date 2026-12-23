#pragma once

#include "lbm_core/d3q27_cell_ops.h"

#include <cstddef>
#include <memory>
#include <vector>

namespace dpa_lbm::cuda {

// Shared runtime probe; false when the driver cannot enumerate a CUDA GPU.
bool device_available() noexcept;

// Unforced periodic BGK, FP64. Public population order matches the CPU
// solver; device populations remain direction-major between steps.
// Each instance has its own stream and buffers, on the current device.
class PeriodicD3Q27 {
public:
    PeriodicD3Q27(int nx, int ny, int nz, double tau);
    ~PeriodicD3Q27();
    PeriodicD3Q27(const PeriodicD3Q27&) = delete;
    PeriodicD3Q27& operator=(const PeriodicD3Q27&) = delete;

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

} // namespace dpa_lbm::cuda
