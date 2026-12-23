# 512×512 D2Q9 velocity surface

From this checkout run on Linux with a local Houdini/HDK installation:

```sh
bash examples/houdini/run_periodic_smoke.sh /opt/hfs22.0.368 \
  --demo "$HOME/lbm_velocity_demo.hip"
```

The command builds the plug-ins in a temporary profile, generates the
network in `hython`, cooks through frame 8, checks the mesh, and saves a
new scene. Run the printed `bash …/launch_velocity_demo.sh` command to
open it with the same plug-ins. The saved scene needs those plug-ins, so
keep the scratch directory for as long as you use this launcher. If an
existing local installation already registers both LBM nodes, you can
also run `hython examples/houdini/periodic_velocity_surface.py OUTPUT.hip`
from the repository without rebuilding.

- `/obj/lbm_seed`: a 512×512 grid and a wrangle that sets the nine resting
  populations. Cell `(256, 256)` uses `1.05 × f_i` for every direction; it
  begins at density 1.05 and zero velocity. Because 512 is even, this picks
  one of the four middle cells. All other cells begin at density 1.
- `/obj/lbm_dops`: periodic D2Q9, one lattice step per frame
  at 24 fps, no additional forces or boundaries.
- `/obj/lbm_view`: a DOP Import and a connected 512×512 quad grid
  (262,144 points, 261,121 quads). Each grid point uses the LBM velocity
  from its integer cell coordinates. **Velocity to Height → Height
  Scale** multiplies speed into world Y displacement. The simulation's
  XY plane maps to the display grid's XZ plane. The displacement is an
  unsigned speed visualization, not a simulated free-surface elevation.

The builder accepts `--preview-frame` and `--height-scale` after the
output path. For a clearer view of the small pulse, zoom around the
middle of the grid and play forward. Jump to frame 1 to see it unfold;
the scene saves the network, not a baked simulation cache.
