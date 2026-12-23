#include "periodic_d3q27_cuda.h"
#include "cuda_periodic_detail.cuh"

#include <cmath>
#include <limits>

namespace dpa_lbm::cuda {
namespace {
using namespace cell_ops;
using namespace detail;

constexpr std::size_t bytes_per_cell =
    2 * d3q27_size * sizeof(double) + sizeof(Moments3<double>);

std::size_t checked_cells(int nx, int ny, int nz) {
    if (nx <= 0 || ny <= 0 || nz <= 0)
        throw std::invalid_argument("CUDA D3Q27 extents must be positive");
    auto x = static_cast<std::size_t>(nx), y = static_cast<std::size_t>(ny);
    auto z = static_cast<std::size_t>(nz);
    const auto limit = std::numeric_limits<std::size_t>::max()/bytes_per_cell;
    if (x > limit/y/z)
        throw std::length_error("CUDA D3Q27 grid exceeds buffer size");
    return x*y*z;
}

double checked_omega(double tau) {
    if (!std::isfinite(tau) || tau < 0.51)
        throw std::invalid_argument("CUDA D3Q27 tau must be finite and at least 0.51");
    return 1./tau;
}

__device__ void read_cell(PopulationView<const double> f, std::size_t cell, double* fq) {
    #pragma unroll
    for (int q = 0; q < d3q27_size; ++q) fq[q] = f(q, cell);
}

__global__ void collide_d3(PopulationView<const double> f, PopulationView<double> fstar,
                           double omega) {
    for (std::size_t cell = first_thread_index(); cell < f.cells; cell += thread_stride()) {
        double fq[d3q27_size];
        read_cell(f, cell, fq);
        const auto m = moments_d3q27(fq);
        #pragma unroll
        for (int q = 0; q < d3q27_size; ++q) {
            fstar(q, cell) = bgk(fq[q], equilibrium_d3q27(m, d3q27_direction<double>(q)), omega);
        }
    }
}

__global__ void pull_d3(PopulationView<const double> fstar, PopulationView<double> f,
                        int nx, int ny, int nz) {
    const auto plane = static_cast<std::size_t>(nx)*ny;
    for (std::size_t cell = first_thread_index(); cell < f.cells; cell += thread_stride()) {
        const int x = static_cast<int>(cell % nx);
        const int y = static_cast<int>((cell % plane) / nx);
        const int z = static_cast<int>(cell / plane);
        #pragma unroll
        for (int q = 0; q < d3q27_size; ++q) {
            const auto c = d3q27_direction<double>(q);
            const auto from = static_cast<std::size_t>(wrap(x-c.x, nx))
                            + static_cast<std::size_t>(nx) * wrap(y-c.y, ny)
                            + plane * wrap(z-c.z, nz);
            f(q, cell) = fstar(q, from);
        }
    }
}

__global__ void recover_d3(PopulationView<const double> f, Moments3<double>* out) {
    for (std::size_t cell = first_thread_index(); cell < f.cells; cell += thread_stride()) {
        double fq[d3q27_size];
        read_cell(f, cell, fq);
        out[cell] = moments_d3q27(fq);
    }
}

} // namespace

struct PeriodicD3Q27::Impl {
    Impl(int x, int y, int z, double tau)
      : nx(x), ny(y), nz(z), cells(checked_cells(x,y,z)), omega(checked_omega(tau)),
        resources(cells*bytes_per_cell) {}

    void require_uploaded() const {
        if (!uploaded) throw std::logic_error("Upload CUDA D3Q27 populations first");
    }
    void wait() const { check(cudaStreamSynchronize(resources.stream), "synchronize CUDA D3Q27"); }
    std::size_t count() const { return cells*d3q27_size; }
    double* f() const { return resources.storage; }
    double* fstar() const { return f() + count(); }
    Moments3<double>* snapshot() const { return reinterpret_cast<Moments3<double>*>(fstar() + count()); }

    const int nx, ny, nz;
    const std::size_t cells;
    const double omega;
    Resources resources;
    bool uploaded = false;
};

PeriodicD3Q27::PeriodicD3Q27(int nx, int ny, int nz, double tau)
  : impl_(std::make_unique<Impl>(nx,ny,nz,tau)) {}
PeriodicD3Q27::~PeriodicD3Q27() = default;

void PeriodicD3Q27::upload(const std::vector<double>& values) {
    auto& s = *impl_;
    if (values.size() != s.count())
        throw std::invalid_argument("Expected 27 populations per CUDA D3Q27 cell");
    std::vector<double> soa(s.count());
    for (std::size_t cell=0; cell<s.cells; ++cell) {
        for (int q=0; q<d3q27_size; ++q) {
            const auto v = values[cell*d3q27_size+q];
            if (!std::isfinite(v))
                throw std::invalid_argument("CUDA D3Q27 populations must be finite");
            soa[static_cast<std::size_t>(q)*s.cells+cell] = v;
        }
    }
    const DeviceGuard guard(s.resources.device);
    s.wait();
    s.uploaded = false;
    check(cudaMemcpyAsync(s.f(), soa.data(), soa.size()*sizeof(double),
                          cudaMemcpyHostToDevice, s.resources.stream), "upload CUDA D3Q27");
    s.wait();
    s.uploaded = true;
}

void PeriodicD3Q27::step(std::size_t count) {
    auto& s = *impl_;
    s.require_uploaded();
    if (count == 0) return;
    const DeviceGuard guard(s.resources.device);
    const auto blocks = block_count(s.cells);
    for (std::size_t i=0; i<count; ++i) {
        collide_d3<<<blocks, threads_per_block, 0, s.resources.stream>>>(
            {s.f(),s.cells}, {s.fstar(),s.cells}, s.omega);
        check(cudaGetLastError(), "launch CUDA D3Q27 collision");
        pull_d3<<<blocks, threads_per_block, 0, s.resources.stream>>>(
            {s.fstar(),s.cells}, {s.f(),s.cells}, s.nx,s.ny,s.nz);
        check(cudaGetLastError(), "launch CUDA D3Q27 periodic pull");
    }
}

void PeriodicD3Q27::synchronize() const {
    const auto& s = *impl_;
    s.require_uploaded();
    const DeviceGuard guard(s.resources.device);
    s.wait();
}

std::vector<double> PeriodicD3Q27::download_populations() const {
    const auto& s = *impl_;
    s.require_uploaded();
    const DeviceGuard guard(s.resources.device);
    s.wait();
    std::vector<double> soa(s.count()), result(s.count());
    check(cudaMemcpy(soa.data(), s.f(), soa.size()*sizeof(double), cudaMemcpyDeviceToHost), "download CUDA D3Q27 populations");
    for (std::size_t cell=0; cell<s.cells; ++cell)
        for (int q=0; q<d3q27_size; ++q)
            result[cell*d3q27_size+q] = soa[static_cast<std::size_t>(q)*s.cells+cell];
    return result;
}

std::vector<cell_ops::Moments3<double>> PeriodicD3Q27::download_moments() const {
    const auto& s = *impl_;
    s.require_uploaded();
    const DeviceGuard guard(s.resources.device);
    std::vector<Moments3<double>> result(s.cells);
    recover_d3<<<block_count(s.cells), threads_per_block, 0, s.resources.stream>>>(
        {s.f(),s.cells}, s.snapshot());
    check(cudaGetLastError(), "launch CUDA D3Q27 moment recovery");
    s.wait();
    check(cudaMemcpy(result.data(), s.snapshot(), result.size()*sizeof(Moments3<double>),
                     cudaMemcpyDeviceToHost), "download CUDA D3Q27 moments");
    return result;
}
} // namespace dpa_lbm::cuda
