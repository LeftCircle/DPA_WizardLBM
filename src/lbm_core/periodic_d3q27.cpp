#include "periodic_d3q27.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace dpa_lbm {
namespace {
using namespace cell_ops;

double check_parameters(int nx, int ny, int nz, double tau) {
    if (nx <= 0 || ny <= 0 || nz <= 0)
        throw std::invalid_argument("D3Q27 extents must be positive");
    if (!std::isfinite(tau) || tau < 0.51)
        throw std::invalid_argument("D3Q27 tau must be finite and at least 0.51");
    return 1.0/tau;
}
} // namespace

PeriodicD3Q27::PeriodicD3Q27(int nx, int ny, int nz, double tau)
    : nx_(nx), ny_(ny), nz_(nz), omega_(check_parameters(nx, ny, nz, tau)),
      f_(d3q27_size, nx, ny, nz), fstar_(d3q27_size, nx, ny, nz) {}

void PeriodicD3Q27::require_uploaded() const {
    if (!uploaded_) throw std::logic_error("Upload D3Q27 populations first");
}

void PeriodicD3Q27::upload(const std::vector<double>& values) {
    if (values.size() != f_.size() ||
        !std::all_of(values.begin(), values.end(), [](double f) { return std::isfinite(f); }))
        throw std::invalid_argument("Expected exactly 27 finite populations per D3Q27 cell");
    std::copy(values.begin(), values.end(), f_.begin());
    uploaded_ = true;
}

void PeriodicD3Q27::step(std::size_t count) {
    require_uploaded();
    auto* f = f_.data();
    auto* fstar = fstar_.data();
    const auto nx = static_cast<std::size_t>(nx_);
    const auto plane = nx * static_cast<std::size_t>(ny_);
    const auto cells = f_.size() / d3q27_size;
    for (std::size_t step = 0; step < count; ++step) {
        #pragma omp parallel for
        for (std::size_t cell = 0; cell < cells; ++cell) {
            const auto base = cell*d3q27_size;
            const auto m = moments_d3q27(f + base);
            for (int q = 0; q < d3q27_size; ++q)
                fstar[base + q] = bgk(f[base + q],
                    equilibrium_d3q27(m, d3q27_direction<double>(q)), omega_);
        }
        #pragma omp parallel for
        for (std::size_t cell = 0; cell < cells; ++cell) {
            const int x = static_cast<int>(cell % nx);
            const int y = static_cast<int>((cell % plane) / nx);
            const int z = static_cast<int>(cell / plane);
            for (int q = 0; q < d3q27_size; ++q) {
                const auto c = d3q27_direction<double>(q);
                const auto src = static_cast<std::size_t>(wrap(x-c.x, nx_))
                               + nx * static_cast<std::size_t>(wrap(y-c.y, ny_))
                               + plane * static_cast<std::size_t>(wrap(z-c.z, nz_));
                f[cell*d3q27_size + q] = fstar[src*d3q27_size + q];
            }
        }
    }
}

std::vector<double> PeriodicD3Q27::download_populations() const {
    require_uploaded();
    return {f_.begin(), f_.end()};
}

std::vector<cell_ops::Moments3<double>> PeriodicD3Q27::download_moments() const {
    require_uploaded();
    std::vector<Moments3<double>> result(f_.size()/d3q27_size);
    #pragma omp parallel for
    for (std::size_t cell = 0; cell < result.size(); ++cell)
        result[cell] = moments_d3q27(f_.data() + cell*d3q27_size);
    return result;
}
} // namespace dpa_lbm
