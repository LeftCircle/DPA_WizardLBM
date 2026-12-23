#include "periodic_d3q27.h"
#include "periodic_d3q27_cuda.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void close(double a, double b) {
    if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a-b)>2e-12+2e-11*std::abs(a))
        throw std::runtime_error("D3Q27 CPU/CUDA mismatch");
}
void compare(const dpa_lbm::PeriodicD3Q27& cpu, const dpa_lbm::cuda::PeriodicD3Q27& gpu) {
    const auto a=cpu.download_populations(), b=gpu.download_populations();
    if(a.size()!=b.size()) throw std::runtime_error("D3Q27 population sizes differ");
    for(std::size_t i=0;i<a.size();++i) close(a[i],b[i]);
    const auto x=cpu.download_moments(), y=gpu.download_moments();
    if(x.size()!=y.size()) throw std::runtime_error("D3Q27 moment sizes differ");
    for(std::size_t i=0;i<x.size();++i) {
        close(x[i].rho,y[i].rho); close(x[i].ux,y[i].ux);
        close(x[i].uy,y[i].uy); close(x[i].uz,y[i].uz);
    }
}
}
int main() {
    if (!dpa_lbm::cuda::device_available()) {
        std::cout << "SKIP: no usable CUDA device\n";
        return 77;
    }
    try {
        using namespace dpa_lbm::cell_ops;
        constexpr int nx=7, ny=6, nz=5;
        constexpr std::size_t cells=nx*ny*nz;
        dpa_lbm::PeriodicD3Q27 cpu(nx,ny,nz,2.);
        dpa_lbm::cuda::PeriodicD3Q27 gpu(nx,ny,nz,2.);
        std::vector<double> rest(cells*d3q27_size);
        for (std::size_t i=0;i<rest.size();++i) rest[i]=d3q27_direction<double>(i%d3q27_size).weight;
        cpu.upload(rest); gpu.upload(rest);
        cpu.step(12); gpu.step(12);
        compare(cpu,gpu);

        auto seed=rest;
        const auto base=(cells-1)*d3q27_size;
        seed[base+26]+=.002; seed[base]+=.002; seed[base+d3q27_rest]-=.004;
        cpu.upload(seed); gpu.upload(seed);
        compare(cpu,gpu);
        cpu.step(); gpu.step();
        compare(cpu,gpu);
        close(rest[26]+.001,gpu.download_populations()[26]);
        cpu.step(99); gpu.step(99);
        compare(cpu,gpu);
        std::cout << "PASS D3Q27 CPU/CUDA parity at upload, one step and 100 steps\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
