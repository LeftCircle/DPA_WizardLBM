# Periodic 2D LBM DOP prototype

Build in an environment sourced from the target Houdini installation:

```sh
cmake -S . -B build-hdk -DDPALBM_BUILD_VIEWER=OFF -DDPALBM_BUILD_HDK=ON -DBUILD_TESTING=OFF
cmake --build build-hdk --parallel
```

Install both generated SOP_LBM and SIM_LBM shared libraries in a Houdini DSO search path using your normal HDK deployment procedure. Restart Houdini. In a DOP network connect an Empty Object to DPA LBM Solver and the solver to Output. Import the object's Geometry data into SOPs with a DOP Import SOP. The Geometry data has one point per cell in XY with `grid_x`, `grid_y`, `density`, and `v` point attributes. A nonzero density perturbation makes the result visible for testing. This prototype replaces an object's existing Geometry data when it is not LBM data; use a dedicated empty object.

The first/new-object solve initializes the state; subsequent DOP solves advance it. Time is accumulated as simulation seconds times lattice steps per second; whole lattice steps are run and the fractional remainder is stored with the state. The lattice uses dt=1. Cell size and steps per second convert the output `v` to Houdini distance units per second; point positions use cell size. Initial velocity is in lattice units. Grid dimensions, initial conditions, tau, rate and spacing are sampled at initialization; reset the simulation after changing them. Tau must be at least 0.51, density positive, and density perturbation greater than -1. Periodic streaming wraps both axes. No sources, obstacles or 3D flow are implemented.

The custom geometry data deep-copies the lattice on Houdini state copies and writes populations plus timing/configuration to SIM data I/O. Before relying on cache persistence, test in the target Houdini version: scrub and replay, compare one versus multiple DOP substeps, save and reload a .sim cache, and run two independent objects. Confirm plugin registration, imported point positions/attributes, and core parity. This prototype has not been compiled or run with the HDK in the development environment.
