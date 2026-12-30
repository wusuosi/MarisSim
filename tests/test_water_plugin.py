"""Check the stand-alone water plugin and portable per-view data contract."""
import json
import os
import re
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PLUGIN = ROOT / "unreal/Plugins/MarisWater"


class WaterPluginTests(unittest.TestCase):
    def test_one_way_dependency(self):
        plugin = json.loads((PLUGIN / "MarisWater.uplugin").read_text())
        modules = {m["Name"]: m for m in plugin["Modules"]}
        self.assertEqual(modules["MarisWater"]["LoadingPhase"], "PostConfigInit")
        self.assertEqual(modules["MarisWaterEditor"]["Type"], "Editor")
        for rules in (PLUGIN / "Source").glob("*/*.Build.cs"):
            self.assertNotIn("MarisSimCore", rules.read_text())
        core = json.loads((PLUGIN.parent / "MarisSimCore/MarisSimCore.uplugin").read_text())
        self.assertIn({"Name": "MarisWater", "Enabled": True}, core["Plugins"])
        self.assertTrue((PLUGIN / "Shaders/Private/MarisWater.usf").is_file())

    def test_shader_parameters_are_individually_declared(self):
        # UE's shader parameter parser skips comma-separated declarations,
        # even if a standalone HLSL compiler accepts them.
        cpp = (PLUGIN / "Source/MarisWater/Private/MarisWaterView.cpp").read_text()
        shader = (PLUGIN / "Shaders/Private/MarisWater.usf").read_text()
        fields = re.findall(r"SHADER_PARAMETER(?:_RDG_\w+)?\([^,]+, (Water\w+)\)", cpp)
        self.assertGreater(len(fields), 10)
        for field in fields:
            self.assertRegex(shader, rf"(?m)^(?:Texture2D|float|float4|StructuredBuffer<float4>) {field};$")

    def test_setup_uses_the_live_projection_and_an_explicit_profile(self):
        # SetupView runs before UE saves its unjittered matrix. The cached
        # getter silently reports identity here, even for an off-axis lens.
        source = (PLUGIN / "Source/MarisWater/Private/MarisWaterView.cpp").read_text()
        setup = source.split("void FMarisWaterView::SetupView(", 1)[1].split(
            "void FMarisWaterView::SubscribeToPostProcessingPass(", 1)[0]
        self.assertIn("ComputeProjectionNoAAMatrix()", setup)
        self.assertNotIn(".GetViewToClipNoAA()", setup)
        self.assertIn("UsesLabExposure()", setup)
        shader = (PLUGIN / "Shaders/Private/MarisWater.usf").read_text()
        self.assertRegex(shader, r"(?m)^float WaterLab;$")
        self.assertIn("LabExposure(", shader)

    def test_four_pilot_maps(self):
        cpp = (PLUGIN / "Source/MarisWater/Private/MarisWaterSubsystem.cpp").read_text()
        paths = re.findall(r'Package==TEXT\("(/MarisEnv_[^"]+)"\)', cpp)
        lab = "/MarisEnv_Tu160Sim2Real/Maps/"
        self.assertCountEqual(paths, [lab + name for name in (
            "L_Tu160Sim2RealPool", "L_Play2RigidReplay", "L_Play2OpticalFixture", "L_Play5OpticalFixture")])
        for path in paths:
            self.assertTrue((PLUGIN.parent / path.split("/")[1] / "Content/Maps" / (Path(path).name + ".umap")).is_file())

    def test_view_packets(self):
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / "preview"
            subprocess.run(["g++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-fopenmp", "-I", PLUGIN / "Source/MarisWater/Public",
                            ROOT / "tests/water_preview.cpp", "-o", exe], check=True)
            subprocess.run([exe], check=True, capture_output=True,
                           env=dict(os.environ, OMP_WAIT_POLICY="PASSIVE"))
