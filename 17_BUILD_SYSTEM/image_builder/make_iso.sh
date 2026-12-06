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
set timeout=1
set default=0
insmod all_video
set gfxmode=auto
set gfxpayload=keep
menuentry "TALCO-OS3" {
    linux /boot/talco console=tty0 console=ttyS0 panic=-1 loglevel=3
}
menuentry "TALCO-OS3 (clavier QWERTY)" {
    linux /boot/talco console=tty0 console=ttyS0 panic=-1 loglevel=3 talco.kbd=qwerty
}
CFG
grub-mkrescue -o "$OUT" "$W" 2>&1 | tail -3
ls -l "$OUT" | awk '{print "== OK : '"$OUT"' (" $5 " octets)"}'
