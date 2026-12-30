#!/usr/bin/env python3
"""Score an r123 replay or rank several replays on their common prefix, offline.

    .venv/bin/python -B scripts/score_referee.py RUN
    .venv/bin/python -B scripts/score_referee.py --compare RUN1 RUN2 --out-dir outputs/runs/board

Single-run output defaults to RUN/referee_v14.json. For inputs outside this
checkout use --out-dir. Compare writes leaderboard_v14.json and .md, including
split counts and all per-candidate metrics in the JSON. No cached scores reused.
"""
import argparse
import json
import os
from pathlib import Path
import sys
import tempfile

if __name__ == "__main__":
    # Keep small SWD matrix products single-threaded.
    os.environ["OPENBLAS_NUM_THREADS"] = "1"

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.eval.referee import GROUPS, TIER_WEIGHTS, checked_path, protocol, score_replays


def markdown(reports):
    first = reports[0]
    counts = ", ".join(f"{g} {first['splits'][g]['n']}" for g in GROUPS)
    scope = "全量" if first["full"] else "共同前缀，仅供本次比较"
    lines = ["# 声呐裁判", "", f"r123 · {scope} · {counts}", "",
             "损失越低越好。总榜取有数据的 test 和 transfer 等权平均。fit 仅供诊断。",
             "T1 物理结构 20%，T2 散斑纹理 20%，T3 稀疏与晕染 40%，T4 感知距离 20%。",
             "旧门禁仅提示退化，星号表示门禁覆盖的原始回放比本次评分长。", "",
             "| 排名 | 候选 | 总损失 | fit | test | transfer | 旧门禁 |",
             "|---:|---|---:|---:|---:|---:|---|"]
    detail = ["", "## 分层损失与旧门禁", "",
              "| 排名 | 分组 | T1 | T2 | T3 | T4 | fp | fn | count | IoU | far | mm |",
              "|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
    sparse = ["", "## 稀疏与晕染", "",
              "强点列为灰度 ≥150 的像素占比，按近、中、远排列。五行相关越高越好。", "",
              "| 排名 | 分组 | 实拍强点 | 仿真强点 | 拓扑误差 | 暗隙长度误差（波束） | 左翼误差 | 右翼误差 | 五行相关 |",
              "|---:|---|---|---|---:|---:|---:|---:|---:|"]
    for rank, run in enumerate(reports, 1):
        guard = run["guardrail"]
        status = guard["status"] + ("*" if guard["splits"] and not guard["same_prefix"] else "")
        name = run["directory"].replace("|", "\\|").replace("\n", " ")
        scores = []
        for group, split in run["splits"].items():
            if not split["n"]:
                scores.append("—")
                continue
            scores.append(f"{split['loss']:.5f}")
            cells = [str(rank), group] + [f"{split[t]['loss']:.5f}" for t in TIER_WEIGHTS]
            old = guard["splits"].get(group)
            if old:
                cells += [f"{old['matched'][k]:.4f}" for k in ("fp", "fn", "count")]
                cells += [f"{old['view'][k]:.4f}" for k in ("iou", "far", "mm")]
            else:
                cells += ["—"] * 6
            detail.append("| " + " | ".join(cells) + " |")
            m = split["tier3"]["metrics"]
            hot = [" / ".join(f"{v:.3%}" for v in m["hot_fraction"][k]) for k in ("real", "sim")]
            errors = [f"{m[k]['error']:.4f}" for k in ("topology", "mean_gap_beams", "wing_left", "wing_right")]
            corr = m["peak_profile_corr"]["correlation"]
            sparse.append("| " + " | ".join([str(rank), group, *hot, *errors, f"{corr:.4f}"]) + " |")
        lines.append("| " + " | ".join([str(rank), name, f"{run['loss']:.5f}", *scores, status]) + " |")
    return "\n".join(lines + detail + sparse) + "\n"


def write_report(path, content):
    # Replace only completed files. Never truncate a linked input or an archive.
    path = checked_path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, mode="w", encoding="utf-8", delete=False) as f:
        tmp = Path(f.name)
        try:
            f.write(content)
            f.flush()
            tmp.replace(path)
        finally:
            tmp.unlink(missing_ok=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("run", nargs="?", type=Path)
    parser.add_argument("--compare", nargs="+", type=Path, metavar="RUN")
    parser.add_argument("--out-dir", type=Path, help="output directory inside this checkout")
    parser.add_argument("--device", choices=["cuda", "cpu"], help="default CUDA when available")
    args = parser.parse_args(argv)
    if bool(args.run) == bool(args.compare) or (args.compare and len(args.compare) < 2):
        parser.error("Provide RUN or --compare RUN1 RUN2 ...")
    try:
        out = checked_path(args.out_dir or args.run or ROOT / "outputs/runs/referee-v14")
        if not out.is_relative_to(ROOT):
            parser.error("Use --out-dir inside the current worktree for read-only replay inputs")
        import torch
        device = args.device or ("cuda" if torch.cuda.is_available() else "cpu")
        reports = score_replays(args.compare or [args.run], device)
        if args.compare:
            reports.sort(key=lambda item: (item["loss"], item["directory"]))
            data = dict(protocol=protocol(), leaderboard=reports)
            path = out / "leaderboard_v14.json"
        else:
            data = dict(protocol=protocol(), **reports[0])
            path = out / "referee_v14.json"
        write_report(path, json.dumps(data, indent=2, ensure_ascii=False, allow_nan=False) + "\n")
        print(path)
        if args.compare:
            write_report(path.with_suffix(".md"), markdown(reports))
            print(path.with_suffix(".md"))
    except (OSError, ValueError, RuntimeError, KeyError, TypeError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
