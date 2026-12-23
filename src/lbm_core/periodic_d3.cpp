#include "periodic_d3.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace dpa_lbm {
namespace {
using namespace cell_ops;

double check_parameters(int nx, int ny, int nz, double tau) {
    if (nx <= 0 || ny <= 0 || nz <= 0)
        throw std::invalid_argument("D3 extents must be positive");
    if (!std::isfinite(tau) || tau < 0.51)
        throw std::invalid_argument("D3 tau must be finite and at least 0.51");
    return 1.0/tau;
}
} // namespace

template<int Q>
PeriodicD3<Q>::PeriodicD3(int nx, int ny, int nz, double tau)
    : nx_(nx), ny_(ny), nz_(nz), omega_(check_parameters(nx, ny, nz, tau)),
      f_(Q, nx, ny, nz), fstar_(Q, nx, ny, nz) {}

template<int Q>
void PeriodicD3<Q>::require_uploaded() const {
    if (!uploaded_) throw std::logic_error("Upload D3 populations first");
}

template<int Q>
void PeriodicD3<Q>::upload(const std::vector<double>& values) {
    if (values.size() != f_.size() ||
        !std::all_of(values.begin(), values.end(), [](double f) { return std::isfinite(f); }))
        throw std::invalid_argument("Expected exactly Q finite populations per D3 cell");
    std::copy(values.begin(), values.end(), f_.begin());
    uploaded_ = true;
}

template<int Q>
void PeriodicD3<Q>::step(std::size_t count) {
    require_uploaded();
    auto* f = f_.data();
    auto* fstar = fstar_.data();
    const auto nx = static_cast<std::size_t>(nx_);
    const auto plane = nx * static_cast<std::size_t>(ny_);
    const auto cells = f_.size() / Q;
    for (std::size_t step = 0; step < count; ++step) {
        #pragma omp parallel for
        for (std::size_t cell = 0; cell < cells; ++cell) {
            const auto base = cell*Q;
            const auto m = moments_d3<Q>(f + base);
            for (int q = 0; q < Q; ++q)
                fstar[base + q] = bgk(f[base + q],
                    equilibrium_d3(m, d3_direction<Q, double>(q)), omega_);
        }
        #pragma omp parallel for
        for (std::size_t cell = 0; cell < cells; ++cell) {
            const int x = static_cast<int>(cell % nx);
            const int y = static_cast<int>((cell % plane) / nx);
            const int z = static_cast<int>(cell / plane);
            for (int q = 0; q < Q; ++q) {
                const auto c = d3_direction<Q, double>(q);
                const auto src = static_cast<std::size_t>(wrap(x-c.x, nx_))
                               + nx * static_cast<std::size_t>(wrap(y-c.y, ny_))
                               + plane * static_cast<std::size_t>(wrap(z-c.z, nz_));
                f[cell*Q + q] = fstar[src*Q + q];
            }
        }
    }
}

template<int Q>
std::vector<double> PeriodicD3<Q>::download_populations() const {
    require_uploaded();
    return {f_.begin(), f_.end()};
}

template<int Q>
std::vector<cell_ops::Moments3<double>> PeriodicD3<Q>::download_moments() const {
    require_uploaded();
    std::vector<Moments3<double>> result(f_.size()/Q);
    #pragma omp parallel for
    for (std::size_t cell = 0; cell < result.size(); ++cell)
        result[cell] = moments_d3<Q>(f_.data() + cell*Q);
    return result;
}
template class PeriodicD3<19>;
template class PeriodicD3<27>;

} // namespace dpa_lbm
