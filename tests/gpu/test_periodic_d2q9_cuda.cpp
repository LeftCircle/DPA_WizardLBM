#include "lbm_substeps.h"
#include "periodic_d2q9_cuda.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <exception>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace dpa_lbm;
constexpr int q_count = 9;
constexpr double tau = 0.9;
constexpr std::array<double, q_count> weights{
    4.0 / 9.0, 1.0 / 9.0, 1.0 / 9.0, 1.0 / 9.0, 1.0 / 9.0,
    1.0 / 36.0, 1.0 / 36.0, 1.0 / 36.0, 1.0 / 36.0,
};
constexpr std::array<int, q_count> cx{0, 1, 0, -1, 0, 1, -1, -1, 1};
constexpr std::array<int, q_count> cy{0, 0, 1, 0, -1, 1, 1, -1, -1};

// Allow different FP64 evaluation order and FMA use on the two backends.
// Per-element bound = abs_tol + rel_tol * max(abs(got), abs(expected)).
constexpr double abs_tol = 2e-12;
constexpr double rel_tol = 2e-11;

std::size_t idx(int nx, int x, int y, int q)
{
    return std::size_t(q) + q_count * (std::size_t(x) + std::size_t(nx) * y);
}

std::vector<double> rest_seed(int nx, int ny)
{
    std::vector<double> f(std::size_t(nx) * ny * q_count);
    for (std::size_t i = 0; i < f.size(); i += q_count)
        std::copy(weights.begin(), weights.end(), f.begin() + i);
    return f;
}

void near(double got, double expected, const char* label, std::size_t index,
          double abs_limit = abs_tol, double rel_limit = rel_tol)
{
    const auto limit = abs_limit + rel_limit * std::max(std::abs(got), std::abs(expected));
    if (!std::isfinite(got) || !std::isfinite(expected) || std::abs(got - expected) > limit) {
        std::ostringstream msg;
        msg << std::setprecision(17) << label << '[' << index << "] expected "
            << expected << ", got " << got << " (tolerance " << limit << ')';
        throw std::runtime_error(msg.str());
    }
}

struct Totals {
    double mass = 0;
    double px = 0;
    double py = 0;
};

Totals totals(const std::vector<double>& populations)
{
    Totals sum;
    for (std::size_t i = 0; i < populations.size(); ++i) {
        const auto q = i % q_count;
        sum.mass += populations[i];
        sum.px += populations[i] * cx[q];
        sum.py += populations[i] * cy[q];
    }
    return sum;
}

void check_conservation(const std::vector<double>& actual, Totals initial)
{
    const auto now = totals(actual);
    // A sum over all populations accumulates more roundoff than one cell.
    near(now.mass, initial.mass, "total mass", 0, 1e-10, 1e-12);
    near(now.px, initial.px, "total signed x momentum", 0, 2e-10, 0);
    near(now.py, initial.py, "total signed y momentum", 0, 2e-10, 0);
}

class CpuReference {
public:
    CpuReference(int nx, int ny, const std::vector<double>& f)
        : data(std::make_shared<LBMData>(nx, ny, q_count)),
          lattice(std::make_shared<LBMd2q9>(1.0, tau)),
          collision(lattice, data, std::make_shared<LBM_EquilibriumFunction>()),
          streaming(lattice, data),
          moments(lattice, data)
    {
        // CPU baseline: collision -> push streaming -> recover moments.
        // CUDA may use pull streaming, but must produce the same state.
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                data->set_acceleration(x, y, {0.0, 0.0});
                for (int q = 0; q < q_count; ++q)
                    data->set_f(x, y, q, f[idx(nx, x, y, q)]);
            }
        }
        moments.solve();
    }

    void step(std::size_t n)
    {
        for (std::size_t i = 0; i < n; ++i) {
            collision.solve();
            streaming.solve();
            moments.solve();
        }
    }

    LBMDataPtr data;

private:
    std::shared_ptr<LBMd2q9> lattice;
    LocalCollision collision;
    PeriodicPropagation streaming;
    MomentUpdatePeriodicD2Q9 moments;
};

std::vector<double> check_match(const cuda::PeriodicD2Q9& gpu, const CpuReference& cpu,
                                int nx, int ny, const char* label)
{
    auto f = gpu.download_populations();
    std::vector<double> rho, ux, uy;
    gpu.download_moments(rho, ux, uy);
    const auto size = std::size_t(nx) * ny;
    if (f.size() != size * q_count || rho.size() != size || ux.size() != size || uy.size() != size)
        throw std::runtime_error("readback returned unexpected array sizes");
    try {
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                const auto i = std::size_t(x) + std::size_t(nx) * y;
                if (!(rho[i] > 0.0))
                    throw std::runtime_error("nonpositive density at cell " + std::to_string(i));
                near(rho[i], cpu.data->get_density(x, y), "rho", i);
                near(ux[i], cpu.data->velocity(x, y).X(), "ux", i);
                near(uy[i], cpu.data->velocity(x, y).Y(), "uy", i);
                for (int q = 0; q < q_count; ++q)
                    near(f[idx(nx, x, y, q)], cpu.data->get_f(x, y, q), "f", idx(nx, x, y, q));
            }
        }
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string(label) + ": " + e.what());
    }
    return f;
}

void uniform_and_reupload()
{
    constexpr int nx = 17, ny = 9;
    const auto rest = rest_seed(nx, ny);
    cuda::PeriodicD2Q9 gpu(nx, ny, tau);
    CpuReference reference(nx, ny, rest);
    gpu.upload(rest);
    gpu.step(0);
    check_match(gpu, reference, nx, ny, "rest after upload + zero steps");
    gpu.step();
    reference.step(1);
    check_match(gpu, reference, nx, ny, "rest after one step");
    gpu.step(99);
    reference.step(99);
    const auto result = check_match(gpu, reference, nx, ny, "rest after 100 steps");
    for (std::size_t i = 0; i < result.size(); ++i)
        near(result[i], rest[i], "uniform population unchanged", i);
    check_conservation(result, totals(rest));

    auto seed = rest;
    seed[idx(nx, 0, 0, 0)] += 0.05;
    gpu.upload(seed);
    gpu.step(4);
    gpu.upload(rest);  // reset both populations and moments after real work
    CpuReference reset(nx, ny, rest);
    check_match(gpu, reset, nx, ny, "rest immediately after re-upload");
    gpu.step();
    reset.step(1);
    check_match(gpu, reset, nx, ny, "rest after re-upload and a step");
}

void corner_wrap()
{
    constexpr int nx = 17, ny = 11;
    constexpr double delta = 0.02;
    auto seed = rest_seed(nx, ny);
    // This corner has rho=1 and u=0, but non-equilibrium populations.
    // After one BGK collision the offset is exactly (1 - 1/tau) * delta.
    seed[idx(nx, nx-1, ny-1, 0)] -= 2 * delta;
    seed[idx(nx, nx-1, ny-1, 5)] += delta;
    seed[idx(nx, nx-1, ny-1, 7)] += delta;

    cuda::PeriodicD2Q9 gpu(nx, ny, tau);
    CpuReference reference(nx, ny, seed);
    gpu.upload(seed);
    check_match(gpu, reference, nx, ny, "corner after upload");
    gpu.step();
    reference.step(1);
    const auto result = check_match(gpu, reference, nx, ny, "corner after one step");
    const auto residual = (1.0 - 1.0 / tau) * delta;
    auto expected = rest_seed(nx, ny);
    expected[idx(nx, 0, 0, 5)] += residual; // (+1,+1) crosses both axes
    expected[idx(nx, nx-2, ny-2, 7)] += residual;
    expected[idx(nx, nx-1, ny-1, 0)] -= 2 * residual;
    for (std::size_t i = 0; i < result.size(); ++i)
        near(result[i], expected[i], "analytic periodic corner", i);
    check_conservation(result, totals(seed));
}

void independent_buffers()
{
    constexpr int nx = 19, ny = 17;
    auto seed_a = rest_seed(nx, ny);
    auto seed_b = seed_a;
    // Two different initial states with nonzero, signed momenta.
    seed_a[idx(nx, nx-1, ny-1, 0)] -= 0.03;
    seed_a[idx(nx, nx-1, ny-1, 5)] += 0.02;
    seed_a[idx(nx, nx-1, ny-1, 8)] += 0.01;
    seed_b[idx(nx, 0, 0, 0)] -= 0.01;
    seed_b[idx(nx, 0, 0, 7)] += 0.01;
    cuda::PeriodicD2Q9 a(nx, ny, tau), b(nx, ny, tau);
    CpuReference cpu_a(nx, ny, seed_a), cpu_b(nx, ny, seed_b);
    a.upload(seed_a);
    b.upload(seed_b);
    a.step(37);
    b.step(61);
    a.step(63);
    cpu_a.step(100);
    cpu_b.step(61);
    const auto result_a = check_match(a, cpu_a, nx, ny, "interleaved solver A after 100 steps");
    const auto result_b = check_match(b, cpu_b, nx, ny, "interleaved solver B after 61 steps");
    check_conservation(result_a, totals(seed_a));
    check_conservation(result_b, totals(seed_b));
}
} // namespace

int main()
{
    if (!dpa_lbm::cuda::device_available()) {
        std::cout << "SKIP: no usable CUDA device\n";
        return 77; // CTest SKIP_RETURN_CODE
    }
    try {
        uniform_and_reupload();
        corner_wrap();
        independent_buffers();
        std::cout << "PASS: FP64 D2Q9 CPU/CUDA parity, analytic two-axis wrap, "
                     "conservation, re-upload, and independent buffers\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
