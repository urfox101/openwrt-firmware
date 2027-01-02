#!/bin/sh
# Usage: tests/usb-disk.sh. Runs usb-disk with a pretended mount.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/bin"
export USB_BASE="$work/usb" USB_MOUNTS="$work/mounts" WORK="$work" PATH="$work/bin:$PATH"
: > "$work/mounts"
cat > "$work/bin/block" <<'E'
#!/bin/sh
case $2 in
/dev/sda) ;;
/dev/sda1) echo '/dev/sda1: UUID="1" LABEL="MY TYPE" VERSION="FAT32" TYPE="vfat"' ;;
/dev/sda2) echo '/dev/sda2: UUID="2" TYPE="ntfs"' ;;
/dev/sda3) echo '/dev/sda3: UUID="3" TYPE="swap"' ;;
/dev/sda4) echo '/dev/sda4: UUID="4" VERSION="1.0" TYPE="ext4"' ;;
esac
E
cat > "$work/bin/mount" <<'E'
#!/bin/sh
echo "$*" >> "$WORK/log"
case "$*" in
*remount*) exit 0 ;;
*ntfs3*) case "$*" in *" ro,"*) ;; *) exit 1 ;; esac ;;
*ext4*) exit 1 ;;
esac
echo "$5 $6 $2 rw 0 0" >> "$USB_MOUNTS"
E
cat > "$work/bin/umount" <<'E'
#!/bin/sh
grep -v " $1 " "$USB_MOUNTS" > "$WORK/new" || true
mv "$WORK/new" "$USB_MOUNTS"
E
printf '#!/bin/sh\n' > "$work/bin/logger"
chmod +x "$work/bin/"*
run() { sh "$here/devices/tuf-ax6000/files/usr/sbin/usb-disk" "$@"; }
is() { [ "$2" = "$3" ] || { echo "FAIL $1: got '$2', expected '$3'"; exit 1; }; echo "ok $1"; }
count() { grep -c "$1" "$work/mounts" || true; }

run prepare; run prepare
is 'one place, prepared once' "$(count ' tmpfs ')" 1
is 'the place is read-only' "$(grep -c 'tmpfs -o ro,' "$work/log")" 1
run add sda1
is 'FAT is mounted' "$(grep sda1 "$work/mounts")" "/dev/sda1 $work/usb/sda1 vfat rw 0 0"
is 'FAT with Chinese names' "$(grep -c 'vfat -o [^ ]*,utf8,' "$work/log")" 1
run add sda1
is 'not mounted twice' "$(count sda1)" 1
run add sda2
is 'unclean NTFS can be read' "$(count 'sda2 ntfs3')" 1
run add sda; run add sda3
is 'no file system, no mount' "$(wc -l < "$work/mounts" | tr -d ' ')" 3
if run add sda4; then echo 'FAIL a failed mount counts as success'; exit 1; fi
is 'nothing stays of a failed mount' "$([ -e "$work/usb/sda4" ] && echo there || echo gone)" gone
for d in mtdblock0 ubiblock0_0 ubi0_1 loop0; do run add $d || true; done
is 'internal flash is left alone' "$(grep -cE 'mtd|ubi|loop' "$work/log" || true)" 0
if run add ../sda1; then echo 'FAIL path as a name'; exit 1; fi
run remove sda1
is 'removed' "$(count sda1) $([ -e "$work/usb/sda1" ] && echo there || echo gone)" '0 gone'
run remove sda1
is 'read-only again at the end' "$(grep remount "$work/log" | tail -n 1)" "-o remount,ro $work/usb"
