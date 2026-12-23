#pragma once

#include "d3q27_cell_ops.h"
#include "nd_vector.h"

#include <cstddef>
#include <vector>

namespace dpa_lbm {

// Unforced periodic BGK in lattice units. CPU ordering is q + 27*cell,
// cell = x + nx*(y + ny*z). Initialization and snapshots are explicit.
class PeriodicD3Q27 {
public:
    PeriodicD3Q27(int nx, int ny, int nz, double tau);

    void upload(const std::vector<double>& populations);
    void step(std::size_t count = 1);
    std::vector<double> download_populations() const;
    std::vector<cell_ops::Moments3<double>> download_moments() const;

private:
    void require_uploaded() const;
    int nx_, ny_, nz_;
    double omega_;
    ArrayND<double, 4> f_, fstar_;
    bool uploaded_ = false;
};

} // namespace dpa_lbm
