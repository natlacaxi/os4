#!/bin/bash
set -euo pipefail; mkdir -p out
sudo apt-get update -qq && sudo apt-get install -y -qq python3-pil
make; make test; make ui; make image
UI=05_TALCO_EXPERIENCE/launcher/ui
gcc -O2 -Wall -Wextra -I$UI -o build/talco-ui $UI/talco_ui.c $UI/gfx.c $UI/launcher.c $UI/host_linux.c
build/talco-ui --render-host build/files-host.ppm 1280 800 6 /usr
build/talco-ui --render-host build/settings-host.ppm 1280 800 13
python3 17_BUILD_SYSTEM/image_builder/test_mkbootimg.py
python3 -c "from PIL import Image; [Image.open(f'build/{n}.ppm').save(f'out/{n}.png') for n in ('phone','tablet','calc','notes','a34','files','settings','files-host','settings-host')]"
cp build/talco-os3.tar.gz out/
