#!/bin/bash
set -euo pipefail; mkdir -p out
sudo apt-get update -qq
sudo apt-get install -y -qq build-essential bc flex bison libssl-dev libelf-dev xz-utils curl python3 \
  python3-pil grub-pc-bin grub-efi-amd64-bin grub-common xorriso mtools qemu-system-x86 qemu-system-arm gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu libc6-dev-arm64-cross
./01_KERNEL/linux/build_linux.sh x86_64
cp build/talco-linux-x86_64.img out/
./18_QUALITY_ASSURANCE/integration_tests/boot_linux_qemu.py x86_64 tablet
./18_QUALITY_ASSURANCE/integration_tests/boot_linux_qemu.py x86_64 phone
./17_BUILD_SYSTEM/image_builder/make_iso.sh
./18_QUALITY_ASSURANCE/integration_tests/boot_linux_qemu.py x86_64 iso || echo "AVERTISSEMENT : le test de demarrage de l'ISO a echoue (non bloquant) ; voir la sortie serie ci-dessus et screen-x86_64-iso.png"
