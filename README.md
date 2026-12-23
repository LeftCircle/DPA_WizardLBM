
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
