"""Build and test the periodic D2Q9 scene from a fresh hython process."""
import argparse
import math
from pathlib import Path


def normalized(value):
    return "".join(c for c in value.casefold() if c.isalnum())


def parm(node, label):
    matches = [p for p in node.parms()
               if normalized(p.parmTemplate().label()) == normalized(label)]
    if len(matches) != 1:
        available = ", ".join(f"{p.name()} ({p.parmTemplate().label()})"
                              for p in node.parms())
        raise RuntimeError(f"{node.path()}: expected one {label!r}; found "
                           f"{len(matches)}. Parameters: {available}")
    return matches[0]


def menu(node, label, choice):
    set_menu(parm(node, label), choice)


def set_menu(p, choice):
    for index, candidate in enumerate(p.menuLabels()):
        if normalized(candidate) == normalized(choice):
            try:
                p.set(p.menuItems()[index])
            except TypeError:
                p.set(index)
            selected = p.eval()
            if selected not in (index, p.menuItems()[index]):
                raise RuntimeError(f"{p.path()}: failed to select {choice!r}; got {selected!r}")
            return
    raise RuntimeError(f"{p.path()}: {choice!r} not in {p.menuLabels()}")


def set_seed_source(node, sop_path):
    # SOP Geometry has parmop_* controls with identical display labels.
    # Set the actual parameters by their internal names, not the UI labels.
    parameters = {
        "usesoppath": 1,
        "soppath": sop_path,
        "usetransform": 0,
        "dataname": "LBMInitialState",
        "uniquedataname": 0,
    }
    handles = {name: node.parm(name) for name in (*parameters, "defaultparmop")}
    missing = [name for name, p in handles.items() if p is None]
    if missing:
        raise RuntimeError(f"{node.path()}: missing SOP Geometry parameters: {', '.join(missing)}")
    for name, value in parameters.items():
        handles[name].set(value)
    set_menu(handles["defaultparmop"], "Set Initial")


def setup(hou, seeded, *, nx=8, ny=6, tau=2, spacing=0.25, seed_sop=None):
    for category, name in ((hou.sopNodeTypeCategory(), "dpa_lbm_demo"),
                           (hou.dopNodeTypeCategory(), "dpa_lbm_solver")):
        if hou.nodeType(category, name) is None:
            raise RuntimeError(f"Plug-in did not register {name}")
    obj = hou.node("/obj")
    hou.setFps(24)
    hou.setFrame(1)
    dop = obj.createNode("dopnet", "lbm_dops")
    for label, value in (("Start Frame", 1), ("Scale Time", 1),
                         ("Substeps", 1), ("Initial State", "")):
        parm(dop, label).set(value)

    empty = dop.createNode("emptyobject", "lbm_grid")
    parm(empty, "Object Name").set("lbm_grid")
    parm(empty, "Activation").setExpression("$ST == 0", hou.exprLanguage.Hscript)
    parm(empty, "Number of Objects").set(1)
    parm(empty, "Solve on Creation Frame").set(1)
    upstream = empty
    if seeded:
        if seed_sop is None:
            seed_obj = obj.createNode("geo", "lbm_seed", run_init_scripts=False)
            seed = seed_obj.createNode("python", "make_seed")
            seed.parm("python").set(Path(__file__).with_name(
                "periodic_d2q9_seed.py").read_text(encoding="utf-8"))
            out_seed = seed_obj.createNode("null", "OUT_LBM_SEED")
            out_seed.setInput(0, seed)
            if len(out_seed.geometry().points()) != 48:
                raise RuntimeError(f"{seed.path()}: expected 48 seed points; {seed.errors()}")
            seed_obj.layoutChildren()
            seed_sop = out_seed
        geo = dop.createNode("sopgeo", "attach_seed")
        geo.setInput(0, empty)
        set_seed_source(geo, seed_sop.path())
        upstream = geo

    solver = dop.createNode("dpa_lbm_solver", "periodic_d2q9")
    for name, value in dict(nx=nx, ny=ny, rho=1, ux=0, uy=0, tau=tau,
                            rate=24, spacing=spacing, bump=0).items():
        solver.parm(name).set(value)
    solver.setInput(0, upstream)
    outputs = [n for n in dop.children() if n.type().name() == "output"]
    out = outputs[0] if outputs else dop.createNode("output", "output")
    out.setInput(0, solver)

    view = obj.createNode("geo", "lbm_view", run_init_scripts=False)
    reader = view.createNode("dopimport", "read_lattice")
    menu(reader, "Import Style", "Fetch Geometry from DOP Network")
    for label, value in (("DOP Network", dop.path()), ("Objects", "lbm_grid"),
                         ("Geometry Data Path", "Geometry"), ("Do Not Trigger Simulation", 0),
                         ("Pack Geometry Before Merging", 0),
                         ("Transform Geometry With Position Data", 0),
                         ("Transform Geometry With Geometry Data", 0),
                         ("Add to Existing Velocity Attributes", 1)):
        parm(reader, label).set(value)
    reader.setDisplayFlag(True)
    reader.setRenderFlag(True)
    dop.layoutChildren()
    obj.layoutChildren()
    return reader, solver


NX, NY = 8, 6
DIRECTIONS = ((0, 0), (1, 0), (0, 1), (-1, 0), (0, -1),
              (1, 1), (-1, 1), (-1, -1), (1, -1))
WEIGHTS = (4 / 9,) + (1 / 9,) * 4 + (1 / 36,) * 4
CORNER_OFFSETS = (-0.04, 0, 0, 0, 0, 0.02, 0, 0.02, 0)


def moments(populations):
    rho = sum(populations)
    ux = sum(cx * f for (cx, _), f in zip(DIRECTIONS, populations)) / rho
    uy = sum(cy * f for (_, cy), f in zip(DIRECTIONS, populations)) / rho
    return rho, ux, uy


def reference_shapes(seeded, *, max_step=2, rate=24):
    # Small independent reference for the fixed smoke fixture: dt=1, tau=2.
    grid = {(x, y): WEIGHTS for y in range(NY) for x in range(NX)}
    if seeded:
        grid[NX - 1, NY - 1] = tuple(w + df for w, df in zip(WEIGHTS, CORNER_OFFSETS))
    for step in range(max_step + 1):
        shape = {}
        for (x, y), f in grid.items():
            rho, ux, uy = moments(f)
            shape[x, y] = (rho, 0.25 * rate * ux, 0.25 * rate * uy,
                           0.0, 0.25*x, 0.25*y, 0.0)
        yield shape
        if step == max_step:
            break
        streamed = {cell: [0.0] * 9 for cell in grid}
        for (x, y), f in grid.items():
            rho, ux, uy = moments(f)
            for q, ((cx, cy), w) in enumerate(zip(DIRECTIONS, WEIGHTS)):
                cu = cx * ux + cy * uy
                feq = w * rho * (1 + 3*cu + 4.5*cu*cu - 1.5*(ux*ux + uy*uy))
                streamed[(x + cx) % NX, (y + cy) % NY][q] = (f[q] + feq) / 2
        grid = streamed


def snapshot(hou, reader, solver, frame):
    hou.setFrame(frame)
    geo = reader.geometry()
    errors = reader.errors() + solver.errors()
    if errors:
        raise RuntimeError(f"Frame {frame}: {'; '.join(errors)}")
    points = geo.points()
    if len(points) != NX * NY:
        raise RuntimeError(f"Frame {frame}: expected {NX * NY} imported points, got {len(points)}")
    rows = {}
    for p in points:
        x, y = (p.attribValue(attr) for attr in ("grid_x", "grid_y"))
        if (x, y) in rows or not (0 <= x < NX and 0 <= y < NY):
            raise RuntimeError(f"Frame {frame}: invalid or duplicate coordinate {(x, y)}")
        rows[x, y] = (p.attribValue("density"), *p.attribValue("v"), *p.position())
    return rows


def first_mismatch(rows, expected):
    for cell, want in expected.items():
        got = rows[cell]
        if not all(math.isclose(a, b, rel_tol=0, abs_tol=1e-5)
                   for a, b in zip(got, want, strict=True)):
            return f"cell {cell}: expected (density, v, P) {want}, got {got}"
    return None


def verify(hou, reader, solver, seeded):
    reference = list(reference_shapes(seeded))
    first = snapshot(hou, reader, solver, 1)
    if not seeded:
        for frame, rows in ((1, first), (2, snapshot(hou, reader, solver, 2))):
            if error := first_mismatch(rows, reference[0]):
                raise RuntimeError(f"Frame {frame}, equilibrium: {error}")
            print(f"PASS frame {frame}: 48 equilibrium points", flush=True)
        return

    # The first DOP Import cook can expose the seed or the first advanced
    # state. Require a whole-grid match, then exactly one further lattice step.
    errors = [first_mismatch(first, reference[step]) for step in (0, 1)]
    matches = [step for step, error in enumerate(errors) if error is None]
    if len(matches) != 1:
        raise RuntimeError(f"Frame 1 did not uniquely match seeded step 0 or 1: "
                           f"step 0: {errors[0]}; step 1: {errors[1]}")
    step = matches[0]
    print(f"PASS frame 1: 48 points match seeded lattice step {step}", flush=True)
    if error := first_mismatch(snapshot(hou, reader, solver, 2), reference[step + 1]):
        raise RuntimeError(f"Frame 2, expected seeded lattice step {step + 1}: {error}")
    print(f"PASS frame 2: 48 points match seeded lattice step {step + 1}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="New HIP path")
    parser.add_argument("--equilibrium", action="store_true", help="Run without seed geometry")
    args = parser.parse_args()
    import hou

    output = args.output.resolve()
    if output.suffix.lower() not in {".hip", ".hiplc", ".hipnc"}:
        parser.error("output must end in .hip, .hiplc or .hipnc")
    if any(output.with_suffix(s).exists() for s in (".hip", ".hiplc", ".hipnc")):
        parser.error(f"refusing to overwrite an existing scene named {output.stem}")
    reader, solver = setup(hou, seeded=not args.equilibrium)
    verify(hou, reader, solver, seeded=not args.equilibrium)
    hou.setFrame(1)
    hou.hipFile.save(str(output))
    print(f"Saved {hou.hipFile.path()}", flush=True)


if __name__ == "__main__":
    main()
