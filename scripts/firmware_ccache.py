"""Cache compilation only. Leave assembler, archiver, linker and packaging alone."""

import os
from pathlib import Path
import shutil


def enable_ccache(build_env):
    child = build_env["ENV"]
    if os.environ.get("CCACHE_DISABLE") or not shutil.which("ccache", path=child.get("PATH")):
        return
    cache = Path(os.environ.get("CCACHE_DIR") or
                 Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache") / "meshcore" / "ccache")
    try:
        cache.mkdir(mode=0o700, parents=True, exist_ok=True)
        free = shutil.disk_usage(cache).free
    except OSError:
        print("Compiler cache unavailable, compiling directly")
        return
    reserve = 2 if os.environ.get("GITHUB_ACTIONS") == "true" else 20
    if free < reserve * 1024**3:
        print(f"Skipping compiler cache with less than {reserve} GiB free")
        return
    child["CCACHE_DIR"] = str(cache.resolve())
    child["CCACHE_MAXSIZE"] = os.environ.get("CCACHE_MAXSIZE", "16GiB")
    # Compare preprocessed code so per-target version/time defines can differ
    # when unused. This also checks generated and newly available headers.
    child["CCACHE_NODIRECT"] = "1"
    child["CCACHE_COMPILERCHECK"] = "content"
    for key in ("CCCOM", "CXXCOM"):
        command = build_env.get(key)
        if isinstance(command, str) and not command.startswith("ccache "):
            build_env[key] = "ccache " + command


if "Import" in globals():
    Import("env")  # noqa: F821
    enable_ccache(env)  # noqa: F821
