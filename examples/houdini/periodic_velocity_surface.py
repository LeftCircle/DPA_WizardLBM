"""Build, validate and save the 512-square periodic D2Q9 velocity demo."""
import argparse
import math
from pathlib import Path

from periodic_d2q9_smoke import menu, parm, setup

N = 512
CENTER = N // 2
WEIGHTS = (4/9,) + (1/9,) * 4 + (1/36,) * 4

# Native Grid SOP inputs are in XY, centered at the origin and one unit apart.
# Both the seed and display grid convert coordinates, not point numbers, to IDs.
GRID_COORDS = f"""
i@grid_x = int(round(@P.x + {(N - 1) / 2}));
i@grid_y = int(round(@P.y + {(N - 1) / 2}));
i@lbm_cell = i@grid_x + {N} * i@grid_y;
"""
SEED = GRID_COORDS + f"""
f@f_multiplier = (i@grid_x == {CENTER} && i@grid_y == {CENTER}) ? 1.05 : 1.0;
""" + "\n".join(f"f@f{q} = f@f_multiplier * {w:.17g};"
                for q, w in enumerate(WEIGHTS))
CELL_ID = f"i@lbm_cell = i@grid_x + {N} * i@grid_y;"
HEIGHT = GRID_COORDS + """
// Fast path for the solver's row-major output; coordinate lookup is the
// fallback if an import or upstream edit changes point order.
int id = i@lbm_cell;
int src = id;
int src_id = -1;
if (src >= 0 && src < npoints(1))
    src_id = point(1, "lbm_cell", src);
if (src_id != id)
    src = findattribval(1, "point", "lbm_cell", id);
i@lbm_missing = src < 0;
vector velocity = 0;
if (src >= 0)
{
    velocity = point(1, "v", src);
    f@lbm_density = point(1, "density", src);
}
v@lbm_velocity = set(velocity.x, 0, velocity.y);
f@lbm_speed = length(velocity);
float h = chf("height_scale") * f@lbm_speed;
@P = set(@P.x, h, @P.y);  // Map simulation XY to Houdini world XZ.
@Cd = lerp(set(0.04, 0.17, 0.29), set(1.0, 0.72, 0.20),
           clamp(f@lbm_speed * 40.0, 0.0, 1.0));
"""


def grid(parent, name):
    node = parent.createNode("grid", name)
    menu(node, "Orientation", "XY Plane")
    parm(node, "Rows").set(N)
    parm(node, "Columns").set(N)
    node.parmTuple("size").set((N - 1, N - 1))
    return node


def point_wrangle(parent, name, source, code):
    node = parent.createNode("attribwrangle", name)
    node.setInput(0, source)
    menu(node, "Run Over", "Points")
    node.parm("snippet").set(code)
    return node


def cook(node):
    geo = node.geometry()
    errors = node.errors()
    if errors:
        raise RuntimeError(f"{node.path()}: {'; '.join(errors)}")
    return geo


def check_seed(node):
    geo = cook(node)
    ids = geo.pointIntAttribValues("lbm_cell")
    if len(ids) != N*N or set(ids) != set(range(N*N)):
        raise RuntimeError("The seed grid must have each cell exactly once")
    center_index = ids.index(CENTER + N*CENTER)
    for q, weight in enumerate(WEIGHTS):
        values = geo.pointFloatAttribValues(f"f{q}")
        if not math.isclose(values[center_index], 1.05*weight, abs_tol=1e-7):
            raise RuntimeError(f"Center f{q} is not 105% of its rest value")
        if any(not math.isclose(value, weight, abs_tol=1e-7)
               for index, value in enumerate(values) if index != center_index):
            raise RuntimeError(f"A noncenter f{q} differs from its rest value")
    print(f"PASS seed: {N*N} cells, only ({CENTER},{CENTER}) is +5%", flush=True)


def build(hou, height_scale):
    obj = hou.node("/obj")
    seed_obj = obj.createNode("geo", "lbm_seed", run_init_scripts=False)
    base_seed = grid(seed_obj, "seed_grid_512")
    pulse = point_wrangle(seed_obj, "center_population_pulse", base_seed, SEED)
    out_seed = seed_obj.createNode("null", "OUT_LBM_SEED")
    out_seed.setInput(0, pulse)
    out_seed.setDisplayFlag(True)
    seed_obj.setDisplayFlag(False)
    seed_obj.layoutChildren()
    check_seed(out_seed)

    reader, solver = setup(hou, seeded=True, nx=N, ny=N, tau=0.9, spacing=1.0,
                           seed_sop=out_seed)
    dop = solver.parent()
    parm(dop, "Cache Simulation").set(1)
    parm(dop, "Cache Memory (MB)").set(384)
    view = reader.parent()
    base_surface = grid(view, "surface_grid_512")
    sim_ids = point_wrangle(view, "index_lattice_by_cell", reader, CELL_ID)
    height = point_wrangle(view, "velocity_to_height", base_surface, HEIGHT)
    height.setInput(1, sim_ids)
    height.addSpareParmTuple(hou.FloatParmTemplate(
        "height_scale", "Height Scale", 1, default_value=(height_scale,),
        min=0.0, max=1024.0, min_is_strict=True))
    out = view.createNode("null", "OUT_VELOCITY_SURFACE")
    out.setInput(0, height)
    out.setDisplayFlag(True)
    out.setRenderFlag(True)
    view.setCurrent(True, clear_all_selected=True)
    view.layoutChildren()
    obj.layoutChildren()
    hou.playbar.setFrameRange(1, 48)
    hou.playbar.setPlaybackRange(1, 48)
    return out, solver


def check_surface(out, solver, height_scale):
    geo = cook(out)
    if solver.errors():
        raise RuntimeError(f"{solver.path()}: {'; '.join(solver.errors())}")
    missing = geo.pointIntAttribValues("lbm_missing")
    if len(missing) != N*N or any(missing):
        raise RuntimeError("Display grid did not match all 262,144 lattice cells")
    if len(geo.prims()) != (N - 1)**2:
        raise RuntimeError("Display grid must be a connected 511×511 quad mesh")
    speeds = geo.pointFloatAttribValues("lbm_speed")
    positions = geo.pointFloatAttribValues("P")
    if not all(math.isfinite(s) and s >= 0 for s in speeds) or max(speeds) <= 0:
        raise RuntimeError("The preview frame has no finite nonzero motion")
    if not all(math.isclose(h, height_scale*s, rel_tol=1e-5, abs_tol=1e-5)
               for h, s in zip(positions[1::3], speeds, strict=True)):
        raise RuntimeError("A vertex height does not equal Height Scale × speed")
    print(f"PASS surface: {N*N} mapped points; peak speed {max(speeds):.6g}; "
          f"peak height {max(positions[1::3]):.6g}", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("output", type=Path)
    p.add_argument("--preview-frame", type=int, default=8)
    p.add_argument("--height-scale", type=float, default=256)
    p.add_argument("--scene-path-file", type=Path, help=argparse.SUPPRESS)
    args = p.parse_args()
    path = args.output.resolve()
    if path.suffix.lower() not in {".hip", ".hiplc", ".hipnc"}:
        p.error("the output path must end with .hip, .hiplc or .hipnc")
    if any(path.with_suffix(s).exists() for s in (".hip", ".hiplc", ".hipnc")):
        p.error(f"refusing to overwrite {path.stem}")
    if not path.parent.is_dir():
        p.error(f"output directory does not exist: {path.parent}")
    if not 2 <= args.preview_frame <= 48:
        p.error("--preview-frame must be between 2 and 48")
    if not math.isfinite(args.height_scale) or args.height_scale < 0:
        p.error("--height-scale must be finite and nonnegative")

    import hou
    out, solver = build(hou, args.height_scale)
    # Cook sequentially so the preview is the simulated state, not a static map.
    for frame in range(1, args.preview_frame + 1):
        hou.setFrame(frame)
        cook(out)
        print(f"Cooked frame {frame}", flush=True)
    check_surface(out, solver, args.height_scale)
    hou.hipFile.save(str(path))
    saved = hou.hipFile.path()
    if args.scene_path_file is not None:
        args.scene_path_file.write_text(saved + "\n", encoding="utf-8")
    print(f"Saved {saved}", flush=True)


if __name__ == "__main__":
    main()
