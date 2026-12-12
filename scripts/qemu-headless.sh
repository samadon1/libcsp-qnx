#!/bin/bash
# Starts the unpacked QNX Everywhere QEMU quick start image without a display.
# mkqnximage --run opens a graphical window, which a server does not have.
#
#   scripts/qemu-headless.sh [image-dir]      default: ~/qnx800/images/qemu/qemu
#
# Run "mkqnximage --run" once first (it may fail to open a window, that is
# fine): it sets up the br0 bridge and DHCP that the guest uses.
# The guest's console goes to <image-dir>/output/qemu.out; its address shows
# up there and in the DHCP leases of the host.
set -euo pipefail

DIR=${1:-$HOME/qnx800/images/qemu/qemu}
cd "$DIR"

if [ -f output/qemu.pid ] && kill -0 "$(cat output/qemu.pid)" 2> /dev/null; then
	echo "already running, pid $(cat output/qemu.pid)"
	exit 0
fi

nohup qemu-system-x86_64 -smp 4 --enable-kvm --cpu host -m 4G \
	-drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
	-netdev bridge,br=br0,id=net0 \
	-device virtio-net-pci,netdev=net0,mac=52:54:00:cf:bf:ed \
	-pidfile output/qemu.pid -kernel output/ifs.bin \
	-serial file:output/qemu.out \
	-object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
	-display none -vga none -monitor none > /dev/null 2>&1 &

echo "started. Console log: $DIR/output/qemu.out"
