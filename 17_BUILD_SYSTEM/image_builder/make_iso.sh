#!/bin/bash
# Construit talco-os3.iso : image bootable BIOS + UEFI (GRUB) contenant le noyau Linux + TALCO.
# Usage : make_iso.sh [image_noyau] [sortie.iso]    (necessite grub-mkrescue, xorriso, mtools, grub-pc-bin, grub-efi-amd64-bin)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
IMG="${1:-$ROOT/build/talco-linux-x86_64.img}"; OUT="${2:-$ROOT/out/talco-os3.iso}"
[ -f "$IMG" ] || { echo "ERREUR : noyau absent ($IMG) -> ./01_KERNEL/linux/build_linux.sh x86_64"; exit 1; }
W="$ROOT/build/iso"; rm -rf "$W"; mkdir -p "$W/boot/grub" "$(dirname "$OUT")"
cp "$IMG" "$W/boot/talco"
cat > "$W/boot/grub/grub.cfg" <<'CFG'
set timeout=2
set default=0
insmod all_video
# mode graphique transmis au noyau (ecran de TALCO) : essaye plusieurs tailles puis la taille par defaut
set gfxpayload=1280x800x32,1024x768x32,800x600x32,auto
# messages GRUB aussi sur le port serie (diagnostic en machine virtuelle ; sans effet sur un PC sans port serie)
serial --unit=0 --speed=115200
terminal_input --append serial
terminal_output --append serial
menuentry "TALCO-OS3" {
    linux /boot/talco console=tty0 console=ttyS0,115200 panic=-1 loglevel=4 earlycon=uart8250,io,0x3f8,115200
}
menuentry "TALCO-OS3 (clavier QWERTY)" {
    linux /boot/talco console=tty0 console=ttyS0,115200 panic=-1 loglevel=4 earlycon=uart8250,io,0x3f8,115200 talco.kbd=qwerty
}
CFG
grub-mkrescue -o "$OUT" "$W" 2>&1 | tail -3
ls -l "$OUT" | awk '{print "== OK : '"$OUT"' (" $5 " octets)"}'
