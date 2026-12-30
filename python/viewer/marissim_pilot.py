#!/usr/bin/env python3
"""Interactive MarisSim BlueROV2 Pilot & Opto-Acoustic Capture Console."""

from __future__ import annotations

import uuid
import argparse
from datetime import datetime
import os
from pathlib import Path
import sys
import time

os.environ.setdefault("MPLBACKEND", "Agg")
os.environ.setdefault("DISPLAY", ":1")

import matplotlib.pyplot as plt
import numpy as np

MARIS_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(MARIS_ROOT / "python"))

from marissim import MarisEnv, PolarFanProjector  # noqa: E402

CLARITIES = ["PoolClear", "OpenOcean", "CoastalHarbor", "TurbidEstuary", "SiltStorm"]


class MarisPilotApp:
    """Supports interactive Tkinter + keyboard flight OR --smoke-test headless capture."""

    def __init__(self, args: argparse.Namespace) -> None:
        self.args = args
        self.out_dir = Path(args.out_dir)
        self.out_dir.mkdir(parents=True, exist_ok=True)
        self.proj_lf = PolarFanProjector(512, 512, 130.0, 0.1, 15.0, out_h=340, out_w=580)
        self.proj_hf = PolarFanProjector(512, 512, 60.0, 0.1, 10.0, out_h=340, out_w=340)

        self.env = MarisEnv(ue_map=args.ue_map, show_viewport=not args.smoke_test)
        sensors = [
            {"type": "UnderwaterCamera", "id": "rgb_left", "offset_m": [0.24, 0.06, 0.04], "width": 512, "height": 512},
            {"type": "UnderwaterCamera", "id": "rgb_right", "offset_m": [0.24, -0.06, 0.04], "width": 512, "height": 512},
            {"type": "OptiXFLSSonar", "id": "fls_lf", "offset_m": [0.25, 0.0, -0.02], "mode": "LF", "backend": "ELEMENT_HQ", "range_max_m": 15.0, "output_gt": True},
            {"type": "OptiXFLSSonar", "id": "fls_hf", "offset_m": [0.25, 0.0, -0.02], "mode": "HF", "backend": "ELEMENT_HQ", "range_max_m": 10.0},
        ]
        self.cfg_name = "vehicles/bluerov2_standard_6t.json" if args.vehicle == "standard_6t" else "vehicles/bluerov2_heavy_8t.json"
        self.num_thr = 6 if args.vehicle == "standard_6t" else 8
        self.env.spawn_vehicle("rov0", self.cfg_name, pose=[-4.2, 0.0, -2.5, 0.0, 0.0, 0.0], sensors=sensors)
        for _ in range(8):
            self.env.step()

    def save_capture(self, st: dict, tag: str = "manual") -> Path:
        tel = st["agents"]["rov0"]
        fig, axes = plt.subplots(1, 3, figsize=(14, 4.5), facecolor="#0d1117")
        axes[0].imshow(tel["rgb_left"])
        axes[0].set_title(f"RGB Left (Depth={tel['depth']['depth_m']:.2f}m)", color="#e6edf3")
        axes[1].imshow(self.proj_lf.project_rgb(tel["fls_lf"][0]))
        axes[1].set_title("M1200d LF Fan (130 deg)", color="#e6edf3")
        axes[2].imshow(self.proj_hf.project_rgb(tel["fls_hf"][0]))
        axes[2].set_title("M1200d HF Fan (60 deg)", color="#e6edf3")
        for ax in axes:
            ax.axis("off")
        fig.tight_layout()
        out_path = self.out_dir / f"pilot_{tag}_{datetime.now().strftime('%Y%m%d_%H%M%S')}.png"
        fig.savefig(out_path, dpi=120, facecolor=fig.get_facecolor())
        plt.close(fig)
        return out_path

    def run_smoke_test(self) -> int:
        # Fly forward for 12 ticks, toggle LED, switch clarity, save capture
        self.env.set_lights("rov0", enabled=True, intensity=50000.0, cone_deg=40.0)
        thrust = [0.7, 0.7, 0.7, 0.7] + [0.0] * (self.num_thr - 4)
        st = None
        for _ in range(12):
            st = self.env.step(thrusters={"rov0": thrust}, dt=0.02)
        assert st is not None
        out = self.save_capture(st, tag="smoke")
        assert out.is_file() and out.stat().st_size > 10000
        tel = st["agents"]["rov0"]
        assert tel["rgb_left"].shape == (512, 512, 3)
        assert float(tel["fls_lf"][0].max()) > 0.2 and float(tel["fls_hf"][0].max()) > 0.2
        print(f"[MarisSim Pilot Smoke Test PASSED] pos={np.round(tel['gt_pos_m'], 3).tolist()} saved -> {out}")
        return 0

    def run_gui(self) -> None:
        import tkinter as tk
        from PIL import Image, ImageTk

        root = tk.Tk()
        root.title(f"MarisSim BlueROV2 Pilot ({self.args.vehicle})")
        keys: set[str] = set()
        clarity_idx = [0]
        lights_on = [False]

        def on_key_press(ev):
            k = ev.keysym.lower()
            keys.add(k)
            if k == "l":
                lights_on[0] = not lights_on[0]
                self.env.set_lights("rov0", enabled=lights_on[0], intensity=60000.0, cone_deg=40.0)
            elif k == "t":
                clarity_idx[0] = (clarity_idx[0] + 1) % len(CLARITIES)
                self.env.set_water_clarity(CLARITIES[clarity_idx[0]])

        root.bind("<KeyPress>", on_key_press)
        root.bind("<KeyRelease>", lambda ev: keys.discard(ev.keysym.lower()))
        lbl = tk.Label(root)
        lbl.pack()

        status = tk.StringVar(value="WASD: Surge/Yaw | Q/E: Heave | L: LED | T: Clarity | C: Capture")
        tk.Label(root, textvariable=status).pack()
        tk.Button(root, text="Quit", command=root.destroy).pack()

        last_st = [None]
        root.bind("c", lambda _ev: last_st[0] and status.set(f"Saved: {self.save_capture(last_st[0]).name}"))

        def loop():
            surge = (0.7 if "w" in keys else 0.0) - (0.7 if "s" in keys else 0.0)
            yaw = (0.5 if "a" in keys else 0.0) - (0.5 if "d" in keys else 0.0)
            heave = (0.6 if "e" in keys else 0.0) - (0.6 if "q" in keys else 0.0)
            h_thr = [surge - yaw, surge + yaw, surge + yaw, surge - yaw]
            v_thr = [heave] * (self.num_thr - 4)
            st = self.env.step(thrusters={"rov0": h_thr + v_thr}, dt=0.02)
            last_st[0] = st
            tel = st["agents"]["rov0"]
            rgb = Image.fromarray(tel["rgb_left"]).resize((360, 360))
            lf = Image.fromarray(self.proj_lf.project_rgb(tel["fls_lf"][0])).resize((480, 360))
            canvas = Image.new("RGB", (840, 360))
            canvas.paste(rgb, (0, 0))
            canvas.paste(lf, (360, 0))
            imgtk = ImageTk.PhotoImage(canvas)
            lbl.imgtk = imgtk
            lbl.configure(image=imgtk)
            root.after(20, loop)

        root.after(50, loop)
        root.mainloop()

    def close(self) -> None:
        self.env.close()


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description="MarisSim Interactive BlueROV2 Pilot")
    p.add_argument("--ue-map", default="/UEAcousticBridge/Maps/CalibrationPool")
    p.add_argument("--vehicle", choices=["heavy_8t", "standard_6t"], default="heavy_8t")
    p.add_argument("--out-dir", default=str(MARIS_ROOT / "outputs/runs" / f"pilot_captures_{uuid.uuid4().hex[:12]}"))
    p.add_argument("--smoke-test", action="store_true")
    return p.parse_args()


def main() -> int:
    args = parse_args()
    app = MarisPilotApp(args)
    try:
        if args.smoke_test:
            return app.run_smoke_test()
        app.run_gui()
        return 0
    finally:
        app.close()


if __name__ == "__main__":
    raise SystemExit(main())
