#pragma once

#include "d3_cell_ops.h"
#include "nd_vector.h"

#include <cstddef>
#include <vector>

namespace dpa_lbm {

// Unforced periodic BGK in lattice units. CPU ordering is q + Q*cell,
// cell = x + nx*(y + ny*z). Initialization and snapshots are explicit.
template<int Q>
class PeriodicD3 {
    static_assert(Q == 19 || Q == 27, "Unsupported 3D stencil");
public:
    PeriodicD3(int nx, int ny, int nz, double tau);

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

using PeriodicD3Q19 = PeriodicD3<19>;
using PeriodicD3Q27 = PeriodicD3<27>;

extern template class PeriodicD3<19>;
extern template class PeriodicD3<27>;

} // namespace dpa_lbm
