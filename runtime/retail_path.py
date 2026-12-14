"""Locate classic PC inputs for fresh builds and existing developer worktrees."""
import os
from pathlib import Path


def retail_dir(root, legacy="retail"):
    configured = os.environ.get("VC_GAME_DIR")
    return Path(configured) if configured else root / "build" / legacy / "App_Executables"
