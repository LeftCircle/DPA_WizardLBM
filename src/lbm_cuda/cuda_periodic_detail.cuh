#pragma once

#include <cuda_runtime.h>
#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>

namespace dpa_lbm::cuda::detail {
inline constexpr int threads_per_block = 256;

inline void check(cudaError_t status, const char* action)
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

template<class Scalar>
struct PopulationView {
    Scalar* ptr;
    std::size_t cells;

    __device__ Scalar& operator()(int q, std::size_t cell) const
    {
        return ptr[static_cast<std::size_t>(q) * cells + cell];
    }
};

__device__ inline std::size_t first_thread_index()
{
    return static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
}

__device__ inline std::size_t thread_stride()
{
    return static_cast<std::size_t>(gridDim.x) * blockDim.x;
}

inline int block_count(std::size_t cells)
{
    const auto blocks = (cells - 1) / threads_per_block + 1;
    return static_cast<int>(std::min(blocks, std::size_t{65535}));
}

} // namespace dpa_lbm::cuda::detail
