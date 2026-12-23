# Periodic 2D LBM: Houdini smoke scene

This is a manual scene recipe, not a saved HIP file. Use a build that supports
the named initial-population input. Install and load the plug-ins following
[the HDK README](../../README_HDK_LBM.md). The recipe's Houdini execution
needs to be checked against the target Houdini build.

## Run without the GUI (Linux)

From a checkout of the milestone branch, run:

    bash examples/houdini/run_periodic_smoke.sh /opt/hfs22.0.368

Replace the path with your installed Houdini build. The script stages the
committed checkout in a temporary directory, directs both DSOs there, and
runs separate `hython` processes for the equilibrium and seeded scenes.
It checks registration and all 48 points on two consecutive frames,
and saves a scene for each passing case. The seeded case identifies whether
frame 1 exposes the initial state or one lattice step, then requires frame 2
to match exactly one further step of the independent reference. It prints the output directory
and an isolated launch command for optional inspection. Failures exit nonzero.
This is a first-step smoke test, not the cache-reload or substep checks below.
A local Houdini runtime and license are required; cloud validation cannot
replace the first run against the target build.

## Run the lifecycle checks without the GUI

After the smoke scenes pass, reuse their isolated plug-ins with the same
Houdini build. Pass the scratch directory printed by the smoke runner:

    bash examples/houdini/run_periodic_lifecycle.sh /opt/hfs22.0.368 /tmp/wizardlbm.XXXXXX

By default this runs reset/replay, equivalent elapsed time at different
substep counts, .sim cache continuation, and two independent DOP objects.
Use `--case reset-replay`, `--case substeps`, `--case cache-continuation`,
or `--case independent-objects` to isolate a failure. These checks are
separate from the smoke test and require a local Houdini runtime.

## 1. Make the periodic baseline

1. Set project FPS to **24**. At object level create a **DOP Network** named
   `lbm_dops`. On its **Simulation** tab, use **Start Frame = 1**,
   **Scale Time = 1**, **Substeps = 1**, and leave **Initial State** blank.
2. Inside it, add an [Empty Object][empty]. Set **Object Name** to `lbm_grid`,
   **Activation** to `$ST == 0`, **Number of Objects** to **1** and enable
   **Solve on Creation Frame**. Connect the object stream through
   **DPA LBM Solver** to the network's default output:

       Empty Object -> DPA LBM Solver -> Output

   Set **Grid Width = 8**, **Grid Height = 6**, **Initial Density = 1**,
   both initial velocities to **0**, **Density Perturbation = 0**,
   **Relaxation Time = 2**, **Lattice Steps per Second = 24**, and
   **Cell Size = 0.25**. Do not add boundaries, forces, or extra solvers.
3. Create a separate Geometry object `lbm_view`. Inside it make a
   [DOP Import SOP][import] named `read_lattice` and give it the display flag.
   Use **DOP Network** `/obj/lbm_dops`, **Objects** `lbm_grid`,
   **Import Style** **Fetch Geometry from DOP Network** and **Geometry Data
   Path** `Geometry`. Leave packing and position/geometry transforms off;
   preserve the solver's `v` rather than replacing it with computed object
   velocity. Inspect the points in the Geometry Spreadsheet.
4. Reset the DOP Network and advance from the start in order. Expect 48 points
   on XY, indexed from `(0,0)` to `(7,5)`, with positions
   `P = (0.25*grid_x, 0.25*grid_y, 0)`, `density ≈ 1` and `v ≈ 0`
   at initialization and after subsequent steps.

## 2. Supply explicit initial populations

1. Create a separate Geometry object `lbm_seed`. Inside it make a
   [Python SOP][python] named `make_seed` with no inputs. Paste the contents of
   [`periodic_d2q9_seed.py`](periodic_d2q9_seed.py) into it. Connect its output
   to a Null SOP named `OUT_LBM_SEED`. Before wiring DOPs, verify the Null has
   48 points, integer point attributes `grid_x` and `grid_y`, and scalar
   float point attributes `f0` through `f8`. The seed branch must not read
   `/obj/lbm_dops` or its output.
2. Insert a [SOP Geometry DOP][sopgeo] in the object stream:

       Empty Object -> SOP Geometry -> DPA LBM Solver -> Output

   Enable **Use External SOP** and set **SOP Path** to
   `/obj/lbm_seed/OUT_LBM_SEED`. Leave **Primitive Group** empty and
   **Use Object Transform** off. Set **Default Operation** to **Set Initial**,
   **Data Name** to `LBMInitialState`, and **Unique Data Name** off.
   `LBMInitialState` is input data attached to the object. It must not be
   named `Geometry`: that is the solver's persistent state and the output
   the DOP Import SOP reads.
3. **Reset Simulation** on the DOP Network and return to its start frame.
   In DOP Details for `lbm_grid`, look for both `LBMInitialState` and
   `Geometry`. The initialization solve consumes the nine populations per
   cell and derives their moments. Changes to the seed or grid settings need
   a reset. To go back to the solver's equilibrium parameters, remove the SOP
   Geometry DOP from the object stream and reset again.

The D2Q9 direction order of `f0…f8` is
`(0,0), (+1,0), (0,+1), (-1,0), (0,-1), (+1,+1), (-1,+1), (-1,-1), (+1,-1)`.
Edit `POPULATION_OFFSETS` or insert a Point Wrangle before `OUT_LBM_SEED` to
adjust the individual populations. For example, a **Point Wrangle** that
changes a single cell can add `0.01` to `f1` and subtract it from `f0` at
`grid_x == 3 && grid_y == 2` to add local +X momentum without adding mass.
Remove such edits for the reference checks below. Every coordinate must
appear exactly once, all nine values must be finite, and their sum at each
cell must be positive and finite. Start with small changes; a valid input
is not necessarily a stable one.

## 3. Verify the corner fixture

The fixture starts with density 1 and zero momentum everywhere, even
though the populations at `(7,5)` are not at equilibrium. It subtracts
0.04 from `f0` and adds 0.02 to each of `f5` and `f7`. With `dt=1` and
`tau=2`, the first collision leaves half of each offset. Streaming sends
the +X/+Y offset across **both** periodic edges to `(0,0)`. The opposite
diagonal streams to `(6,4)`, and the resting offset stays at `(7,5)`.

Compare the Geometry Spreadsheet at the initial state and after exactly
one lattice step. Do not assume the first visible frame is the unadvanced state: in Houdini
22.0.368, an earlier solver build exposed the one-step corner signal on
frame 1. With the startup timing fix, the lifecycle test requires the
unadvanced state at simulation time zero for both substep counts. The second and third columns below describe the imported point attributes
after one lattice step, regardless of the displayed frame number:

| Cell | `density` | `v` (Houdini units/second) |
|---|---:|---|
| `(0,0)` | 1.01 | `(+0.05940594, +0.05940594, 0)` |
| `(6,4)` | 1.01 | `(-0.05940594, -0.05940594, 0)` |
| `(7,5)` | 0.98 | `(0, 0, 0)` |
| All others | 1.00 | `(0, 0, 0)` |

Compare with an absolute tolerance of `1e-5` to allow the SOP float
storage and displayed rounding. Before the first step all 48 cells should
instead read `density ≈ 1, v ≈ 0`. The appearance of the corner signal
after one step distinguishes a genuinely imported non-equilibrium seed
from a reset to equilibrium. The velocity magnitudes here include the
scale factor `Cell Size * Lattice Steps per Second = 6`.

## Additional Houdini checks

- Reset and replay. Scrub back through cached frames and verify the same
  `(grid_x, grid_y)` rows, positions and moments; do not compare row order.
- Reset and compare **Substeps = 1** against **Substeps = 2** at the
  same elapsed simulation times. Compare complete coordinate-keyed snapshots
  starting at initialization, then after one step and several steps.
- Save a `.sim` snapshot after an advance, reload it with the same plug-in
  build and compare the loaded points and one continued step against an
  uninterrupted run. Playback alone does not test continuation.
- Add a second Empty Object with a distinct name (for example
  `lbm_control`), merge the noninteracting object streams, and restrict
  the SOP Geometry DOP's **Group** to `lbm_grid`. Use separate DOP Import
  SOPs for the two objects. Check that only the seeded object shows the
  corner signal and that replay does not cross-contaminate the objects.
- Try an invalid seed such as renaming `f8` or omitting one cell. Reset;
  expect failed initialization, not fallback to equilibrium. Restore the
  valid seed and reset again.

[empty]: https://www.sidefx.com/docs/houdini/nodes/dop/emptyobject.html
[import]: https://www.sidefx.com/docs/houdini/nodes/sop/dopimport.html
[sopgeo]: https://www.sidefx.com/docs/houdini/nodes/dop/sopgeo.html
[python]: https://www.sidefx.com/docs/houdini/hom/pythonsop.html
