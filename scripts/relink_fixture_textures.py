"""UE commandlet for the six broken pre-migration lab texture references.

Default is read-only. Opt-in repair changes only empty inputs of existing nodes.
"""

import json
import os
from pathlib import Path

import unreal

materials = "/MarisAssets_Common/Materials/LabPool6x3"
textures = "/MarisAssets_Common/Textures/LabPool6x3"
repair = os.environ.get("MARIS_RELINK_LAB_TEXTURES") == "1"
registry = unreal.AssetRegistryHelpers.get_asset_registry()
registry.scan_paths_synchronous([materials, textures], True)
slots = {
    "BC": unreal.MaterialProperty.MP_BASE_COLOR,
    "R": unreal.MaterialProperty.MP_ROUGHNESS,
    "N": unreal.MaterialProperty.MP_NORMAL,
}
plan = {}
for key, prefix in (("M_Galvanized", "T_Galvanized"), ("M_Rubber", "T_RubberMat")):
    mat = unreal.load_asset(f"{materials}/{key}")
    if not mat:
        raise RuntimeError(f"Missing {key}")
    inputs = []
    for suffix, prop in slots.items():
        path = f"{textures}/{prefix}_{suffix}"
        tex = unreal.load_asset(path)
        if not isinstance(tex, unreal.Texture2D):
            raise TypeError("Missing texture " + path)
        node = unreal.MaterialEditingLibrary.get_material_property_input_node(mat, prop)
        if not isinstance(node, unreal.MaterialExpressionTextureSample):
            raise TypeError("Unexpected graph topology for " + path)
        existing = node.get_editor_property("texture")
        if existing != tex and not (repair and existing is None):
            raise RuntimeError(f"{key} {suffix} expects {path}, got {existing}")
        inputs.append((node, tex, existing is None))
    plan[key] = (mat, inputs)

report = {}
for key, (mat, inputs) in plan.items():
    changed = any(missing for _, _, missing in inputs)
    pm = mat.get_editor_property("phys_material")
    if changed:
        mat.modify()
        for node, tex, missing in inputs:
            if missing:
                node.modify()
                node.set_editor_property("texture", tex)
        unreal.MaterialEditingLibrary.recompile_material(mat)
        if mat.get_editor_property("phys_material") != pm:
            raise RuntimeError("Physical material changed")
        if not unreal.EditorAssetLibrary.save_loaded_asset(mat, only_if_is_dirty=False):
            raise RuntimeError("Save failed " + key)
    sources = []
    for node, tex, _ in inputs:
        if node.get_editor_property("texture") != tex:
            raise RuntimeError("Texture readback failed")
        sources.append(tex.get_path_name())
    report[key] = {
        "changed": changed,
        "physical_material": pm.get_path_name() if pm else None,
        "textures": sources,
    }
Path(os.environ["MARIS_TEXTURE_REPORT"]).write_text(json.dumps(report, indent=2))
