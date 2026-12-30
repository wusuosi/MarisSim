"""Reproducible live Editor captures. Use the editor's Remote Python, never a game session."""

import argparse
import json
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAPS = (
    "L_Tu160Sim2RealPool",
    "L_Play2RigidReplay",
    "L_Play2OpticalFixture",
    "L_Play5OpticalFixture",
)
CAMERAS = {
    "C01": ((-499, -356, 250), (20, 12, -42), 88),
    "C02": ((-489, 268, 44), (20, -42, -12), 80),
    "C03": ((-422, -325, -104), (24, -210, -110), 68),
    "C04": ((-191, -225, -24), (-145, -155, -27), 56),
    "C05": ((75, -386, -38), (75, -150, -42), 67),
    "C06": ((-267, -194, -75), (-128, -150, 2), 68),
    "C07": ((389, -187, 29), (-58, 34, 233), 84),
    "C08": ((219, -78, -36), (-80, 26, -92), 73),
}
PREFIX = "/MarisEnv_Tu160Sim2Real/Maps/"
BUFFERS = "BaseColor,Roughness,Metallic,WorldNormal"
CVARS = [
    "r.BufferVisualizationDumpFrames",
    "r.BufferVisualizationOverviewTargets",
    "ShowFlag.LightingOnlyOverride",
    "r.Lumen.Visualize",
    "ShowFlag.VisualizeLumen",
]


def connect(node, engine):
    sys.path.insert(
        0, str(engine / "Plugins/Experimental/PythonScriptPlugin/Content/Python")
    )
    import remote_execution as re

    c = re.RemoteExecutionConfig()
    c.multicast_bind_address = "0.0.0.0"
    r = re.RemoteExecution(c)
    r.start()
    try:
        for _ in range(45):
            time.sleep(0.1)
            matches = [
                n
                for n in r.remote_nodes
                if n["node_id"] == node
                and Path(n["project_root"]).resolve() == ROOT / "unreal"
            ]
            if len(matches) == 1:
                break
        else:
            raise RuntimeError("Expected the selected MarisSim editor")
        r.open_command_connection(node)
        return r
    except BaseException:
        r.stop()
        raise


PRELUDE = """import unreal as u,json,os
lev=u.get_editor_subsystem(u.LevelEditorSubsystem)
ed=u.get_editor_subsystem(u.UnrealEditorSubsystem)
actors=u.get_editor_subsystem(u.EditorActorSubsystem)
k=lev.get_active_viewport_config_key()
w=ed.get_editor_world()
def cmd(s):u.SystemLibrary.execute_console_command(w,s)
def cv(s):return u.SystemLibrary.get_console_variable_string_value(s)
def report(x):print('QA_JSON '+json.dumps(x))
def get(label):return [a for a in actors.get_all_level_actors() if a.get_actor_label()==label]
def info():
 p,r=lev.get_level_viewport_camera_info(k)
 return dict(map=w.get_path_name().split('.')[0],key=str(k),game=lev.editor_get_game_view(k),pos=[p.x,p.y,p.z],rot=[r.pitch,r.yaw,r.roll],fov=lev.get_level_viewport_fov(k))
def throttle(state=None):
 obj=u.get_default_object(u.load_class(None,'/Script/UnrealEd.EditorPerformanceSettings'))
 key='bThrottleCPUWhenNotForeground'
 if state is not None:obj.set_editor_property(key,state,u.PropertyAccessChangeNotifyMode.NEVER)
 return obj.get_editor_property(key)
def guard():
 if lev.is_in_play_in_editor() or ed.get_game_world() is not None:raise RuntimeError('PIE')
 pk=u.EditorLoadingAndSavingUtils
 d=pk.get_dirty_map_packages()+pk.get_dirty_content_packages()
 if d:raise RuntimeError('Dirty '+str(d))
"""


def run(r, src):
    res = r.run_command("exec(" + repr(PRELUDE + src) + ",{})")
    if not res["success"]:
        raise RuntimeError(res["result"])
    for a in res["output"]:
        if a["output"].startswith("QA_JSON "):
            return json.loads(a["output"][8:])


def capture(r, args):
    start = run(
        r,
        "guard()\nreport(dict(info(),cvars={x:cv(x) for x in "
        + repr(CVARS)
        + "},selected=[a.get_path_name() for a in actors.get_selected_level_actors()]))",
    )
    if not start["map"].startswith(PREFIX):
        raise ValueError(start)
    path = args.path.resolve() / args.stage
    path.mkdir(parents=True, exist_ok=True)

    def reset():
        run(
            r,
            "\n".join(
                f"cmd({name + ' ' + value!r})" for name, value in start["cvars"].items()
            ),
        )

    def load(level):
        ok = run(r, f"guard()\nreport(lev.load_level({level!r}))")
        if not ok:
            raise RuntimeError(level)

    try:
        for level in args.levels:
            folder = path / level
            folder.mkdir(exist_ok=False)
            load(PREFIX + level)
            # In-memory struct changes only. Never save or dirty the map.
            run(
                r,
                """guard()
actors.select_nothing()
lev.editor_set_game_view(True,k)
s=get('Lab_Exposure')[0].settings
s.auto_exposure_min_brightness=4.5
s.auto_exposure_max_brightness=4.5
s.auto_exposure_bias=-2.
guard()""",
            )
            time.sleep(args.wait * 2)
            for key in args.cameras:
                pos, aim, fov = CAMERAS[key]
                run(
                    r,
                    f"""guard()
p=u.Vector{pos}
lev.set_level_viewport_fov({fov},k)
lev.set_level_viewport_camera_info(p,u.MathLibrary.find_look_at_rotation(p,u.Vector{aim}),k)
lev.editor_invalidate_viewports()""",
                )
                modes = ["Lit"]
                if not args.quick and key in ("C01", "C04", "C07"):
                    modes.append("LightingOnly")
                if not args.quick and key in ("C02", "C06"):
                    modes.append("ReflectionView")
                for mode in modes:
                    dump = (
                        not args.quick
                        and mode == "Lit"
                        and key in ("C01", "C03", "C04")
                    )
                    cmds = []
                    if dump:
                        cmds += [
                            "r.BufferVisualizationOverviewTargets " + BUFFERS,
                            "r.BufferVisualizationDumpFrames 1",
                        ]
                    if mode == "LightingOnly":
                        cmds += ["ShowFlag.LightingOnlyOverride 1"]
                    if mode == "ReflectionView":
                        cmds += ["ShowFlag.VisualizeLumen 1", "r.Lumen.Visualize 4"]
                    if cmds:
                        run(r, "\n".join(f"cmd({x!r})" for x in cmds))
                    time.sleep(args.wait)
                    stem = key if mode == "Lit" else key + "_" + mode
                    file = folder / (stem + ".png")
                    state = run(
                        r,
                        """guard()
s=get('Lab_Exposure')[0].settings
report(dict(info(),ev=[s.auto_exposure_min_brightness,s.auto_exposure_max_brightness,s.auto_exposure_bias],
   front=s.lumen_front_layer_translucency_reflections,cvars={v:cv(v) for v in """
                        + repr(CVARS)
                        + """}))""",
                    )
                    if (
                        state["map"] != PREFIX + level
                        or state["key"] != start["key"]
                        or state["ev"] != [4.5, 4.5, -2.0]
                        or abs(state["fov"] - fov) > 0.1
                        or max(abs(a - b) for a, b in zip(pos, state["pos"])) > 0.1
                    ):
                        raise RuntimeError(state)
                    run(
                        r,
                        f"""import builtins
builtins._lookdev_task=u.AutomationLibrary.take_high_res_screenshot(1440,810,{str(file)!r},delay=0.12)""",
                    )
                    required = [file] + (
                        [folder / (key + "_" + q + ".png") for q in BUFFERS.split(",")]
                        if dump
                        else []
                    )
                    for _ in range(240):
                        time.sleep(0.12)
                        if all(
                            p.is_file()
                            and p.read_bytes().endswith(b"IEND\xaeB\x60\x82")
                            for p in required
                        ) and run(
                            r,
                            "import builtins\nreport(builtins._lookdev_task.is_task_done())",
                        ):
                            break
                    else:
                        raise RuntimeError("No complete capture " + str(file))
                    (folder / (stem + ".json")).write_text(
                        json.dumps(dict(state, mode=mode, aim=aim), indent=2)
                    )
                    print(level, stem, flush=True)
                    if cmds:
                        reset()
    finally:
        reset()
        load(start["map"])
        run(
            r,
            f"""p,y,b={start["rot"]}
lev.set_level_viewport_fov({start["fov"]},k)
lev.set_level_viewport_camera_info(u.Vector(*{start["pos"]}),u.Rotator(pitch=p,yaw=y,roll=b),k)
lev.editor_set_game_view({start["game"]},k)
actors.set_selected_level_actors([a for a in actors.get_all_level_actors() if a.get_path_name() in {start["selected"]!r}])
guard()""",
        )


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("path", type=Path)
    cli.add_argument("stage")
    cli.add_argument("--node", required=True)
    cli.add_argument(
        "--engine", type=Path, default=Path.home() / "UE/5.9.0-preview2/Engine"
    )
    cli.add_argument("--levels", nargs="+", choices=MAPS, default=MAPS)
    cli.add_argument(
        "--cameras", nargs="+", choices=list(CAMERAS), default=list(CAMERAS)
    )
    cli.add_argument("--quick", action="store_true")
    cli.add_argument("--wait", type=float, default=1.25)
    args = cli.parse_args()
    if not args.stage.isidentifier() or not (ROOT / ".git").is_dir():
        raise ValueError("Invalid stage or checkout")
    session = connect(args.node, args.engine)
    previous = None
    try:
        previous = run(session, "guard()\nreport(throttle())")
        if previous:
            run(session, "throttle(False)")
        capture(session, args)
    finally:
        try:
            if previous:
                run(session, "throttle(True)")
        finally:
            session.stop()
