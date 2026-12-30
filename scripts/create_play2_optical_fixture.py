"""Build once, then re-open read-only. Keep both previous UE maps untouched."""

import json
import os
from pathlib import Path

import unreal

ROOT = "/MarisEnv_Tu160Sim2Real"
AIRCRAFT = ROOT + "/Exclusive/SM_Tu160_55cm"
POST = "/Engine/BasicShapes/Cylinder"
POST_MATERIAL = "/MarisAssets_Common/Materials/LabPool6x3/M_Dark"
project = Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()))
tag = os.environ.get("MARIS_FIXTURE_RECORDING", "play2")
if tag not in ("play2", "play5"):
    raise ValueError("Unexpected recording")
config = json.loads(
    (project.parent / "configs/sim2real" / f"{tag}_fixture.json").read_text()
)
if config["recording"] != tag:
    raise ValueError("Inconsistent recording")
dest = config["map"]
if dest != ROOT + "/Maps/L_" + tag.capitalize() + "OpticalFixture":
    raise ValueError("Unexpected fixture map path")
package = (
    project / "Plugins" / ROOT[1:] / "Content/Maps" / (dest.rsplit("/", 1)[1] + ".umap")
)
level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
editor = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
create = not package.exists() and not unreal.EditorAssetLibrary.does_asset_exist(dest)
if not level.load_level(ROOT + "/Maps/L_Tu160Sim2RealPool" if create else dest):
    raise RuntimeError("Load failed")


def world_name():
    return editor.get_editor_world().get_path_name().split(".")[0]


def resource(name):
    obj = unreal.load_asset(name)
    if not obj:
        raise RuntimeError("Missing asset " + name)
    return obj


def mesh_path(tag):
    if tag == 160:
        return AIRCRAFT
    if tag == 163:
        return "/Engine/BasicShapes/Cube"
    return POST


def spawn(spec):
    tag = spec["semantic_id"]
    inst = actors.spawn_actor_from_class(
        unreal.StaticMeshActor,
        unreal.Vector(*spec["translation_cm"]),
        unreal.Quat(*spec["rotation_xyzw"]).rotator(),
    )
    inst.set_actor_scale3d(unreal.Vector(*spec["scale"]))
    inst.set_actor_label(spec["label"])
    labels = [f"AcousticSem:{tag}"]
    if tag == 164:
        labels.append("AcousticMat:Rubber")
    inst.set_editor_property("tags", labels)
    comp = inst.get_component_by_class(unreal.StaticMeshComponent)
    comp.set_static_mesh(resource(mesh_path(tag)))
    if tag != 160:
        comp.set_material(0, resource(POST_MATERIAL))
    comp.set_collision_enabled(unreal.CollisionEnabled.QUERY_ONLY)


def xyz(vec):
    return [vec.x, vec.y, vec.z]


def verify(spec):
    tag = spec["semantic_id"]
    matched = [
        a
        for a in actors.get_all_level_actors()
        if a.get_actor_label() == spec["label"]
        and f"AcousticSem:{tag}" in list(map(str, a.tags))
    ]
    if len(matched) != 1:
        raise RuntimeError(f"Unexpected number of actors with semantic {tag}")
    actor = matched[0]
    if tag == 164 and "AcousticMat:Rubber" not in list(map(str, actor.tags)):
        raise RuntimeError("Unbound cable jacket")
    comp = actor.get_component_by_class(unreal.StaticMeshComponent)
    mesh = comp.get_editor_property("static_mesh")
    if mesh != resource(mesh_path(tag)):
        raise RuntimeError("Mesh mismatch")
    t = comp.get_world_transform()
    q = xyz(t.rotation) + [t.rotation.w]
    dot = sum(a * b for a, b in zip(q, spec["rotation_xyzw"]))
    center, extent = actor.get_actor_bounds(False)
    state = {
        "name": actor.get_actor_label(),
        "semantic_id": tag,
        "tags": list(map(str, actor.tags)),
        "location": xyz(t.translation),
        "rotation": q,
        "scale": xyz(t.scale3d),
        "mesh": mesh.get_path_name(),
        "bounds_center": xyz(center),
        "bounds_half": xyz(extent),
    }
    unreal.log("PLAY2 check " + str(state))
    if (
        (t.translation - unreal.Vector(*spec["translation_cm"])).length() > 0.01
        or (t.scale3d - unreal.Vector(*spec["scale"])).length() > 1.0e-5
        or abs(abs(dot) - 1) > 0.000001
    ):
        raise RuntimeError("Unexpected target pose")
    return state


def lab_assignments(repair):
    """Restore the exact pre-migration lab slots on the two owned fixture maps."""
    if world_name() != dest:
        raise RuntimeError("Only the two replay maps may be changed")
    path = project.parent / "configs/sim2real/lab_bindings.json"
    mapping = json.loads(path.read_text())["slots"]
    surface_ids = {"Lab_RubberMat": 165, "Lab_Bottom": 166}
    slots = {key: [] for key in mapping}
    for obj in actors.get_all_level_actors():
        label = obj.get_actor_label()
        if label not in mapping:
            continue
        for comp in obj.get_components_by_class(unreal.StaticMeshComponent):
            slots[label].append((obj, comp))
    pending = []
    for label, group in slots.items():
        item = mapping[label]
        if len(group) != item["count"]:
            raise RuntimeError(f"Lab actor count mismatch {label}")
        target = resource(
            "/MarisAssets_Common/Materials/LabPool6x3/" + item["material"]
        )
        for obj, comp in group:
            mat = comp.get_material(0)
            tags = list(map(str, obj.tags))
            tag = surface_ids.get(label)
            if tag and any(
                v.startswith("AcousticSem:") and v != f"AcousticSem:{tag}" for v in tags
            ):
                raise RuntimeError("Unrecognized semantic tag " + label)
            needs_tag = tag and f"AcousticSem:{tag}" not in tags
            if label == "water_surface" and (
                "AcousticWater" not in tags or comp.get_editor_property("cast_shadow")
            ):
                raise RuntimeError("Unexpected water mapping or shadow")
            # The perforated optical mat is 1 cm above the structural pool floor.
            # Trace against the backing instead of treating the cover as an opaque slab.
            needs_layer = label == "Lab_RubberMat" and "AcousticIgnore" not in tags
            if label == "Lab_Bottom" and "AcousticIgnore" in tags:
                raise RuntimeError("Pool backing must remain in the acoustic scene")
            if mat != target or needs_tag or needs_layer:
                if not repair:
                    raise RuntimeError(
                        "Unresolved lab material or semantic ID " + label
                    )
                if (
                    mat != target
                    and mat
                    and mat.get_name() not in ("WorldGridMaterial", "DefaultMaterial")
                ):
                    raise RuntimeError(f"Preserving custom material on {label}")
                pending.append((obj, comp, target, tag))
    for obj, comp, material, tag in pending:
        obj.modify()
        comp.modify()
        comp.set_material(0, material)
        if tag:
            labels = list(map(str, obj.tags))
            if f"AcousticSem:{tag}" not in labels:
                labels.append(f"AcousticSem:{tag}")
            if tag == 165 and "AcousticIgnore" not in labels:
                labels.append("AcousticIgnore")
            obj.set_editor_property("tags", labels)
    return len(pending), sum(len(v) for v in slots.values())


if create:
    if world_name() != ROOT + "/Maps/L_Tu160Sim2RealPool":
        raise RuntimeError("Source mismatch")
    if not unreal.EditorLoadingAndSavingUtils.save_map(editor.get_editor_world(), dest):
        raise RuntimeError("Could not create optical fixture")
    if not level.load_level(dest) or world_name() != dest:
        raise RuntimeError("Cannot open new map")
    for spec in config["actors"]:
        spawn(spec)
    for spec in config["actors"]:
        verify(spec)
    lab_assignments(True)
    if not level.save_current_level():
        raise RuntimeError("Cannot save new map")
if world_name() != dest:
    raise RuntimeError("Active map mismatch")
for sid in {spec["semantic_id"] for spec in config["actors"]}:
    count = sum(
        f"AcousticSem:{sid}" in list(map(str, item.tags))
        for item in actors.get_all_level_actors()
    )
    if count != sum(spec["semantic_id"] == sid for spec in config["actors"]):
        raise RuntimeError(f"Unexpected number of instances for {sid}")
if not create and os.environ.get("MARIS_RELINK_FIXTURE_MAPS") == "1":
    for spec in config["actors"]:
        verify(spec)
    changes, _ = lab_assignments(True)
    if changes and not level.save_current_level():
        raise RuntimeError("Cannot save fixture lab materials")
_, lab_count = lab_assignments(False)
report = {
    "verified_lab_material_slots": lab_count,
    "optical_mat": 165,
    "acoustic_backing": 166,
    "map": world_name(),
    "created": create,
    "actors": [verify(a) for a in config["actors"]],
}
Path(os.environ["PLAY2_LEVEL_REPORT"]).write_text(json.dumps(report, indent=2))
