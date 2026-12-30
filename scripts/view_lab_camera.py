"""Scrub the two frozen UE lab recordings. No Unreal session is opened."""
import argparse
from pathlib import Path
import tempfile
import tkinter as tk

import cv2
from PIL import Image, ImageTk
from check_lab_camera import ROOT, Record, native

BG, PANEL, INK, MUTED, ACCENT = "#09161d", "#18303a", "#eef5f5", "#a5bac3", "#86e4ca"
FONT = "Noto Sans CJK SC"


def show(source, out, test=False):
    cv2.setNumThreads(1)
    records = {key: Record(source, key) for key in (2, 5)}
    fn = native(out)
    root = tk.Tk()
    root.title("MarisSim   /   实验室水下相机对照")
    root.configure(bg=BG, padx=22, pady=18)
    root.resizable(False, False)
    width = min(830, (root.winfo_screenwidth()-115)//2)
    height = round(width*272/512)
    title = tk.Frame(root, bg=BG)
    title.pack(fill="x")

    def label(parent, text, size=11, color=INK):
        return tk.Label(parent, bg=BG, fg=color, text=text, font=(FONT, size))

    def button(parent, text, action):
        b = tk.Button(parent, text=text, command=action, bg=PANEL, fg=INK, padx=14, pady=6,
                      activebackground=ACCENT, activeforeground=BG, relief="flat", bd=0,
                      highlightthickness=0, cursor="hand2", font=(FONT, 11))
        b.pack(side="left", padx=(0, 7))
        return b

    def highlight(b, selected):
        b.configure(bg=ACCENT if selected else PANEL, fg=BG if selected else INK)

    label(title, "实验室水池  /  水下相机对照", 18).pack(side="left")
    label(title, "MarisSim     ·     已录制的 UE 画面     /     离线回放", 11, MUTED).pack(side="right")
    columns = tk.Frame(root, bg=BG)
    columns.pack(fill="x", pady=(16, 10))
    header = label(columns, "", 13)
    header.grid(row=0, column=0, sticky="w")
    label(columns, "优化后   ·   水下相机", 13, ACCENT).grid(row=0, column=1, sticky="w", padx=(14, 0))
    panes = []
    for i in range(2):
        pane = tk.Label(columns, bd=0, highlightthickness=0, bg=PANEL)
        pane.grid(row=1, column=i, padx=(14*i, 0), pady=(9, 0))
        panes.append(pane)
    info = tk.Frame(root, bg=BG)
    info.pack(fill="x")
    status = label(info, "", 11, MUTED)
    status.pack(side="left")
    label(info, "空格 播放或暂停       ←  →  逐帧       Tab 切换左图", 10, MUTED).pack(side="right")
    bar = tk.Frame(root, bg=BG)
    play, left, running = 2, 0, False
    positions = {2: 264, 5: 1052}
    timeline = tk.Scale(root, from_=0, to=715, resolution=1, showvalue=False,
                        orient="horizontal", width=12, sliderlength=19, bd=0,
                        bg=ACCENT, troughcolor=PANEL, activebackground=INK, highlightthickness=0)
    timeline.pack(fill="x", pady=(7, 16))
    bar.pack(fill="x")

    def draw(*_):
        record = records[play]
        key = positions[play] = int(timeline.get())
        i = int(key-record.ids[0])
        if i < 0 or i >= len(record.ids):
            return
        after, elapsed = record.render(fn, i)
        before = record.reference(i) if left == 0 else record.ue[i]
        for label_widget, pixels in zip(panes, (before, after)):
            img = Image.fromarray(pixels).resize((width, height), Image.Resampling.BILINEAR)
            label_widget.photo = ImageTk.PhotoImage(img)
            label_widget.configure(image=label_widget.photo)
        header.configure(text="相机实拍   ·   固定取景" if left == 0 else "原版 UE   ·   相同机位")
        split = "标定段" if not record.test[i] else "留出段" if play == 2 else "迁移验证"
        status.configure(text=f"Play {play}    ·    {split}    /    原始帧号 {key}    ·    "
                              f"{record.frames[i,16]-.101:.1f} 秒    /    成像处理 {elapsed:.1f} ms")

    def select(track):
        nonlocal play
        play = track
        data = records[play]
        timeline.configure(from_=int(data.ids[0]), to=int(data.ids[-1]))
        for key, b in tracks.items():
            highlight(b, key == play)
        timeline.set(positions[play])
        draw()

    def toggle_left():
        nonlocal left
        left = 1-left
        switch.configure(text="左图换成实拍" if left else "左图换成原版 UE")
        draw()
        return "break"

    def toggle():
        nonlocal running
        running = not running
        pause.configure(text="暂停" if running else "播放")
        highlight(pause, running)
        return "break"

    def advance(direction):
        data = records[play]
        timeline.set((timeline.get()-int(data.ids[0])+direction) % len(data.ids)+int(data.ids[0]))
        return "break"

    def step(direction):
        if running:
            toggle()
        return advance(direction)

    tracks = {k: button(bar, f"Play {k}", lambda key=k: select(key)) for k in (2, 5)}
    tk.Frame(bar, width=20, bg=BG).pack(side="left")
    button(bar, "上一帧", lambda: step(-1))
    pause = button(bar, "播放", toggle)
    button(bar, "下一帧", lambda: step(1))
    tk.Frame(bar, width=20, bg=BG).pack(side="left")
    switch = button(bar, "左图换成原版 UE", toggle_left)
    root.bind("<space>", lambda _: toggle())
    root.bind("<Tab>", lambda _: toggle_left())
    root.bind("<Left>", lambda _: step(-1))
    root.bind("<Right>", lambda _: step(1))
    timeline.configure(command=draw)
    select(2)
    errors = []

    def fail(kind, value, trace):
        errors.append(value)
        root.destroy()

    def tick():
        if running:
            advance(1)
        root.after(100, tick)

    root.report_callback_exception = fail
    if test:
        root.after(100, toggle)
        root.after(280, toggle_left)
        root.after(400, lambda: select(5))
        root.after(560, lambda: step(-1))
        root.after(680, lambda: timeline.set(4))
        root.after(800, lambda: step(-1))
        root.after(950, root.destroy)
    root.after(100, tick)
    root.mainloop()
    if errors:
        raise errors[0]
    if test and (positions[5] != 2101 or left != 1 or running):
        raise RuntimeError("Playback control check failed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT)
    parser.add_argument("--test", action="store_true")
    args = parser.parse_args()
    runs = ROOT / "outputs/runs"
    runs.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=runs, prefix="lab-view-") as tmp:
        show(args.source, Path(tmp), args.test)
