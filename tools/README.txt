TRAIL desktop asset converter

This folder converts your own supported US ROM into zelda3_assets.dat.
It runs on a computer, not on the PSP. The package does not include the
ROM or any extracted game data.

1. Put your ROM in the roms folder beside EBOOT.PBP named zelda3.sfc
   (zelda3.smc is also accepted). You can also skip this step and drag
   your ROM file onto extract_assets.sh or extract_assets.bat.
2. Install Python 3 with Pillow and PyYAML:
   Ubuntu/Debian: sudo apt install python3 python3-pil python3-yaml
   Windows/macOS: python -m pip install pillow pyyaml
   Windows may use: py -3 -m pip install pillow pyyaml
3. Run the converter:
   Linux/macOS:
     chmod +x extract_assets.sh
     ./extract_assets.sh
   Windows:
     double-click extract_assets.bat
   Pass a ROM path to use a ROM from another location:
     ./extract_assets.sh /path/to/zelda3.sfc
     extract_assets.bat C:\path\to\zelda3.sfc

The converter writes zelda3_assets.dat beside EBOOT.PBP. Copy the game
folder back to the Memory Stick and launch TRAIL.

The scripts call the MIT-licensed extractor in assets/. Extraction writes
intermediate files into assets/ on the computer running the converter.
