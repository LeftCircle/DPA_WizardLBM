#include "lbm_substeps.h"
#include "periodic_d2q9_cuda.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <vector>

#include <omp.h>

namespace {
using namespace dpa_lbm;
constexpr int nx = 512, ny = 512, q_count = 9;
constexpr double tau = 0.9;
constexpr auto cells = std::size_t(nx) * ny;
constexpr std::array<double, q_count> weights{
    4.0 / 9.0, 1.0 / 9.0, 1.0 / 9.0, 1.0 / 9.0, 1.0 / 9.0,
    1.0 / 36.0, 1.0 / 36.0, 1.0 / 36.0, 1.0 / 36.0,
};
using Clock = std::chrono::steady_clock;

template <class Function>
double elapsed_ms(Function&& f)
{
    const auto start = Clock::now();
    f();
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void compare_moment(double cpu, double gpu)
{
    if (!std::isfinite(cpu) || !std::isfinite(gpu) ||
        std::abs(cpu - gpu) > 2e-12 + 2e-11 * std::max(std::abs(cpu), std::abs(gpu)))
        throw std::runtime_error("benchmark final moments failed CPU/CUDA parity");
}

void benchmark(std::size_t steps)
{
    std::vector<double> seed(cells * q_count);
    auto data = std::make_shared<LBMData>(nx, ny, q_count);
    auto lattice = std::make_shared<LBMd2q9>(1.0, tau);
    auto equilibrium = std::make_shared<LBM_EquilibriumFunction>();
    LocalCollision collision(lattice, data, equilibrium);
    PeriodicPropagation streaming(lattice, data);
    MomentUpdatePeriodicD2Q9 moments(lattice, data);
    auto cpu_step = [&] {
        collision.solve();
        streaming.solve();
        moments.solve();
    };

    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            const double factor = x == nx/2 && y == ny/2 ? 1.05 : 1.0;
            const auto cell = std::size_t(x) + std::size_t(nx) * y;
            for (int q = 0; q < q_count; ++q)
                seed[q + q_count * cell] = factor * weights[q];
            data->set_acceleration(x, y, {0.0, 0.0});
        }
    }
    auto seed_cpu = [&] {
        std::copy(seed.begin(), seed.end(), data->f.begin());
        moments.solve();
    };

    cuda::PeriodicD2Q9 gpu(nx, ny, tau);
    // Warm both paths, including the OpenMP team and CUDA context/kernels.
    // Restart from the identical seed after the warm-up.
    seed_cpu();
    cpu_step();
    gpu.upload(seed);
    gpu.step();
    gpu.synchronize();
    seed_cpu();

    const double upload_ms = elapsed_ms([&] {
        gpu.upload(seed);
        gpu.synchronize();
    });
    const double cpu_ms = elapsed_ms([&] {
        for (std::size_t i = 0; i < steps; ++i)
            cpu_step();
    });
    const double gpu_ms = elapsed_ms([&] {
        gpu.step(steps);
        gpu.synchronize();  // don’t time only asynchronous kernel enqueues
    });
    std::vector<double> rho, ux, uy;
    const double readback_ms = elapsed_ms([&] {
        gpu.download_moments(rho, ux, uy);
        gpu.synchronize();
    });
    if (rho.size() != cells || ux.size() != cells || uy.size() != cells)
        throw std::runtime_error("incorrect number of downloaded cells");
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            const auto i = std::size_t(x) + std::size_t(nx) * y;
            compare_moment(data->get_density(x, y), rho[i]);
            const auto& v = data->velocity(x, y);
            compare_moment(v.X(), ux[i]);
            compare_moment(v.Y(), uy[i]);
        }
    }
    auto mlups = [steps](double ms) { return static_cast<double>(cells) * steps / (1000.0 * ms); };
    std::cout << std::fixed << std::setprecision(3)
              << "512x512 periodic D2Q9 FP64, +5% center seed, " << steps
              << " steps (OpenMP thread limit " << omp_get_max_threads() << ")\n"
              << "CPU stepping:        " << cpu_ms << " ms (" << mlups(cpu_ms) << " MLUPS)\n"
              << "CUDA seed upload:    " << upload_ms << " ms\n"
              << "CUDA stepping:       " << gpu_ms << " ms (" << mlups(gpu_ms) << " MLUPS)\n"
              << "CUDA moment readback:" << ' ' << readback_ms << " ms\n"
              << "Final density and velocity agree with the CPU. "
                 "Timing excludes Houdini and geometry cooking.\n";
}
} // namespace

int main(int argc, char** argv)
{
    std::size_t steps = 64;
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << "usage: " << argv[0] << " [positive-step-count]\n";
        return 0;
    }
    if (argc > 2) {
        std::cerr << "usage: " << argv[0] << " [positive-step-count]\n";
        return 2;
    }
    if (argc == 2) {
        const std::string_view text(argv[1]);
        const auto result = std::from_chars(text.data(), text.data() + text.size(), steps);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || steps == 0) {
            std::cerr << "step count must be a positive integer\n";
            return 2;
        }
    }
    if (!dpa_lbm::cuda::device_available()) {
        std::cout << "SKIP: no usable CUDA device\n";
        return 77;
    }
    try {
        benchmark(steps);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
