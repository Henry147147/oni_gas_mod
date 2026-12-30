#!/usr/bin/env python3
"""Wrap an immutable Windows mod package and its installer in a private ZIP."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, required=True, help="Output of package_probe.py with both Windows DLLs")
    parser.add_argument("--output", type=Path, required=True, help="Fresh .zip filename")
    args = parser.parse_args()
    package = args.package.resolve()
    manifest = json.loads((package / "package-manifest.json").read_text())
    files = manifest["files"]
    required = {"MixedAtmospheres.Oni.dll", "MixedAtmospheres.Core.dll",
                "native/win-x64/mixed_atmospheres.dll", "native/win-x64/mixed_atmospheres_oni.dll"}
    if not required.issubset(files) or manifest.get("native_observer_enabled") is not True:
        parser.error("Supply a Windows package with the native backend")
    payload = {}
    for name, digest in files.items():
        path = PurePosixPath(name)
        if path.is_absolute() or ".." in path.parts or "\\" in name:
            parser.error("Unsafe manifest path")
        source = package / name
        if source.is_symlink() or not source.resolve().is_relative_to(package):
            parser.error("Package file escapes its source directory")
        data = source.read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            parser.error("Package hash mismatch: " + name)
        payload["MixedAtmospheres/" + name] = data
    if {str(path.relative_to(package)) for path in package.rglob("*") if path.is_file()} != set(files) | {"package-manifest.json"}:
        parser.error("Package has files outside its immutable manifest")
    payload["MixedAtmospheres/package-manifest.json"] = (package / "package-manifest.json").read_bytes()
    payload["install_windows.ps1"] = (ROOT / "tools/install_windows.ps1").read_bytes()
    payload["INSTALL.txt"] = (
        "Mixed Atmospheres: private Windows x64 playtest\n\n"
        "1. Close Oxygen Not Included and extract the entire ZIP.\n"
        "2. In the extracted folder run:\n"
        "   powershell -NoProfile -ExecutionPolicy Bypass -File .\\install_windows.ps1\n"
        "3. Start ONI, enable Mixed Atmospheres in Mods, and restart when asked.\n"
        "4. Choose your packs. Spaced Out!, Frosty, Bionic, Prehistoric and Aquatic are optional.\n"
        "5. Optional: Mods -> Mixed Atmospheres -> Settings. Default is recommended.\n"
        "   CO2 breathing limits default Off on Gameplay; oxygen is always required.\n"
        "   Chlorine, sour gas and fallout make air unbreathable from 5% (Advanced, Breathing thresholds).\n"
        "   Evaporation below boiling defaults Off: liquids vaporise only by boiling and\n"
        "   vapour condenses below its boiling point, as in ONI.\n"
        "   Advanced holds solver presets, thresholds, performance and saved presets.\n"
        "6. Start a new colony or load an existing ONI save and choose Enable. Save under a new\n"
        "   name to keep the original. Colonies saved by Mixed Atmospheres 0.1.3 or earlier are\n"
        "   refused at the menu and left unchanged: oxygen, hydrogen and chlorine now have the\n"
        "   masses of their molecules, so normal base air reads about 125 kPa (it read 250).\n"
        "   No environment variables are needed.\n\n"
        "The installer preserves user configuration and saves, and backs up old mod copies.\n"
        "A custom user-data folder can be selected with -OniUserRoot.\n"
        "Saves and autosaves made with Mixed Atmospheres active need this mod to load.\n"
        "After playing, send Player.log from:\n"
        "%USERPROFILE%\\AppData\\LocalLow\\Klei\\Oxygen Not Included\\Player.log\n"
    ).encode("utf-8")
    payload["TESTING.txt"] = (
        "Mixed Atmospheres: private Windows release test\n\n"
        "1. Close ONI, extract this ZIP, run install_windows.ps1 as INSTALL.txt describes,\n"
        "   enable the mod, and restart ONI. Choose the packs to test and keep them\n"
        "   enabled through reload. Keep the ZIP and record its SHA-256.\n"
        "2. Start a NEW base-game colony. Check ordinary movement, breathing,\n"
        "   gases, liquids, pipes, hover readings, camera and menus. Save normally,\n"
        "   exit ONI, restart it and load the save. Repeat with a NEW Spaced Out!\n"
        "   colony, including an asteroid transition if available.\n"
        "3. In each representative full colony, select 3x and turn on Mods >\n"
        "   Mixed Atmospheres > Settings > Advanced > Performance > Log frame timing.\n"
        "   After a one-minute warm-up, record the in-game cycle/second count and\n"
        "   wall-clock start and end times over at least two minutes. Pan the\n"
        "   camera, open menus and issue normal commands during the interval.\n"
        "   A 3x button or status-panel pace alone does not prove actual 3x: the\n"
        "   simulated clock must advance at least three seconds per real second.\n"
        "4. Report the ZIP SHA-256, Windows/ONI versions, DLC selection, colony\n"
        "   size and duplicant count, start/end clocks and wall times, whether\n"
        "   input stayed smooth, any failed save/load or visible defects, and\n"
        "   Player.log (or its perf frames and frame-log lines). Player.log is at\n"
        "   %USERPROFILE%\\AppData\\LocalLow\\Klei\\Oxygen Not Included\\Player.log\n"
        "   Keep private saves and game files out of public uploads.\n"
    ).encode("utf-8")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.output, "x", zipfile.ZIP_DEFLATED) as archive:
        for name, data in sorted(payload.items()):
            info = zipfile.ZipInfo(name, (2026, 10, 25, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            archive.writestr(info, data)
    with zipfile.ZipFile(args.output) as archive:
        if archive.testzip() is not None or any(archive.read(name) != data for name, data in payload.items()):
            raise ValueError("ZIP verification failed")
    print(hashlib.sha256(args.output.read_bytes()).hexdigest(), args.output)


if __name__ == "__main__":
    main()
