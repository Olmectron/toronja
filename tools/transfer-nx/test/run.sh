#!/bin/sh
# The USB drive's code on a PC (Linux or WSL): needs gcc, fdisk, exfatprogs and dosfstools.
set -e
cd "$(dirname "$0")"
W=${W:-/tmp/ttusb}; rm -rf $W; mkdir -p $W
gcc -g -O1 -Wall -Wno-missing-braces -fsanitize=address,undefined -Ifake -o $W/usb_test usb_test.c \
    ../source/usb/usbdev.c ../source/usb/usbdisk.c ../source/usb/fatfs/ff.c ../source/usb/fatfs/ffunicode.c
for kind in exfat fat32 exfat-gpt; do
    I=$W/$kind.img; K=$W/$kind; mkdir $K
    truncate -s 600M $I
    case $kind in
    *-gpt) printf 'label: gpt\nstart=2048, type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7\n' | /usr/sbin/sfdisk -q $I ;;
    exfat) printf 'label: dos\nstart=2048, type=7\n' | /usr/sbin/sfdisk -q $I ;;
    *) printf 'label: dos\nstart=2048, type=c\n' | /usr/sbin/sfdisk -q $I ;;
    esac
    truncate -s 598M $W/vol
    case $kind in
    exfat*) /usr/sbin/mkfs.exfat -c 32K $W/vol >/dev/null ;;
    *) /usr/sbin/mkfs.vfat -F 32 -s 8 $W/vol >/dev/null ;;
    esac
    dd if=$W/vol of=$I bs=1M seek=1 conv=notrunc status=none
    $W/usb_test $I $K
    dd if=$I of=$W/vol bs=1M skip=1 count=598 status=none
    case $kind in
    exfat*) /usr/sbin/fsck.exfat -n $W/vol ;;
    *) /usr/sbin/fsck.vfat -n $W/vol ;;
    esac || echo "  (fsck: $?)"
done
