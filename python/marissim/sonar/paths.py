"""Use the host's pinned acoustic core, or its paired development worktree."""
from pathlib import Path


def core_root(root: Path) -> Path:
    pinned = root / "third_party/ocean-acoustic-fls"
    paired = root.parent / "ocean-acoustic-fls"
    header = "core/include/acoustic_c_api.h"
    # A worktree can have an empty submodule directory. Prefer source over
    # build products so a missing build cannot silently select another ABI.
    if (pinned / header).is_file() or not (paired / header).is_file():
        return pinned
    return paired


CORE = core_root(Path(__file__).resolve().parents[3])


if __name__ == "__main__":
    print(CORE)
