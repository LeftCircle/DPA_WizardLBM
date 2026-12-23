"""Exercise the periodic D2Q9 DOP lifecycle in a fresh headless Houdini session."""
import argparse
from contextlib import contextmanager
import math
from pathlib import Path
import sys
import tempfile
import traceback

from periodic_d2q9_smoke import first_mismatch, parm, reference_shapes, setup, snapshot


def require_match(actual, expected, context):
    if error := first_mismatch(actual, expected):
        raise RuntimeError(f"{context}: {error}")


def identify_step(rows, reference, context):
    matches = [step for step, shape in enumerate(reference)
               if first_mismatch(rows, shape) is None]
    if len(matches) != 1:
        raise RuntimeError(f"{context}: expected a unique scalar-reference lattice "
                           f"step (0 through {len(reference) - 1}), found {matches}")
    return matches[0]


def start_scene(hou, *, substeps=1, rate=24):
    hou.hipFile.clear(suppress_save_prompt=True)
    reader, solver = setup(hou, seeded=True)
    dop = solver.parent()
    parm(dop, "Substeps").set(substeps)
    parm(dop, "Cache Simulation").set(1)
    solver.parm("rate").set(rate)
    return dop, reader, solver


def capture(hou, reader, solver, frames):
    return {frame: snapshot(hou, reader, solver, frame) for frame in frames}


def check_reference_run(rows, reference, label):
    first_frame = min(rows)
    first_step = identify_step(rows[first_frame], reference, f"{label}, frame {first_frame}")
    for frame, shape in rows.items():
        step = first_step + frame - first_frame
        if step >= len(reference):
            raise RuntimeError(f"{label}: reference is too short for lattice step {step}")
        require_match(shape, reference[step], f"{label}, frame {frame}, lattice step {step}")
    return first_step


def reset_replay(hou, _cache_dir):
    dop, reader, solver = start_scene(hou)
    frames = tuple(range(1, 7))
    reference = list(reference_shapes(True, max_step=12))
    baseline = capture(hou, reader, solver, frames)
    step = check_reference_run(baseline, reference, "initial run")
    # Scrub backwards before forcing a fresh forward replay.
    for frame in (4, 2, 6):
        require_match(snapshot(hou, reader, solver, frame), baseline[frame],
                      f"scrub to frame {frame}")
    hou.setFrame(1)
    parm(dop, "Reset Simulation").pressButton()
    replay = capture(hou, reader, solver, frames)
    for frame in frames:
        require_match(replay[frame], baseline[frame], f"reset replay, frame {frame}")
    print(f"PASS reset-replay: frames 1–6 replayed, first visible lattice step {step}",
          flush=True)


def substeps(hou, _cache_dir):
    frames = tuple(range(1, 7))
    reference = list(reference_shapes(True, max_step=12))
    runs = {}
    for count in (1, 4):
        dop, reader, solver = start_scene(hou, substeps=count)
        rows, times = {}, {}
        for frame in frames:
            rows[frame] = snapshot(hou, reader, solver, frame)
            times[frame] = dop.simulation().time()
        first_step = check_reference_run(rows, reference, f"{count} DOP substeps")
        runs[count] = rows, times, first_step
        print(f"INFO {count} substeps: frame 1 has simulation time {times[1]:.12g}, "
              f"lattice step {first_step}", flush=True)

    rows1, times1, startup1 = runs[1]
    rows4, times4, startup4 = runs[4]
    for frame in frames:
        if not math.isclose(times1[frame], times4[frame], rel_tol=0, abs_tol=1e-8):
            raise RuntimeError(f"frame {frame}: simulation timestamps differ with "
                               f"substeps ({times1[frame]} vs {times4[frame]})")
    # A real start-time discrepancy must not be hidden by comparing frame 1
    # from one run to frame 2 from the other.
    if startup1 != startup4:
        raise RuntimeError(f"startup mismatch at the same timestamp: lattice step "
                           f"{startup1} (1 substep) versus {startup4} (4 substeps)")
    if startup1 != 0:
        raise RuntimeError(f"simulation time zero should expose lattice step 0; got {startup1}")
    for frame in frames:
        require_match(rows4[frame], rows1[frame], f"substep equivalence, frame {frame}")
    print("PASS substeps: 1 and 4 substeps match at the same timestamps, frames 1–6",
          flush=True)


def write_sim(hou, dop, path, frame):
    # Use a Dynamics ROP: DOP Network's Initial State documents its file
    # format as supported. Write exactly one whole simulation state, not SOP
    # geometry or a sequence that could provide the continuation frames.
    # https://www.sidefx.com/docs/houdini/nodes/out/dop.html
    if path.exists():
        raise RuntimeError(f"refusing to overwrite {path}")
    rop = hou.node("/out").createNode("dop", "lbm_checkpoint")
    for label, value in (
        ("DOP Path", dop.path()),
        ("Output File", path.as_posix()),
        ("Output Every Sim Frame Using $SF", 0),
        ("Initialize Simulation OPs", 0),
    ):
        parm(rop, label).set(value)
    hou.setFrame(frame)
    rop.render(frame_range=(frame, frame), ignore_inputs=True)
    if not path.is_file() or not path.stat().st_size:
        raise RuntimeError(f"Dynamics ROP did not produce .sim at {path}")


def remainder_checkpoint(lattice_steps):
    # At 30 steps/s and 24 fps the budget is 1.25 lattice steps/frame.
    # A frame immediately before a two-step jump has some carry. Reloading
    # with a lost carry would advance only one step at the next frame.
    candidates = (frame for frame in sorted(lattice_steps) if frame > 1 and
                  lattice_steps.get(frame + 1, -1) == lattice_steps[frame] + 2 and
                  frame + 2 in lattice_steps)
    if (checkpoint := next(candidates, None)) is None:
        raise RuntimeError(f"30 steps/s run did not expose a fractional-carry checkpoint: "
                           f"{lattice_steps}")
    return checkpoint


def cache_continuation(hou, cache_dir):
    rate = 30
    frames = tuple(range(1, 10))
    dop, reader, solver = start_scene(hou, rate=rate)
    reference = list(reference_shapes(True, max_step=16, rate=rate))
    baseline = capture(hou, reader, solver, frames)
    step = {frame: identify_step(rows, reference, f"uninterrupted frame {frame}")
            for frame, rows in baseline.items()}
    checkpoint = remainder_checkpoint(step)
    # Sanity check the uninterrupted scheduler around the save. This rules out
    # a missing or extra lattice step being repeated in both branches.
    phase = {quarter for quarter in range(4) if all(
        step[frame] - step[1] == (5 * (frame - 1) + quarter) // 4 for frame in frames)}
    if len(phase) != 1:
        raise RuntimeError(f"unexpected uninterrupted 1.25 steps/frame schedule: {step}")

    # Recreate the source and advance only to the checkpoint. This keeps the
    # save independent of earlier scrubbing or future cache entries.
    dop, reader, solver = start_scene(hou, rate=rate)
    saved = capture(hou, reader, solver, range(1, checkpoint + 1))[checkpoint]
    require_match(saved, baseline[checkpoint], f"save run, frame {checkpoint}")
    path = cache_dir / "lbm_checkpoint.sim"
    write_sim(hou, dop, path, checkpoint)
    print(f"INFO saved .sim at frame {checkpoint}, lattice step {step[checkpoint]}: {path}",
          flush=True)

    # https://www.sidefx.com/docs/houdini/nodes/obj/dopnet.html
    # Fresh network: use the checkpoint as Initial State (not Playback
    # Simulation). Offset the DOP start to the checkpoint's global frame so
    # the comparison is against the same subsequent timeline.
    dop, reader, solver = start_scene(hou, rate=rate)
    parm(dop, "Start Frame").set(checkpoint)
    parm(dop, "Initial State").set(path.as_posix())
    require_match(snapshot(hou, reader, solver, checkpoint), baseline[checkpoint],
                  f"load .sim initial state, frame {checkpoint}")

    # Make sure the state advances after loading. A static playback of the
    # checkpoint or a reset to the default seed must not pass this check.
    for frame in (checkpoint + 1, checkpoint + 2):
        require_match(snapshot(hou, reader, solver, frame), baseline[frame],
                      f"resumed from .sim, frame {frame}, lattice step {step[frame]}")
    print(f"PASS cache-continuation: reloaded .sim and matched uninterrupted frames "
          f"{checkpoint + 1} and {checkpoint + 2}; first resumed frame advanced "
          "two lattice steps with fractional carry", flush=True)


def independent_objects(hou, _cache_dir):
    dop, seeded_reader, solver = start_scene(hou)
    # Use one Empty Object DOP to create both objects. This distinguishes
    # per-object solver state from whether two separate branches were merged.
    seed_attach = solver.inputs()[0]
    creator = seed_attach.inputs()[0]
    parm(creator, "Object Name").set("lbm_grid_$SNOBJ")
    parm(creator, "Number of Objects").set(2)
    # Discover the actual names after a topology-only cook. Houdini 22.0.368
    # starts $SNOBJ at 1 here, so don't assume a particular first suffix.
    group = parm(seed_attach, "Group")
    group.set("__lbm_probe_no_seed__")
    parm(seeded_reader, "Objects").set("lbm_grid_*")
    hou.setFrame(1)
    parm(dop, "Reset Simulation").pressButton()
    seeded_reader.geometry()
    names = sorted(obj.name() for obj in dop.simulation().objects())
    if len(names) != 2 or len(set(names)) != 2 or not all(
            name.startswith("lbm_grid_") for name in names):
        raise RuntimeError(f"Expected two distinct LBM DOP objects, found {names}")
    seeded_name, unseeded_name = names
    group.set(seeded_name)
    parm(seeded_reader, "Objects").set(seeded_name)
    unseeded_reader = hou.copyNodesTo((seeded_reader,), seeded_reader.parent())[0]
    parm(unseeded_reader, "DOP Network").set(dop.path())
    parm(unseeded_reader, "Objects").set(unseeded_name)
    hou.setFrame(1)
    parm(dop, "Reset Simulation").pressButton()
    print(f"INFO independent-objects: seeded {seeded_name}, control {unseeded_name}",
          flush=True)

    frames = tuple(range(1, 7))
    reference = list(reference_shapes(True, max_step=12))
    rest = next(reference_shapes(False))
    seeded_rows = {}
    for frame in frames:
        try:
            seeded_rows[frame] = snapshot(hou, seeded_reader, solver, frame)
            unseeded_rows = snapshot(hou, unseeded_reader, solver, frame)
        except RuntimeError as error:
            objects = [(obj.name(), sorted(obj.subData().keys()))
                       for obj in dop.simulation().objects()]
            raise RuntimeError(f"{error}; DOP objects and subdata: {objects}") from error
        if frame == 1:
            seed_owners = [obj.name() for obj in dop.simulation().objects()
                           if "LBMInitialState" in obj.subData()]
            if seed_owners != [seeded_name]:
                raise RuntimeError(f"Expected seed data only on {seeded_name}, got {seed_owners}")
        require_match(unseeded_rows, rest,
                      f"unseeded object beside seeded object, frame {frame}")
        # Reading the other object must not alter or advance the first one.
        require_match(snapshot(hou, seeded_reader, solver, frame), seeded_rows[frame],
                      f"seeded object after reading its neighbor, frame {frame}")
    first_step = check_reference_run(seeded_rows, reference, "seeded object beside unseeded object")
    if all(first_mismatch(shape, rest) is None for shape in seeded_rows.values()):
        raise RuntimeError("independence fixture did not produce distinct objects")
    print(f"PASS independent-objects: one solver kept the seeded and unseeded objects "
          f"distinct for frames 1–6, first seeded step {first_step}", flush=True)


@contextmanager
def cache_workspace(parent):
    if parent is None:
        with tempfile.TemporaryDirectory(prefix="dpalbm-lifecycle-") as value:
            yield Path(value).resolve()
    else:
        parent = parent.resolve()
        parent.mkdir(parents=True, exist_ok=True)
        yield Path(tempfile.mkdtemp(prefix="dpalbm-lifecycle-", dir=parent)).resolve()


CASES = {
    "reset-replay": reset_replay,
    "substeps": substeps,
    "cache-continuation": cache_continuation,
    "independent-objects": independent_objects,
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--case", action="append", choices=CASES,
                        help="Repeat to run multiple cases; default is all four.")
    parser.add_argument("--cache-dir", type=Path,
                        help="Keep .sim artifacts in a new subdirectory under this path.")
    args = parser.parse_args()
    import hou

    failures = 0
    print(f"Houdini {hou.applicationVersionString()}", flush=True)
    with cache_workspace(args.cache_dir) as workspace:
        # Deduplicate preserving order, so repeated case names cannot accidentally
        # overwrite the same cache artifact.
        for label in dict.fromkeys(args.case or CASES):
            print(f"RUN {label}", flush=True)
            try:
                CASES[label](hou, workspace)
            except Exception:
                failures += 1
                print(f"FAIL {label}", file=sys.stderr, flush=True)
                traceback.print_exc()
    return int(failures > 0)


if __name__ == "__main__":
    sys.exit(main())
