# Periodic 2D LBM DOP prototype

Build in an environment sourced from the target Houdini installation:

```sh
cmake -S . -B build-hdk -DDPALBM_BUILD_VIEWER=OFF -DDPALBM_BUILD_HDK=ON -DBUILD_TESTING=OFF
cmake --build build-hdk --parallel
```

Install both generated SOP_LBM and SIM_LBM shared libraries in a Houdini DSO search path using your normal HDK deployment procedure. Restart Houdini. In a DOP network connect an Empty Object to DPA LBM Solver and the solver to Output. Import the object's Geometry data into SOPs with a DOP Import SOP. The Geometry data has one point per cell in XY with `grid_x`, `grid_y`, `density`, and `v` point attributes. A nonzero density perturbation makes the result visible for testing. This prototype replaces an object's existing Geometry data when it is not LBM data; use a dedicated empty object.

## Optional explicit initial populations

For per-cell control, attach a SOP Geometry DOP to the same Empty Object
before the solver and give its data the exact name `LBMInitialState`. Do not
replace the solver's `Geometry` data with the input. The seed must contain
one point per cell, scalar integer `grid_x` and `grid_y`, and scalar float
`f0` through `f8`. Coordinates are zero-based and point order and positions
do not affect initialization. Match the solver's grid dimensions. A present
but malformed seed is an error; without the data the solver initializes from
the original equilibrium parameters. Explicit values override Initial Density,
Initial X/Y Velocity and Density Perturbation; reset after editing the seed.
Density and velocity are recovered from the supplied populations without
replacing them. See the [periodic example](examples/houdini/periodic_d2q9.md)
for a seed you can edit and a one-step wrap check.

The first/new-object solve initializes the state; subsequent DOP solves advance it. Time is accumulated as simulation seconds times lattice steps per second; whole lattice steps are run and the fractional remainder is stored with the state. The lattice uses dt=1. Cell size and steps per second convert the output `v` to Houdini distance units per second; point positions use cell size. Initial velocity is in lattice units. Grid dimensions, initial conditions, tau, rate and spacing are sampled at initialization; reset the simulation after changing them. Tau must be at least 0.51. With equilibrium initialization, density must be positive and density perturbation greater than -1. An explicit seed must have finite populations and finite positive density at each point. Periodic streaming wraps both axes. No sources, obstacles or 3D flow are implemented.

The custom geometry data deep-copies the lattice on Houdini state copies and writes populations plus timing/configuration to SIM data I/O. Before relying on cache persistence, test in the target Houdini version: scrub and replay, compare one versus multiple DOP substeps, save and reload a .sim cache, and run two independent objects. Confirm plugin registration, imported point positions/attributes, and core parity. This prototype has not been compiled or run with the HDK in the development environment.
