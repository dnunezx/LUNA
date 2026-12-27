#!/bin/sh
# Build private copies. The frontend, its submodules and the installed SDK stay intact.
set -eu
core=$1
frontend=$2
out=$3
mkdir -p "$out"
work=$(mktemp -d)
cp -R "$frontend/iop/mmceman/mmceman" "$work/mmceman"
python3 "$core/tools/prepare-mmce-driver.py" "$work/mmceman"
cp -R "$frontend/iop/udpfs" "$work/udpfs"
for driver in mmceman udpfs/smap udpfs/ministack udpfs/udpfs; do
    make -C "$work/$driver" clean DEBUG=0 LOCAL_UDPTTY=0 UDPFS_IOMAN=1
    make -C "$work/$driver" DEBUG=0 LOCAL_UDPTTY=0 UDPFS_IOMAN=1
done
cp "$work/mmceman/irx/mmceman.irx" "$work/udpfs/smap/irx/smap.irx" \
   "$work/udpfs/ministack/irx/ministack.irx" "$work/udpfs/udpfs/irx/udpfs_ioman.irx" "$out/"
