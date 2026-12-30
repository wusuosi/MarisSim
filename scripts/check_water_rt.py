"""Offline synthetic checks and CPU timings only. Uses production C++ headers."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "python"))
from marissim.water import preset
from marissim.polar import PolarFanProjector


def sheet(work, dest):
    base = Image.new("RGB", (1000, 1040), "#091920")
    draw = ImageDraw.Draw(base)
    font = "/usr/share/fonts/opentype/noto/NotoSansCJK-Medium.ttc"
    def caption(x, y, text, size=19, color="#e2f1f1"):
        face = ImageFont.truetype(font, size, index=2) if Path(font).exists() else ImageFont.load_default()
        draw.text((x, y), text, fill=color, font=face)
    caption(21, 12, "MarisSim    /    水环境渲染测试", 25)
    caption(555, 17, "合成标定池   ·   非 UE 实拍   ·   声呐为近似响应", 18, "#f4be7c")
    project = PolarFanProjector(range_max=10, out_h=270, out_w=480)
    for k, name in enumerate(["level1", "level2", "level3", "level4", "gas48", "gas240"]):
        values = np.fromfile(work / name, dtype=np.float32)
        assert np.isfinite(values).all()
        camera = values[:9*360*640].reshape(9, 360, 640)
        fls = values[9*360*640:].reshape(5, 512, 512)
        im = Image.fromarray((camera[:3].transpose(1, 2, 0)*255).astype("uint8")).resize((480, 270))
        if k < 4:
            x, y = 16 + (k%2)*488, 60 + (k//2)*310
            caption(x, y, f"{k+1} 档    /    {preset(k+1)['visibility_m']:g} m", color="#7ed9d5")
            base.paste(im, (x, y+32))
        if name == "gas48":
            caption(16, 682, "相机   /   左前方 2 m 气泡幕")
            caption(504, 682, "同一时刻   /   强回波与后方声影")
            base.paste(im, (16, 719))
            base.paste(Image.fromarray(project.project_rgb(fls[0])), (504, 719))
        if name == "gas240":
            assert fls[3].max() == 0
    caption(16, 997, "固定机位、曝光与场景。标注距离为均匀水体基准，实际清晰度因位置而异。", 17)
    base.save(dest / "synthetic.png")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("out", type=Path)
    p.add_argument("--frames", type=int, default=300)
    p.add_argument("--hz", type=int, choices=(30,50), default=30)
    p.add_argument("--sanitize", action="store_true")
    args = p.parse_args()
    if args.frames < 0:
        p.error("negative frames")
    args.out.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(dir=args.out) as folder:
        work = Path(folder)
        exe = work / "check_water"
        hdr = ROOT / "unreal/Plugins/MarisWater/Source/MarisWater/Public/Water"
        flags = ["-O1", "-g", "-fsanitize=address,undefined", "-no-pie"] if args.sanitize else ["-O3", "-march=native"]
        subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-fopenmp", *flags,
                        "-I", hdr, ROOT / "tests/water_fixture.cpp", "-o", exe], check=True)
        with (work / "params").open("w") as f:
            for key in ("lf", "hf"):
                a = preset(1)[key]
                print(*(a[v] for v in ("noise", "extinction", "silt", "bubbles", "silt_loss",
                                        "bubble_loss", "tail", "decay_m")), file=f)
            defaults = preset(2)
            print(defaults["patchiness"], defaults["patch_m"], defaults["seed"], file=f)
            for i in range(1, 5):
                a = preset(i)
                print(a["visibility_m"], *a["tint"], a["sediment"], a["snow"], file=f)
        subprocess.run([exe, work / "params", work, str(args.frames), str(args.hz)], check=True)
        sheet(work, args.out)
        if args.frames:
            (work / "cpu.json").rename(args.out / "cpu.json")
            print((args.out / "cpu.json").read_text())


if __name__ == "__main__":
    main()
