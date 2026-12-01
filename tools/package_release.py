#!/usr/bin/env python3
"""Assemble the release folder from build outputs (used by CI; paths match .github/workflows/build.yml).

ER-VRoid/
  ER-VRoid.exe              launcher: starts the game without anti-cheat, loads Seamless Co-op + ER-VRoid
  Install-Avatar.bat        drag an exported avatar zip onto it
  Install-SeamlessCoop.bat  drag the Seamless Co-op zip onto it (installs SeamlessCoop/ here)
  er-vroid.me3              launch profile for me3 (Seamless Co-op + ER-VRoid)
  Configurator/             open index.html in a browser (works offline)
  mod/                      er_vroid.dll, settings.json, data/, avatars/, parts/
  tools/                    build_avatar.exe, FlverBuilder.exe, texconv.exe
  install/                  Install-Avatar.ps1, Mod Engine 2 snippet
  docs/
"""
import argparse
import shutil
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent


def first(*candidates):
    for c in candidates:
        p = REPO / c
        if p.exists():
            return p
    raise FileNotFoundError(f"none of {candidates} exist - build it first")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    out = args.out if args.out.is_absolute() else REPO / args.out
    if out.exists():
        shutil.rmtree(out)
    (out / "mod" / "avatars").mkdir(parents=True)
    (out / "mod" / "parts").mkdir()
    (out / "tools").mkdir()
    (out / "install").mkdir()

    shutil.copy(first("build/win/dll/Release/er_vroid.dll", "build/win/dll/er_vroid.dll"), out / "mod" / "er_vroid.dll")
    shutil.copytree(REPO / "runtime" / "data", out / "mod" / "data")
    shutil.copy(REPO / "install" / "settings.default.json", out / "mod" / "settings.json")
    shutil.copy(first("build/pybuild/build_avatar.exe"), out / "tools")
    shutil.copy(first("build/flverbuilder/FlverBuilder.exe"), out / "tools")
    shutil.copy(first("build/texconv.exe"), out / "tools")
    shutil.copytree(REPO / "configurator" / "dist", out / "Configurator")
    for f in ("Install-Avatar.ps1", "Install-SeamlessCoop.ps1", "modengine2_config_snippet.toml"):
        shutil.copy(REPO / "install" / f, out / "install")
    shutil.copy(REPO / "install" / "Install-Avatar.bat", out)
    shutil.copy(REPO / "install" / "Install-SeamlessCoop.bat", out)
    # Seamless Co-op itself is not redistributed: users install their own download with Install-SeamlessCoop.bat
    shutil.copy(first("build/win/Release/ER-VRoid.exe", "build/win/ER-VRoid.exe"), out)
    shutil.copy(REPO / "install" / "er-vroid.me3", out)
    shutil.copytree(REPO / "docs", out / "docs")
    shutil.copy(REPO / "README.md", out)
    print(f"assembled {out}")


if __name__ == "__main__":
    main()
