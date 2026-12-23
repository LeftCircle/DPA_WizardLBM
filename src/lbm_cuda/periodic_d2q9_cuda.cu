#include "periodic_d2q9_cuda.h"
#include "periodic_cell_ops.h"

#include <cuda_runtime.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace dpa_lbm::cuda {
namespace {

using cell_ops::D2Q9;
using cell_ops::bgk;
using cell_ops::d2q9;
using cell_ops::equilibrium_d2q9;
using cell_ops::moments_d2q9;
using cell_ops::wrap;

constexpr int directions = 9;
constexpr int threads_per_block = 256;
constexpr std::size_t scalars_per_cell = 2 * directions + 3;
constexpr double inv_cs2 = 3.0;
constexpr double inv_cs4 = 9.0;

void check(cudaError_t status, const char* action)
{
    if (status != cudaSuccess)
        throw std::runtime_error(std::string(action) + ": " + cudaGetErrorString(status));
}

class DeviceGuard {
public:
    explicit DeviceGuard(int device)
    {
        check(cudaGetDevice(&previous_), "cudaGetDevice");
        if (device != previous_) {
            check(cudaSetDevice(device), "cudaSetDevice");
            restore_ = true;
        }
    }

    ~DeviceGuard()
    {
        if (restore_)
            (void)cudaSetDevice(previous_);
    }

    DeviceGuard(const DeviceGuard&) = delete;
    DeviceGuard& operator=(const DeviceGuard&) = delete;

private:
    int previous_ = 0;
    bool restore_ = false;
};

class Resources {
public:
    explicit Resources(std::size_t bytes)
    {
        check(cudaGetDevice(&device), "cudaGetDevice");
        check(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking), "cudaStreamCreateWithFlags");
        void* memory = nullptr;
        const auto status = cudaMalloc(&memory, bytes);
        if (status != cudaSuccess) {
            (void)cudaStreamDestroy(stream);
            check(status, "cudaMalloc periodic D2Q9 state");
        }
        storage = static_cast<double*>(memory);
    }

    ~Resources()
    {
        // Destruction cannot report CUDA errors; synchronize explicitly when
        // error reporting is required. Release on the owning device.
        int previous = device;
        const auto got_previous = cudaGetDevice(&previous);
        const bool switched = got_previous != cudaSuccess || previous != device;
        if (switched && cudaSetDevice(device) != cudaSuccess)
            return;
        (void)cudaStreamSynchronize(stream);
        (void)cudaFree(storage);
        (void)cudaStreamDestroy(stream);
        if (switched && got_previous == cudaSuccess)
            (void)cudaSetDevice(previous);
    }

    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;

    int device = 0;
    cudaStream_t stream = nullptr;
    double* storage = nullptr;
};

std::size_t checked_cell_count(int nx, int ny)
{
    if (nx <= 0 || ny <= 0)
        throw std::invalid_argument("CUDA D2Q9 grid extents must be positive");
    const auto x = static_cast<std::size_t>(nx);
    const auto y = static_cast<std::size_t>(ny);
    constexpr auto max_cells =
        std::numeric_limits<std::size_t>::max() / sizeof(double) / scalars_per_cell;
    if (x > max_cells / y)
        throw std::length_error("CUDA D2Q9 grid would overflow the device buffer size");
    return x * y;
}

double checked_omega(double tau)
{
    if (!std::isfinite(tau) || tau < 0.51)
        throw std::invalid_argument("CUDA D2Q9 tau must be finite and at least 0.51");
    return 1.0 / tau;
}

// Both views are non-owning PODs. On the GPU each direction is contiguous,
// while the public API interleaves all directions of a cell.
template<class Scalar>
struct PopulationView {
    Scalar* ptr;
    std::size_t cells;

    __device__ Scalar& operator()(int q, std::size_t cell) const
    {
        return ptr[static_cast<std::size_t>(q) * cells + cell];
    }
};

struct MomentView {
    double* rho;
    double* ux;
    double* uy;

    __device__ void set(std::size_t cell, cell_ops::Moments2<double> m) const
    {
        rho[cell] = m.rho;
        ux[cell] = m.ux;
        uy[cell] = m.uy;
    }
};

__device__ std::size_t first_thread_index()
{
    return static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
}

__device__ std::size_t thread_stride()
{
    return static_cast<std::size_t>(gridDim.x) * blockDim.x;
}

__global__ void initialize_moments(PopulationView<const double> f, MomentView m,
                                   D2Q9<double> stencil)
{
    for (std::size_t cell = first_thread_index(); cell < f.cells; cell += thread_stride()) {
        double populations[directions];
#pragma unroll
        for (int q = 0; q < directions; ++q)
            populations[q] = f(q, cell);
        m.set(cell, moments_d2q9(populations, stencil));
    }
}

__global__ void collide(PopulationView<const double> f, PopulationView<double> fstar,
                        MomentView m, double omega, D2Q9<double> stencil)
{
    for (std::size_t cell = first_thread_index(); cell < f.cells; cell += thread_stride()) {
        const double rho = m.rho[cell];
        const double ux = m.ux[cell];
        const double uy = m.uy[cell];
#pragma unroll
        for (int q = 0; q < directions; ++q) {
            const double feq = equilibrium_d2q9(rho, ux, uy, stencil.cx[q], stencil.cy[q],
                                                stencil.w[q], inv_cs2, inv_cs4);
            fstar(q, cell) = bgk(f(q, cell), feq, omega);
        }
    }
}

__global__ void pull_and_recover(PopulationView<const double> fstar, PopulationView<double> f,
                                  MomentView m, int nx, int ny, D2Q9<double> stencil)
{
    for (std::size_t cell = first_thread_index(); cell < f.cells; cell += thread_stride()) {
        const int x = static_cast<int>(cell % static_cast<std::size_t>(nx));
        const int y = static_cast<int>(cell / static_cast<std::size_t>(nx));
        double populations[directions];
#pragma unroll
        for (int q = 0; q < directions; ++q) {
            const int source_x = wrap(x - stencil.cx[q], nx);
            const int source_y = wrap(y - stencil.cy[q], ny);
            const auto source = static_cast<std::size_t>(source_x)
                              + static_cast<std::size_t>(nx) * source_y;
            const double value = fstar(q, source);
            populations[q] = value;
            f(q, cell) = value;
        }
        m.set(cell, moments_d2q9(populations, stencil));
    }
}

int block_count(std::size_t cells)
{
    const auto blocks = (cells - 1) / threads_per_block + 1;
    return static_cast<int>(std::min(blocks, std::size_t{65535}));
}

} // namespace

struct PeriodicD2Q9::Impl {
    Impl(int x, int y, double tau)
        : nx(x), ny(y), cells(checked_cell_count(x, y)), omega(checked_omega(tau)),
          resources(cells * scalars_per_cell * sizeof(double))
    {
    }

    void require_uploaded() const
    {
        if (!uploaded)
            throw std::logic_error("Upload initial populations before using CUDA D2Q9 state");
    }

    void wait() const
    {
        check(cudaStreamSynchronize(resources.stream), "synchronize CUDA D2Q9 stream");
    }

    double* f() const { return resources.storage; }
    double* fstar() const { return f() + directions * cells; }
    MomentView moments() const
    {
        auto* rho = fstar() + directions * cells;
        return {rho, rho + cells, rho + 2 * cells};
    }

    const int nx;
    const int ny;
    const std::size_t cells;
    const double omega;
    const D2Q9<double> stencil = d2q9<double>();
    Resources resources;
    bool uploaded = false;
};

bool device_available() noexcept
{
    int count = 0;
    return cudaGetDeviceCount(&count) == cudaSuccess && count > 0;
}

PeriodicD2Q9::PeriodicD2Q9(int nx, int ny, double tau)
    : impl_(std::make_unique<Impl>(nx, ny, tau))
{
}

PeriodicD2Q9::~PeriodicD2Q9() = default;

void PeriodicD2Q9::upload(const std::vector<double>& populations)
{
    auto& s = *impl_;
    const auto size = directions * s.cells;
    if (populations.size() != size)
        throw std::invalid_argument("CUDA D2Q9 upload requires exactly nine populations per cell");

    std::vector<double> soa(size);
    for (std::size_t cell = 0; cell < s.cells; ++cell) {
        for (int q = 0; q < directions; ++q) {
            const auto value = populations[directions * cell + q];
            if (!std::isfinite(value))
                throw std::invalid_argument("CUDA D2Q9 upload received a non-finite population");
            soa[q * s.cells + cell] = value;
        }
    }

    const DeviceGuard device(s.resources.device);
    s.wait();
    s.uploaded = false;
    check(cudaMemcpyAsync(s.f(), soa.data(), size * sizeof(double),
                          cudaMemcpyHostToDevice, s.resources.stream),
          "upload CUDA D2Q9 populations");
    initialize_moments<<<block_count(s.cells), threads_per_block, 0, s.resources.stream>>>(
        {s.f(), s.cells}, s.moments(), s.stencil);
    const auto launch = cudaGetLastError();
    // Keep the host staging buffer alive until the queued upload finishes,
    // even if the subsequent moment kernel failed to launch.
    const auto completion = cudaStreamSynchronize(s.resources.stream);
    check(launch, "launch CUDA D2Q9 initial moment kernel");
    check(completion, "finish CUDA D2Q9 upload");
    s.uploaded = true;
}

void PeriodicD2Q9::step(std::size_t count)
{
    auto& s = *impl_;
    s.require_uploaded();
    if (count == 0)
        return;

    const DeviceGuard device(s.resources.device);
    const auto blocks = block_count(s.cells);
    for (std::size_t n = 0; n < count; ++n) {
        collide<<<blocks, threads_per_block, 0, s.resources.stream>>>(
            {s.f(), s.cells}, {s.fstar(), s.cells}, s.moments(), s.omega, s.stencil);
        check(cudaGetLastError(), "launch CUDA D2Q9 collision kernel");
        pull_and_recover<<<blocks, threads_per_block, 0, s.resources.stream>>>(
            {s.fstar(), s.cells}, {s.f(), s.cells}, s.moments(), s.nx, s.ny, s.stencil);
        check(cudaGetLastError(), "launch CUDA D2Q9 streaming and moment kernel");
    }
}

void PeriodicD2Q9::synchronize() const
{
    const auto& s = *impl_;
    s.require_uploaded();
    const DeviceGuard device(s.resources.device);
    s.wait();
}

std::vector<double> PeriodicD2Q9::download_populations() const
{
    const auto& s = *impl_;
    s.require_uploaded();
    const DeviceGuard device(s.resources.device);
    s.wait();

    const auto size = directions * s.cells;
    std::vector<double> soa(size);
    check(cudaMemcpy(soa.data(), s.f(), size * sizeof(double), cudaMemcpyDeviceToHost),
          "download CUDA D2Q9 populations");
    std::vector<double> populations(size);
    for (std::size_t cell = 0; cell < s.cells; ++cell)
        for (int q = 0; q < directions; ++q)
            populations[directions * cell + q] = soa[q * s.cells + cell];
    return populations;
}

void PeriodicD2Q9::download_moments(std::vector<double>& rho,
                                    std::vector<double>& ux,
                                    std::vector<double>& uy) const
{
    const auto& s = *impl_;
    s.require_uploaded();
    if (&rho == &ux || &rho == &uy || &ux == &uy)
        throw std::invalid_argument("CUDA D2Q9 moment output vectors must be distinct");
    const DeviceGuard device(s.resources.device);
    s.wait();

    const auto fields = s.moments();
    const auto bytes = s.cells * sizeof(double);
    std::vector<double> density(s.cells), x(s.cells), y(s.cells);
    check(cudaMemcpy(density.data(), fields.rho, bytes, cudaMemcpyDeviceToHost),
          "download CUDA D2Q9 density");
    check(cudaMemcpy(x.data(), fields.ux, bytes, cudaMemcpyDeviceToHost),
          "download CUDA D2Q9 x velocity");
    check(cudaMemcpy(y.data(), fields.uy, bytes, cudaMemcpyDeviceToHost),
          "download CUDA D2Q9 y velocity");
    rho = std::move(density);
    ux = std::move(x);
    uy = std::move(y);
}

} // namespace dpa_lbm::cuda
