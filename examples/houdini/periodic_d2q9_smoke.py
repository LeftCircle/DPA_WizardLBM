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


def setup(hou, seeded):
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
        seed_obj = obj.createNode("geo", "lbm_seed", run_init_scripts=False)
        seed = seed_obj.createNode("python", "make_seed")
        seed.parm("python").set(Path(__file__).with_name(
            "periodic_d2q9_seed.py").read_text(encoding="utf-8"))
        out_seed = seed_obj.createNode("null", "OUT_LBM_SEED")
        out_seed.setInput(0, seed)
        if len(out_seed.geometry().points()) != 48:
            raise RuntimeError(f"{seed.path()}: expected 48 seed points; {seed.errors()}")
        geo = dop.createNode("sopgeo", "attach_seed")
        geo.setInput(0, empty)
        set_seed_source(geo, out_seed.path())
        seed_obj.layoutChildren()
        upstream = geo

    solver = dop.createNode("dpa_lbm_solver", "periodic_d2q9")
    for name, value in dict(nx=8, ny=6, rho=1, ux=0, uy=0, tau=2,
                            rate=24, spacing=0.25, bump=0).items():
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


def expected(x, y, stepped, seeded):
    if stepped and seeded:
        diagonal = 6 * 0.01 / 1.01
        if (x, y) == (0, 0):
            return (1.01, diagonal, diagonal, 0.0)
        if (x, y) == (6, 4):
            return (1.01, -diagonal, -diagonal, 0.0)
        if (x, y) == (7, 5):
            return (0.98, 0.0, 0.0, 0.0)
    return (1.0, 0.0, 0.0, 0.0)


def check(hou, reader, solver, frame, seeded):
    hou.setFrame(frame)
    geo = reader.geometry()
    errors = reader.errors() + solver.errors()
    if errors:
        raise RuntimeError(f"Frame {frame}: {'; '.join(errors)}")
    points = geo.points()
    if len(points) != 48:
        raise RuntimeError(f"Frame {frame}: expected 48 imported points, got {len(points)}")
    seen = set()
    for p in points:
        x, y = (p.attribValue(attr) for attr in ("grid_x", "grid_y"))
        if (x, y) in seen or not (0 <= x < 8 and 0 <= y < 6):
            raise RuntimeError(f"Frame {frame}: invalid or duplicate coordinate {(x, y)}")
        seen.add((x, y))
        got = (p.attribValue("density"), *p.attribValue("v"), *p.position())
        want = (*expected(x, y, frame == 2, seeded), 0.25*x, 0.25*y, 0.0)
        if not all(math.isclose(a, b, rel_tol=0, abs_tol=1e-5)
                   for a, b in zip(got, want, strict=True)):
            raise RuntimeError(f"Frame {frame}, cell {(x, y)}: expected "
                               f"(density, v, P) {want}, got {got}")
    print(f"PASS frame {frame}: 48 points, density, velocity and positions", flush=True)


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
    for frame in (1, 2):
        check(hou, reader, solver, frame, seeded=not args.equilibrium)
    hou.setFrame(1)
    hou.hipFile.save(str(output))
    print(f"Saved {hou.hipFile.path()}", flush=True)


if __name__ == "__main__":
    main()
