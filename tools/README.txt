TRAIL desktop asset converter

This folder converts your own supported US ROM into zelda3_assets.dat.
It runs on a computer with Windows, Linux, or macOS, not on the PSP.
The package does not include the ROM or any extracted game data.

Requirements

Python 3.6 or newer with Pillow and PyYAML. Install the modules with:

  Ubuntu/Debian: sudo apt install python3 python3-pil python3-yaml
  macOS:         python3 -m pip install pillow pyyaml
  Windows:       python -m pip install pillow pyyaml
                 (or: py -3 -m pip install pillow pyyaml)

The converter checks for these modules and prints the install commands
if they are missing.

Prepare the ROM

Put your supported US ROM in the roms folder beside EBOOT.PBP named
zelda3.sfc (zelda3.smc is also accepted). The converter also accepts
zelda3.sfc or zelda3.smc directly in the game folder, in tools/roms/,
and in the Memory Stick root roms folder when the game folder is at
PSP/GAME/TRAIL (for example on a Memory Stick). You can skip this step
and drag your ROM file onto extract_assets.sh or extract_assets.bat.

Run the converter

  Linux/macOS:
    chmod +x extract_assets.sh
    ./extract_assets.sh

  Windows:
    double-click extract_assets.bat

To use a ROM from another location, pass its path as an argument:

  ./extract_assets.sh /path/to/zelda3.sfc
  extract_assets.bat C:\path\to\zelda3.sfc

To write the output somewhere other than beside EBOOT.PBP:

  ./extract_assets.sh /path/to/zelda3.sfc -o /path/to/zelda3_assets.dat

The Python script can also be run directly:

  python3 extract_assets.py [ROM]

The converter writes zelda3_assets.dat beside EBOOT.PBP. It replaces an
existing zelda3_assets.dat only after the new file is complete and
validated; a failed run leaves the existing file unchanged. Copy the
PSP/GAME/TRAIL folder back to the Memory Stick and launch TRAIL.

Extraction writes intermediate files into the converter's assets folder
(tools/assets in the release package) on the computer running the
converter. TRAIL does not need those files, so you can delete them
afterward.

The scripts call the MIT-licensed extractor in assets/. The converter is
desktop-only. On the PSP, the launcher converts with a compatible
zelda3_assets.bps beside EBOOT.PBP and a ROM at ms0:/roms/zelda3.sfc;
see INSTALL.txt.
