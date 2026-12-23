#include "periodic_d3_cuda.h"
#include "cuda_periodic_detail.cuh"

#include <cmath>
#include <limits>

namespace dpa_lbm::cuda {
namespace {
using namespace cell_ops;
using namespace detail;

template<int Q>
constexpr std::size_t bytes_per_cell =
    2 * Q * sizeof(double) + sizeof(Moments3<double>);

template<int Q>
std::size_t checked_cells(int nx, int ny, int nz) {
    if (nx <= 0 || ny <= 0 || nz <= 0)
        throw std::invalid_argument("CUDA D3 extents must be positive");
    auto x = static_cast<std::size_t>(nx), y = static_cast<std::size_t>(ny);
    auto z = static_cast<std::size_t>(nz);
    const auto limit = std::numeric_limits<std::size_t>::max()/bytes_per_cell<Q>;
    if (x > limit/y/z)
        throw std::length_error("CUDA D3 grid exceeds buffer size");
    return x*y*z;
}

double checked_omega(double tau) {
    if (!std::isfinite(tau) || tau < 0.51)
        throw std::invalid_argument("CUDA D3 tau must be finite and at least 0.51");
    return 1./tau;
}

template<int Q>
__device__ void read_cell(PopulationView<const double> f, std::size_t cell, double* fq) {
    #pragma unroll
    for (int q = 0; q < Q; ++q) fq[q] = f(q, cell);
}

template<int Q>
__global__ void collide_d3(PopulationView<const double> f, PopulationView<double> fstar,
                           double omega) {
    for (std::size_t cell = first_thread_index(); cell < f.cells; cell += thread_stride()) {
        double fq[Q];
        read_cell<Q>(f, cell, fq);
        const auto m = moments_d3<Q>(fq);
        #pragma unroll
        for (int q = 0; q < Q; ++q) {
            fstar(q, cell) = bgk(fq[q], equilibrium_d3(m, d3_direction<Q, double>(q)), omega);
        }
    }
}

template<int Q>
__global__ void pull_d3(PopulationView<const double> fstar, PopulationView<double> f,
                        int nx, int ny, int nz) {
    const auto plane = static_cast<std::size_t>(nx)*ny;
    for (std::size_t cell = first_thread_index(); cell < f.cells; cell += thread_stride()) {
        const int x = static_cast<int>(cell % nx);
        const int y = static_cast<int>((cell % plane) / nx);
        const int z = static_cast<int>(cell / plane);
        #pragma unroll
        for (int q = 0; q < Q; ++q) {
            const auto c = d3_direction<Q, double>(q);
            const auto from = static_cast<std::size_t>(wrap(x-c.x, nx))
                            + static_cast<std::size_t>(nx) * wrap(y-c.y, ny)
                            + plane * wrap(z-c.z, nz);
            f(q, cell) = fstar(q, from);
        }
    }
}

template<int Q>
__global__ void recover_d3(PopulationView<const double> f, Moments3<double>* out) {
    for (std::size_t cell = first_thread_index(); cell < f.cells; cell += thread_stride()) {
        double fq[Q];
        read_cell<Q>(f, cell, fq);
        out[cell] = moments_d3<Q>(fq);
    }
}

} // namespace

template<int Q>
struct PeriodicD3<Q>::Impl {
    Impl(int x, int y, int z, double tau)
      : nx(x), ny(y), nz(z), cells(checked_cells<Q>(x,y,z)), omega(checked_omega(tau)),
        resources(cells*bytes_per_cell<Q>) {}

    void require_uploaded() const {
        if (!uploaded) throw std::logic_error("Upload CUDA D3 populations first");
    }
    void wait() const { check(cudaStreamSynchronize(resources.stream), "synchronize CUDA D3"); }
    std::size_t count() const { return cells*Q; }
    double* f() const { return resources.storage; }
    double* fstar() const { return f() + count(); }
    Moments3<double>* snapshot() const { return reinterpret_cast<Moments3<double>*>(fstar() + count()); }

    const int nx, ny, nz;
    const std::size_t cells;
    const double omega;
    Resources resources;
    bool uploaded = false;
};

template<int Q>
PeriodicD3<Q>::PeriodicD3(int nx, int ny, int nz, double tau)
  : impl_(std::make_unique<Impl>(nx,ny,nz,tau)) {}
template<int Q>
PeriodicD3<Q>::~PeriodicD3() = default;

template<int Q>
void PeriodicD3<Q>::upload(const std::vector<double>& values) {
    auto& s = *impl_;
    if (values.size() != s.count())
        throw std::invalid_argument("Expected Q populations per CUDA D3 cell");
    std::vector<double> soa(s.count());
    for (std::size_t cell=0; cell<s.cells; ++cell) {
        for (int q=0; q<Q; ++q) {
            const auto v = values[cell*Q+q];
            if (!std::isfinite(v))
                throw std::invalid_argument("CUDA D3 populations must be finite");
            soa[static_cast<std::size_t>(q)*s.cells+cell] = v;
        }
    }
    const DeviceGuard guard(s.resources.device);
    s.wait();
    s.uploaded = false;
    check(cudaMemcpyAsync(s.f(), soa.data(), soa.size()*sizeof(double),
                          cudaMemcpyHostToDevice, s.resources.stream), "upload CUDA D3");
    s.wait();
    s.uploaded = true;
}

template<int Q>
void PeriodicD3<Q>::step(std::size_t count) {
    auto& s = *impl_;
    s.require_uploaded();
    if (count == 0) return;
    const DeviceGuard guard(s.resources.device);
    const auto blocks = block_count(s.cells);
    for (std::size_t i=0; i<count; ++i) {
        collide_d3<Q><<<blocks, threads_per_block, 0, s.resources.stream>>>(
            {s.f(),s.cells}, {s.fstar(),s.cells}, s.omega);
        check(cudaGetLastError(), "launch CUDA D3 collision");
        pull_d3<Q><<<blocks, threads_per_block, 0, s.resources.stream>>>(
            {s.fstar(),s.cells}, {s.f(),s.cells}, s.nx,s.ny,s.nz);
        check(cudaGetLastError(), "launch CUDA D3 periodic pull");
    }
}

template<int Q>
void PeriodicD3<Q>::synchronize() const {
    const auto& s = *impl_;
    s.require_uploaded();
    const DeviceGuard guard(s.resources.device);
    s.wait();
}

template<int Q>
std::vector<double> PeriodicD3<Q>::download_populations() const {
    const auto& s = *impl_;
    s.require_uploaded();
    const DeviceGuard guard(s.resources.device);
    s.wait();
    std::vector<double> soa(s.count()), result(s.count());
    check(cudaMemcpy(soa.data(), s.f(), soa.size()*sizeof(double), cudaMemcpyDeviceToHost), "download CUDA D3 populations");
    for (std::size_t cell=0; cell<s.cells; ++cell)
        for (int q=0; q<Q; ++q)
            result[cell*Q+q] = soa[static_cast<std::size_t>(q)*s.cells+cell];
    return result;
}

template<int Q>
std::vector<cell_ops::Moments3<double>> PeriodicD3<Q>::download_moments() const {
    const auto& s = *impl_;
    s.require_uploaded();
    const DeviceGuard guard(s.resources.device);
    std::vector<Moments3<double>> result(s.cells);
    recover_d3<Q><<<block_count(s.cells), threads_per_block, 0, s.resources.stream>>>(
        {s.f(),s.cells}, s.snapshot());
    check(cudaGetLastError(), "launch CUDA D3 moment recovery");
    s.wait();
    check(cudaMemcpy(result.data(), s.snapshot(), result.size()*sizeof(Moments3<double>),
                     cudaMemcpyDeviceToHost), "download CUDA D3 moments");
    return result;
}
template class PeriodicD3<19>;
template class PeriodicD3<27>;

} // namespace dpa_lbm::cuda
