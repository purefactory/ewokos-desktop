#!/usr/bin/env python3
"""Validate the desk font manifest (deploy/fonts.json).

Checks:
  1. JSON parses; roles reference declared families; the default role resolves.
  2. Every enabled role points to a declared family.
  3. Every family file exists either in the deploy overlay source (assets/ or
     deploy/) or inside the base EwokOS rootfs image (HOST_RF_IMG).
Exit code 0 on success, 1 on the first batch of failures.
"""
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EWOKOS_DIR = os.environ.get("EWOKOS_DIR", os.path.abspath(os.path.join(ROOT, "..", "ewokos")))
MANIFEST = os.path.join(ROOT, "deploy", "fonts.json")
OVERLAY = os.path.join(ROOT, "build", "deploy", "rootfs_overlay")
RF_IMG = os.environ.get(
    "HOST_RF_IMG",
    os.path.join(EWOKOS_DIR, "porting.qemu", "system", "root_aarch64.img"),
)
_DEBUGFS_CANDIDATES = [
    os.path.join(os.environ["E2FSPROGS"], "debugfs") if os.environ.get("E2FSPROGS") else "",
    "/opt/homebrew/opt/e2fsprogs/sbin/debugfs",
    "/usr/local/opt/e2fsprogs/sbin/debugfs",
    "/sbin/debugfs",
    "/usr/sbin/debugfs",
]
DEBUGFS = next((p for p in _DEBUGFS_CANDIDATES if p and os.path.exists(p)), "")
ROLES = ["default", "ui", "mono", "title"]

# Overlay files are copied from local assets by the Makefile.
OVERLAY_SOURCES = {
    "/usr/system/fonts/SarasaMonoSC-Regular.ttf":
        os.path.join(ROOT, "deploy", "assets", "fonts", "SarasaMonoSC-Regular.ttf"),
}


def fail(msg, errs):
    errs.append(msg)


def in_rootfs(path):
    if not os.path.exists(RF_IMG) or not os.path.exists(DEBUGFS):
        return None  # cannot verify
    r = subprocess.run(
        [DEBUGFS, "-R", "stat " + path, RF_IMG],
        capture_output=True, text=True,
    )
    return r.returncode == 0 and "File not found" not in (r.stdout + r.stderr)


def main():
    errs = []
    try:
        with open(MANIFEST, encoding="utf-8") as f:
            cfg = json.load(f)
    except Exception as e:  # noqa: BLE001
        print(f"fonts: cannot parse {MANIFEST}: {e}")
        return 1

    fams = {}
    for fam in cfg.get("families", []):
        name, path = fam.get("name"), fam.get("file")
        if not name or not path:
            fail(f"family missing name/file: {fam}", errs)
            continue
        if name in fams:
            fail(f"duplicate family '{name}'", errs)
        fams[name] = fam
        fb = fam.get("fallback", [])
        if len(fb) > 4:
            fail(f"family '{name}' has >4 fallbacks", errs)

    roles = cfg.get("roles", {})
    for role in ROLES:
        target = roles.get(role)
        if target is None:
            fail(f"role '{role}' not mapped", errs)
        elif target not in fams:
            fail(f"role '{role}' -> unknown family '{target}'", errs)
    if cfg.get("default") and cfg["default"] not in fams:
        fail(f"default -> unknown family '{cfg['default']}'", errs)

    for name, fam in fams.items():
        for fb in fam.get("fallback", []):
            if fb not in fams:
                fail(f"family '{name}' fallback -> unknown family '{fb}'", errs)
            if fb == name:
                fail(f"family '{name}' lists itself as fallback", errs)
        path = fam.get("file", "")
        local = OVERLAY_SOURCES.get(path)
        if local is not None:
            if not os.path.exists(local):
                fail(f"family '{name}': missing asset {local}", errs)
            continue
        if os.path.exists(os.path.join(OVERLAY, path.lstrip("/"))):
            continue
        found = in_rootfs(path)
        if found is False:
            fail(f"family '{name}': {path} not in base rootfs image", errs)

    if errs:
        for e in errs:
            print("fonts: FAIL:", e)
        return 1
    print(f"fonts: OK ({len(fams)} families, {len(ROLES)} roles, "
          f"default={roles.get('default')})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
