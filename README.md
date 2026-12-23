
# Saving a simulation image sequence

Run the viewer with `--save-every N` to save the currently displayed density or
vorticity view every N simulation steps. For example:

```sh
./build/bin/dpa_lbm_fluids --save-every 10 --output-dir frames
```

Each run creates a new directory such as `frames/run_0001/`, containing
`frame_00000010.png`, `frame_00000020.png`, and so on. The counter starts when
saving is configured; the viewer constructor advances one step before then.
Use `d` or `v` to select density or vorticity. Without `--save-every`, no images
are saved. `--output-dir` defaults to `frames` relative to the working directory.

## Flat N-dimensional storage

`include/utility/nd_vector.h` provides `ArrayND<T, Rank>`. The rank is a
template argument; extents are set at construction. The first index varies
fastest in one contiguous allocation:

```cpp
ArrayND<double, 4> populations(27, nx, ny, nz);
populations(q, x, y, z) = value;
// All 27 populations for this cell are adjacent.
const double* cell = populations.data() + populations.index(0, x, y, z);
```

The flat offset is `q + 27 * (x + nx * (y + ny * z))`. This is storage
infrastructure for D3Q27; it does not add D3Q27 stepping or change the existing
D2Q9 arrays.

## Optional CUDA periodic D2Q9 core

The existing viewer and Houdini nodes still use the CPU. The optional headless
CUDA backend runs the same periodic, unforced, double-precision D2Q9 steps
with `dx = dt = 1`. It does not implement forcing, walls, FP32, or D3Q27.

Configure with an NVIDIA CUDA toolkit and a supported host compiler:

```sh
cmake -S . -B build-cuda -DCMAKE_BUILD_TYPE=Release \
  -DDPALBM_BUILD_CUDA=ON -DDPALBM_BUILD_VIEWER=OFF \
  -DDPALBM_BUILD_HDK=OFF -DBUILD_TESTING=ON
cmake --build build-cuda --parallel
ctest --test-dir build-cuda --output-on-failure
./build-cuda/bin/dpalbm_cuda_bench 64
```

Set `-DCMAKE_CUDA_ARCHITECTURES=<sm number>` to build for your card if the
toolkit default is not appropriate (for example, `86` for an sm_86 GPU).
Set `-DCMAKE_CUDA_COMPILER=/path/to/nvcc` if CMake cannot find the toolkit.
`DPALBM_BUILD_CUDA` defaults to `OFF`; CPU-only builds do not look for CUDA.
The GPU parity test is skipped when CUDA cannot enumerate a usable device.
A skip is **not** a passing parity result. The benchmark measures a headless
512×512 run; its upload, solve, and moment readback timings do not include
Houdini geometry cooking.

`periodic_cell_ops.h` contains the shared host/device cell math. The
`dpa_lbm::cuda::PeriodicD2Q9` host API accepts and downloads populations in
the existing `q + 9*cell` ordering; the GPU keeps direction-major
population buffers resident. Explicit moment downloads return CPU vectors.
Collision and pull-stream/moment recovery are separate launches. The new
backend does not change Houdini state ownership, checkpoint formats, or
the current CPU selection.

References: [NanoVDB accessors](https://github.com/AcademySoftwareFoundation/openvdb/blob/master/nanovdb/nanovdb/NanoVDB.h),
[NanoVDB CUDA buffer](https://github.com/AcademySoftwareFoundation/openvdb/blob/master/nanovdb/nanovdb/cuda/DeviceBuffer.h),
and [CUDA host compiler requirements](https://docs.nvidia.com/cuda/cuda-installation-guide-linux/).
