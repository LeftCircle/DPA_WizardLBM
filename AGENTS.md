# AGENTS.md

## Project goal

Build an art-directable fluid simulator for digital production. Prefer stable,
predictable behavior and controls artists can tune over strict physical fidelity
when those goals conflict. Keep a plain periodic D2Q9/BGK setup as a reference.
An intentional departure from standard LBM is fine; explain what changed, why
it helps, and what is known or unknown about conservation and recovery of the
Navier–Stokes equations. A plausible image or a passing smoke test is not proof
of either.

## First milestone: periodic 2D Houdini DOP network

Deliver a minimal Houdini DOP network using the existing D2Q9 core and
`SIM_LBM` prototype: a dedicated Empty Object, DPA LBM Solver, and DOP
Output, plus a SOP import for inspection. Use only periodic wrapping on both
axes. Do not add walls, obstacles, inlet/outlet conditions, forcing or 3D
support in this milestone.

Provide an artist-editable way to set the nine initial populations per cell
(`f0` through `f8`). Keep equilibrium initialization as the default when
explicit populations are not provided. Treat explicit values as initialization
inputs, not per-step overrides. Document how to provide them, which direction
each value represents, how to reset, and what is rejected. Validate the input
grid, finite populations and positive finite per-cell density; recover density
and momentum from the supplied populations without silently replacing them
with equilibrium. Preserve the periodic stepping and per-object SIM state.

Split the work so one agent owns DOP initialization and its input contract,
another owns the example network or reproducible scene builder, and another
owns independent headless core verification. The Houdini Verification Agent
owns local `hython` setup and integration verification. Agree on the input and node contract before
making dependent edits. One integrator owns the merged result; the scene and
verification work may proceed against the existing prototype or a test fixture
until the new input is ready.

Acceptance requires building and loading the plug-ins in the target Houdini
version, opening or generating the DOP network, and verifying initialization
and stepping using both equilibrium defaults and a deliberately non-equilibrium
initial state. Check wrap across both axes, reset/replay, equal elapsed time
with different DOP substeps, cache reload, independent objects and point-output
units. Compare expected populations or moments after a known step count with
the headless core. Record the Houdini version, exact commands, scene and
observations. If the HDK or Houdini runtime is missing, report which checks
remain blocked; a headless pass does not complete this milestone.

### Houdini Verification Agent

Own the reproducible test run on Richard's Houdini machine. Coordinate the
fixture and expected results with the scene and core verification agents.

- **Set up:** Identify the intended local Houdini version and source that
  installation's environment. Verify `hython`, the HDK CMake package, a
  compatible compiler and an available Houdini license. Load both project
  plug-ins from a scratch DSO directory with a temporary
  `HOUDINI_USER_PREF_DIR` containing the literal `__HVER__` token. Verify
  which plug-ins loaded. Do not alter normal preferences, install globally,
  or change licensing settings.
- **Run:** Own and maintain `examples/houdini/run_periodic_smoke.sh` and its
  `hython` runner on the milestone branch. Check SOP and DOP registration,
  generate the equilibrium and seeded scenes, and verify initialization,
  one-step wrapping on both axes, and point attributes. Save passing scenes
  and logs to scratch. Track reset/replay, substep equivalence, cache
  continuation and object isolation separately; the one-step runner is
  not evidence that those checks passed.
- **Report:** Record the commit, Houdini build, command, and first failing
  stage (setup, build, registration, scene cook or assertion). With
  authorized access, run on the local machine. If it is unavailable, give
  Richard one command to run and ask for the first failing stage or log.
  Do not report Houdini verification based on headless C++ tests alone.

## Follow-on milestone: headless periodic D3Q19 and D3Q27

Keep the verified D2Q9 Houdini workflow intact. Validate each 3D stencil first on a
dense, unforced periodic lattice, with shared CPU/CUDA numerical operations
and explicit population ordering. Check uniform equilibrium, face-diagonal wrap (D3Q19) or body-diagonal
wrap (D3Q27), finite values, and conservation for the unforced reference; compare
CUDA against CPU before treating either GPU performance or Houdini
integration as verified. Walls, forces, free surfaces, and 3D Houdini
output are separate milestones.

## Component boundaries

- `include/lbm_core/`, `src/lbm_core/`: lattice, populations, moments,
  equilibrium, collision, streaming, forcing and boundaries. Put reusable
  simulation behavior here. Keep it independent of Houdini, OpenGL and images.
- `include/utility/`: shared arrays and vector math. Treat layout and indexing
  changes as solver changes; density recovery assumes contiguous populations
  for each cell.
- `main.cpp`, `include/viewer/`, `src/viewer/`: standalone GLUT demo,
  interactive controls, display and image export. Keep visualization and
  playback policy out of the core. The demo's inlet, outlet and walls are not
  the same setup as the DOP's periodic baseline.
- `src/lbm_hdk/`: the SOP cooks geometry; the DOP owns time and persistent
  per-object SIM state. Keep SDK types, geometry translation, time conversion,
  registration and serialization in the adapters. The shim is not a second
  source of truth for the numerical model.
- `tests/`: Catch2 regressions. `python/` is diagnostic tooling, not solver
  code. The Qt stub under `gui/` is not a root CMake target.
  `third_party/DPA_ImageProcessing/` is vendored; avoid incidental edits.

## Solver and artist controls

1. Identify which configuration you are changing and write down the timestep
   order. Distinguish old/streamed `f` from post-collision `fstar`; name the
   state each stage reads and writes. Check direction ordering, solid and open
   boundaries, corner precedence and exclusive writes under OpenMP.
2. For changes to equilibria, forcing, collision, moments or boundaries, give
   the baseline formula or reference and the proposed difference. Identify the
   density and momentum conventions, the units and any force correction.
   Describe expected effects on mass, momentum, viscosity, compressibility and
   stability where applicable. State the assumptions behind any claim about
   the recovered equations; if recovery is not established, say so.
3. For each artist control, document what it does on screen, units, defaults,
   useful range, invalid-input behavior, interactions and whether a change
   applies live or after reset. Preserve a neutral setting that reproduces
   the baseline where practical. Make clamps, damping, resets and other
   stabilizers visible rather than silently masking failures. A relaxation
   clamp or Mach estimate is not a stability guarantee.
4. Keep distinct changes separable. If a stability intervention changes the
   baseline, provide a before/after comparison and identify the tradeoff.
   Add diagnostics appropriate to the case: finite populations and moments,
   density range, peak speed/Mach, mass, signed momentum and step count.

## Houdini

- Keep the SOP's `grid_x`, `grid_y`, `f0…f8`, `density` and `v` contract
  distinct from the DOP point output, which does not expose populations and
  exports scaled `v`. Treat attribute or parameter changes as changes to
  saved scenes. Document units and reset or migration requirements.
- Keep mutable DOP state per object. Preserve deep-copy semantics, cache
  invalidation, reset and substep behavior. If persistent state changes,
  review the `LBM1` format, versioning and reload behavior; never assume
  derived point geometry is the restart state. Use a dedicated Empty Object
  until replacement of existing `Geometry` data is explicitly redesigned.
- Build against the target Houdini version and its supported compiler/ABI.
  Follow `README_HDK_LBM.md` for `SOP_LBM` and `SIM_LBM`. Test registration,
  point counts, attribute types and values, positions and velocity units,
  cold start/reset, equal elapsed time with different DOP substeps, scrubbing
  and replay, .sim save/reload and two independent objects. Compare a
  matched DOP case to the headless core for the same lattice step count.
  Report build, plugin load and runtime checks separately.

## Build and validate

CMake 3.22+ and C++20 are required. Core configuration finds OpenMP, Boost and
TBB. The viewer defaults on and additionally needs OpenImageIO, OpenEXR,
OpenGL/GLU and GLUT. HDK defaults off. Use separate out-of-tree build
directories for core tests, viewer and HDK.

    cmake -S . -B /path/to/build-lbm-tests \
      -DDPALBM_BUILD_VIEWER=OFF -DDPALBM_BUILD_HDK=OFF -DBUILD_TESTING=ON
    cmake --build /path/to/build-lbm-tests --parallel
    /path/to/build-lbm-tests/bin/dpalbm_tests --list-tests
    /path/to/build-lbm-tests/bin/dpalbm_tests
    ctest --test-dir /path/to/build-lbm-tests -N

Catch2 v3.8.1 is fetched at configure time. For offline builds, pass
`-DFETCHCONTENT_SOURCE_DIR_CATCH2=/path/to/Catch2-v3.8.1`. Check CTest discovery
before relying on it. With `BUILD_TESTING=ON`, run
`ctest --test-dir <build> --output-on-failure` and treat zero tests as a
failure. Run the newly built test binary directly when debugging discovery;
do not use the checked-in `test_runner`. Do not count disabled cases or
assertion-free placeholders as coverage.

For numerical work, add small, deterministic cases on the active solver path.
Start with equilibrium preservation and exact periodic wraparound. Test finite
values, mass and signed momentum with justified tolerances in a closed,
unforced baseline; account for fluxes or sources in other configurations.
Add cases specific to the change, such as wall/inlet corners or force-only
momentum increments, and use a reference case when claiming physical fidelity.
Check one and several OpenMP threads when parallel behavior is involved.
For artist-facing work, compare the unchanged baseline and a tuned example at
the same resolution, step count and initial conditions. Record parameter
values, tolerances and observed behavior. Check viewer input and image output
when touching the viewer; a headless core test does not cover those paths.

## Working agreement

- Inspect the target branch, applicable guidance, existing work and active
  callers before editing. In an audit, do not edit project files; build and
  run experiments in scratch space. Do not commit, push, install into a user
  Houdini profile, update dependencies or change public/cache interfaces
  outside the authorized scope.
- For parallel work, agree on the interface and validation plan first. Give
  each worker a nonoverlapping component or file set. Assign one integrator
  to review interactions and run the final checks. Avoid broad refactors or
  unrelated binary, cache, image and generated-file changes.
- Update the applicable README when commands, controls or workflows change.
  Document numerical departures next to the implementation or in a linked
  note, clearly separating reference behavior, intentional choices and open
  questions. Label examples as examples, not validation.
- Report the commit, configuration, exact commands, what ran and what did
  not, test/assertion counts when relevant, and remaining numerical or
  integration risks. Do not report an unavailable HDK, unrun viewer,
  zero-test CTest invocation or attractive image as a passing check.
