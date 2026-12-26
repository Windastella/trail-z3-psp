#!/usr/bin/env python3
"""Create zelda3_assets.dat from your own supported US ROM.

Usage:
  python3 extract_assets.py [ROM]

The ROM can be omitted. The script then looks for zelda3.sfc or zelda3.smc
in the roms folder beside EBOOT.PBP, beside EBOOT.PBP itself, and in the
Memory Stick root roms folder. You can also drag your ROM file onto
extract_assets.sh or extract_assets.bat.
"""
import argparse
import importlib.util
import os
import subprocess
import sys
from pathlib import Path

ROM_NAMES = ("zelda3.sfc", "zelda3.smc")
OUTPUT_NAME = "zelda3_assets.dat"
ASSET_MAGIC = b"Zelda3_v0"

TOOL_DIR = Path(__file__).resolve().parent
GAME_DIR = TOOL_DIR.parent if TOOL_DIR.name == "tools" else TOOL_DIR


def find_extractor():
  # The packaged helper keeps the extractor in tools/assets and tools/other.
  # A source checkout keeps them beside the tools folder at the project root.
  for base in (TOOL_DIR, GAME_DIR):
    script = base / "assets" / "restool.py"
    font = base / "other" / "3x5_font.png"
    if script.is_file() and font.is_file():
      return script
  return None


def rom_candidates():
  dirs = []
  if TOOL_DIR != GAME_DIR:
    dirs.append(TOOL_DIR / "roms")
  dirs.append(GAME_DIR / "roms")
  dirs.append(GAME_DIR)
  if GAME_DIR.name == "TRAIL" and GAME_DIR.parent.name == "GAME":
    # Memory Stick layout: ms0:/PSP/GAME/TRAIL/tools -> ms0:/roms
    dirs.append(GAME_DIR.parents[2] / "roms")
  seen = set()
  for directory in dirs:
    for name in ROM_NAMES:
      path = directory / name
      if path not in seen:
        seen.add(path)
        yield path


def find_rom(arg):
  if arg:
    path = Path(arg).expanduser()
    if not path.is_absolute():
      path = Path.cwd() / path
    if path.is_file():
      return path.resolve()
    raise SystemExit("ROM not found: %s" % path)
  for path in rom_candidates():
    if path.is_file():
      return path.resolve()
  lines = ["No supported ROM was found.", "Searched:"]
  for path in rom_candidates():
    lines.append("  %s" % path)
  lines.append("Place your US ROM (zelda3.sfc or zelda3.smc) in the roms folder,")
  lines.append("or drag your ROM file onto extract_assets.sh or extract_assets.bat.")
  raise SystemExit("\n".join(lines))


def check_python_modules():
  missing = []
  for module, package in (("PIL", "Pillow"), ("yaml", "PyYAML")):
    try:
      found = importlib.util.find_spec(module) is not None
    except (ImportError, ValueError):
      found = False
    if not found:
      missing.append(package)
  if not missing:
    return
  lines = [
    "Missing Python modules: %s" % ", ".join(missing),
    "Install them and try again:",
    "  python3 -m pip install pillow pyyaml",
    "On Ubuntu/Debian: sudo apt install python3 python3-pil python3-yaml",
  ]
  raise SystemExit("\n".join(lines))


def main():
  parser = argparse.ArgumentParser(
      description="Create zelda3_assets.dat from your own supported US ROM.")
  parser.add_argument("rom", nargs="?", metavar="ROM",
      help="path to zelda3.sfc (default: search the roms folder)")
  parser.add_argument("-o", "--output", metavar="PATH",
      help="write the output to PATH (default: %s)" % (GAME_DIR / OUTPUT_NAME))
  args = parser.parse_args()

  if sys.version_info < (3, 6):
    raise SystemExit("Python 3.6 or newer is required.")

  restool = find_extractor()
  if restool is None:
    raise SystemExit(
        "Could not find the asset extractor next to this script.\n"
        "Extract the full package first: tools/assets/restool.py and\n"
        "tools/other/3x5_font.png must be present.")

  rom = find_rom(args.rom)
  check_python_modules()

  # The extractor writes decoded sprite sheets into assets/sprites. The
  # directory is tracked in a source checkout but may be missing from a
  # minimal unpack of the packaged helper.
  sprites_dir = restool.parent / "sprites"
  try:
    sprites_dir.mkdir(parents=True, exist_ok=True)
  except OSError as e:
    raise SystemExit("Could not create %s: %s" % (sprites_dir, e))

  output = Path(args.output).expanduser() if args.output else GAME_DIR / OUTPUT_NAME
  if not output.is_absolute():
    output = (Path.cwd() / output).resolve()
  tmp = output.with_name(output.name + ".tmp")

  try:
    if tmp.exists():
      tmp.unlink()
    print("ROM:    %s" % rom, flush=True)
    print("Output: %s" % output, flush=True)
    print("Extracting game data from your ROM. This may take a minute...", flush=True)
    cmd = [sys.executable, str(restool), "--extract-from-rom",
           "-r", str(rom), "--output", str(tmp)]
    result = subprocess.run(cmd, cwd=str(restool.parent))
    if result.returncode != 0:
      raise SystemExit("Asset extraction failed. Review the messages above.")
    if not tmp.is_file() or tmp.stat().st_size == 0:
      raise SystemExit("Asset extraction did not create %s." % OUTPUT_NAME)
    with open(tmp, "rb") as f:
      magic = f.read(len(ASSET_MAGIC))
    if magic != ASSET_MAGIC:
      raise SystemExit("The extracted file failed validation.")
    os.replace(str(tmp), str(output))
  finally:
    if tmp.exists():
      try:
        tmp.unlink()
      except OSError:
        pass

  print("")
  print("Success: %s" % output)
  print("Copy zelda3_assets.dat beside EBOOT.PBP in PSP/GAME/TRAIL and launch TRAIL.")


if __name__ == "__main__":
  main()
