"""Interactive dual sensor preview. Synthetic by default, --ue requires the main checkout."""
from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import tkinter as tk
from tkinter import ttk

import numpy as np
from PIL import Image, ImageTk

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "python"))
from marissim import MarisEnv, PolarFanProjector
from marissim.water import WaterSession, preset, sensors, source, save_frame


class Demo:
    def __init__(self, directory, *, paired=False):
        self.paired = paired
        self.tmp = tempfile.TemporaryDirectory(dir=directory)
        exe = Path(self.tmp.name) / "water_live"
        hdr = ROOT / "unreal/Plugins/MarisWater/Source/MarisWater/Public/Water"
        subprocess.run(["g++", "-std=c++20", "-O3", "-march=native", "-fopenmp",
                        "-I", hdr, ROOT / "tests/water_live.cpp", "-o", exe], check=True)
        self.proc = subprocess.Popen([exe, "--paired"] if paired else [exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.project = PolarFanProjector(range_max=10, out_w=640, out_h=360)

    def step(self, cfg, reset, reference, high, led, kind, strength, jet):
        values = [int(reset), int(reference), int(high), int(led), kind, strength, jet,
                  cfg["visibility_m"], *cfg["tint"], cfg["sediment"], cfg["snow"], cfg["size"],
                  cfg["gas_size"], cfg["settling_mps"], -cfg["flow_mps"][1], cfg["caustics"],
                  cfg.get("patchiness", 0), cfg.get("patch_m", 1.6), cfg["seed"]]
        for mode in ("lf", "hf"):
            values.extend(cfg[mode][k] for k in ("noise", "extinction", "silt", "bubbles",
                                                "silt_loss", "bubble_loss", "tail", "decay_m"))
        self.proc.stdin.write((" ".join(map(str, values))+"\n").encode())
        self.proc.stdin.flush()
        n = 640*360*3
        buf = np.frombuffer(self.proc.stdout.read(n+2*512**2), np.uint8)
        if len(buf) != n+2*512**2:
            raise RuntimeError("Synthetic renderer stopped")
        polar, self.shadow = buf[n:].reshape(2, 512, 512).astype(np.float32)/255
        return buf[:n].reshape(360, 640, 3), self.project.project_rgb(polar)

    def close(self):
        self.proc.stdin.close()
        self.proc.wait()
        self.proc.stdout.close()
        self.tmp.cleanup()


class Engine:
    def __init__(self, directory):
        if (ROOT / ".git").is_file():
            raise RuntimeError("UE runs only in the primary checkout")
        self.directory = directory
        self.env = MarisEnv(fixed_fps=30)
        try:
            rig = sensors(preview=True)
            self.env.spawn_vehicle(sensors=rig, kinematic_replay=True)
            self.session = WaterSession(self.env, rig, preset(1))
        except Exception:
            self.close()
            raise
        self.last_led, self.high = None, False
        self.project = PolarFanProjector(range_max=10, out_w=640, out_h=360)
        self.frame = None

    def step(self, cfg, reset, reference, high, led, kind, strength, jet):
        if high != self.high:
            mode = "HF" if high else "LF"
            self.env.configure_sensor("rov0", "water_fls", mode=mode, range_max_m=10.)
            self.session.rig[1]["mode"] = mode
            self.project = PolarFanProjector(fov_deg=60 if high else 130, range_max=10,
                                             out_w=640, out_h=360)
            self.high = high
        if self.last_led != led:
            self.env.set_lights(enabled=led)
            self.last_led = led
        # Fixed vehicle pose (-4.2,0,-2.5), water camera at (-3.93,0,-2.46).
        if kind == 1:
            cfg["sources"] = [source([-1.93, .4, -2.84], radius_m=.08, strength=strength)]
        elif kind == 2:
            cfg["sources"] = [source([-1.93, .8, -2.84], [-1.93, .06, -2.84],
                                     radius_m=.13, strength=strength)]
        elif kind == 3:
            cfg["sources"] = [source([-1.93, .58, -2.62], [-1.93, .18, -2.62],
                                     radius_m=.29, strength=strength, gas=False)]
        cfg["wake"] = 1.
        if cfg != self.session.config or reset:
            self.session.configure(cfg, restart=reset)
        self.frame = self.session.step(thrust=[jet]*4+[0]*4)
        self.shadow = self.frame["shadow"]
        prefix = "reference_" if reference else ""
        rgb = (self.frame[prefix+"rgb"]*255).astype(np.uint8)
        return rgb, self.project.project_rgb(self.frame[prefix+"fls"])

    def close(self):
        self.env.close()


def panel(backend, limit):
    root = tk.Tk()
    root.title("MarisSim   /   水环境实验")
    root.configure(bg="#0c1e28")
    title = "UE 传感器  ·  声呐环境响应为近似值" if isinstance(backend, Engine) else "合成标定池  ·  非 UE 画面  ·  固定视场比较高低频近似响应"
    def label(text, size=12):
        item = tk.Label(root, text=text, bg="#0c1e28", fg="#acede4", font=("Noto Sans CJK SC", size))
        item.pack(pady=5)
        return item
    label(title, 15)
    view = label("")
    bar = ttk.Frame(root, padding=10)
    bar.pack(fill="x")
    presets = [preset(n) for n in range(1, 5)]
    paired = isinstance(backend, Demo) and backend.paired
    level = tk.IntVar(value=3 if paired else 1)
    initial = presets[level.get()-1].copy()
    if paired:
        initial.update(snow=0, caustics=0)
    gas = tk.StringVar(value="关闭" if paired else "气泡幕")
    kinds = ["关闭", "点状冒泡", "气泡幕", "局部泥沙"]
    controls = []
    def change():
        for key in ("snow", "sediment"):
            sliders[key].set(presets[level.get()-1][key])
    for n in range(1, 5):
        ttk.Radiobutton(bar, text=f"{n} 档", value=n, variable=level, command=change).pack(side="left", padx=8)
    ttk.Combobox(bar, textvariable=gas, values=kinds, state="readonly", width=10).pack(side="left", padx=8)
    for name in ("双灯", "高频", "原始参考"):
        state = tk.BooleanVar()
        controls.append(state)
        ttk.Checkbutton(bar, text=name, variable=state).pack(side="left", padx=10)
    mark = tk.BooleanVar()
    ttk.Checkbutton(bar, text="声影标注", variable=mark).pack(side="left", padx=6)
    restart = tk.BooleanVar(value=True)
    ttk.Button(bar, text="重置水体", command=lambda: restart.set(True)).pack(side="left", padx=8)
    if isinstance(backend, Engine):
        ttk.Button(bar, text="保存当前帧", command=lambda: save_frame(backend.directory, backend.frame)).pack(side="left")
    grid = ttk.Frame(root, padding=8)
    grid.pack(fill="x")
    sliders = {}
    for i,(key, name, lo, hi, val) in enumerate([
        ("snow", "悬浮颗粒", 0, 1, initial["snow"]),
        ("sediment", "声呐泥沙", 0, 1, initial["sediment"]),
        ("strength", "云团强度", 0, 1, .9), ("size", "颗粒尺寸", .1, 4, 1),
        ("gas_size", "气泡尺寸", .1, 4, 1), ("flow", "向左水流 m/s", -.5, .5, -.35 if paired else 0),
        ("jet", "倒车 ↔ 前进", -1, 1, 0), ("caustics", "焦散", 0, 1, initial["caustics"]),
        ("settling_mps", "沉降 m/s", 0, .2, .025),
        ("patchiness", "清浊差异（0 为均匀）", 0, 1, initial["patchiness"]),
        ("patch_m", "区域大小 m", .5, 6, initial["patch_m"])]):
        slider = tk.Scale(grid, from_=lo, to=hi, resolution=.005, orient="horizontal", length=310, label=name)
        slider.grid(row=i//3, column=i%3, padx=9, sticky="ew")
        grid.columnconfigure(i%3, weight=1)
        slider.set(val)
        sliders[key] = slider
    status = label("")
    count = 0
    def update():
        nonlocal count
        start = time.perf_counter()
        cfg = presets[level.get()-1].copy()
        if paired:
            cfg["seed"] = 19
        vals = {k:v.get() for k,v in sliders.items()}
        cfg["flow_mps"] = [0, vals.pop("flow"), 0]
        strength, jet = vals.pop("strength"), vals.pop("jet")
        cfg.update(vals)
        led, high, reference = (v.get() for v in controls)
        rgb, polar = backend.step(cfg, restart.get(), reference, high, led, kinds.index(gas.get()), strength, jet)
        restart.set(False)
        if mark.get():
            loss = backend.project.project_gray(backend.shadow)[:, :, None]
            polar = (polar + (np.array([54, 178, 216], np.float32)-polar)*(.66*loss)).astype(np.uint8)
        img = Image.new("RGB", (1040, 292))
        for i,a in enumerate((rgb, polar)):
            img.paste(Image.fromarray(a).resize((520, 292), Image.Resampling.BILINEAR), (520*i, 0))
        view.photo = ImageTk.PhotoImage(img)
        view.configure(image=view.photo)
        elapsed = (time.perf_counter()-start)*1000
        legend = "蓝色为估计声影，未写入原图     ·     " if mark.get() else ""
        status.configure(text=f"{legend}第 {count+1} 帧     ·     基准能见距离 {cfg['visibility_m']} m     ·     本帧处理与预览 {elapsed:.1f} ms")
        count += 1
        if count==limit:
            root.destroy()
        else:
            root.after(max(1, round(33.33-elapsed)), update)
    errors = []
    def failed(kind, value, traceback):
        errors.append(value)
        root.destroy()
    root.report_callback_exception = failed
    root.after(1, update)
    root.mainloop()
    if errors:
        raise errors[0]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ue", action="store_true")
    parser.add_argument("--frames", type=int, default=0, help="Stop after this many previews")
    parser.add_argument("--paired", action="store_true", help="Use two targets at equal range in the synthetic pool")
    args = parser.parse_args()
    if args.ue and args.paired:
        parser.error("--paired only applies to the synthetic demo")
    path = ROOT / "outputs/runs" / f"water-console-{time.time_ns()}"
    path.mkdir(parents=True)
    backend = Engine(path) if args.ue else Demo(path, paired=args.paired)
    try:
        panel(backend, args.frames)
    finally:
        backend.close()
        if not any(path.iterdir()):
            path.rmdir()
