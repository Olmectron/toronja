# Toronja Transfer

Moves files between a PC and the console's SD card over the local network, much faster than
an FTP server: the network and the card each on a thread of their own, a queue of a fixed number
of 1 MiB blocks between them, the file reserved at its final size, and a small socket receive
buffer (256 KiB), so that when the card is behind the sender is held back by the connection
itself and the data comes in at one steady pace. It is the same receiver as nx2-flow's menu.
Builds for Switch 1 (libnx) and Switch 2 (libounce):

    make                    # Switch 1
    make PLATFORM=switch2   # Switch 2
    make PLATFORM=switch2 CANVAS=<nx2-flow>/menu/source   # without FreeType (baked font)

Open the app on the console; it shows its address and listens on TCP port 28302. On the PC
use `transferir.py` (kept with the user's LAN scripts, not in this repository) or
`nup.send()` of nx2-recomp's tools. Startup steps, errors and the figures of every file of
8 MiB or more (speed, longest pause, how full the queue got, where the time went) go to
`sdmc:/switch/toronja-transfer.log`. Pressing + during a transfer cancels it: the partial
file is deleted and the PC sees the connection close.

On a Switch 2 a path that starts with `/usb:/` is on the USB drive plugged into the console
(FAT32 or exFAT, also in the dock) instead of the card: `/usb:/Games/game.nsp`. Every command
works there. The drive is opened at the first such path and let go when the app closes (or when
it is taken out). It is never formatted, and a file takes its place only once all of it has
arrived. Wait for the transfer to end before you pull the drive out.

Optional settings, `sdmc:/switch/toronja-transfer.ini`, one `key=value` per line:

| key | default | meaning |
|-----|---------|---------|
| `block_kb`  | 1024 | one write to the card (64 to 4096) |
| `queue`     | 8    | blocks between the network and the card (2 to 64) |
| `rcvbuf_kb` | 256  | the socket's receive buffer (64 to 2048) |
| `kbps`      | 0    | a cap on the pace in KB/s, for a card that stalls now and then; 0: none |
| `split_mb`  | 0    | files over this many MB are always written in parts of that size |

A card of the FAT32 kind takes no file of 4 GiB or more: when such a file can't be made
whole, it is written as parts, `<name>.001`, `<name>.002`, ... of 4,294,901,760 bytes each.

## Protocol

Little-endian. One connection carries any number of requests, one after another.

Request: `"TTX1"`, `u8 op`, `u16 path length`, path (UTF-8, starts with `/`, relative to the
card's root, no `..`; since 1.3.0, on a Switch 2, `/usb:/...` is the USB drive).

Reply: `u8 status`. 0 is success and the body follows; otherwise `u16 length` and a message.

| op | name   | request body | reply body |
|----|--------|--------------|------------|
| 0  | PING   | -            | `u64 free`, `u64 total`, `u16 length`, version text |
| 1  | LIST   | -            | `u32 count`, `u32 bytes`, then per entry `u8 is_dir`, `u64 size`, `u64 mtime`, `u16 length`, name |
| 2  | PUT    | `u64 size`   | status once the file is created; the client then sends `size` bytes; then status and `u32 crc32` |
| 3  | GET    | -            | `u64 size`, `size` bytes, `u32 crc32` |
| 4  | DELETE | -            | - (a file or an empty folder) |
| 5  | HASH   | -            | `u64 size`, `u32 crc32` (read back from the card) |
| 6  | MKDIR  | -            | - (with every folder on the way) |
| 7  | RENAME | `u16 length`, new path | - (a file or a folder; creates the folders on the way; fails if the new path exists) |
| 8  | RMTREE | -            | `u32 entries` removed (a folder with everything in it, or a file) |
| 9  | STAT   | -            | `u8 kind` (0 none, 1 file, 2 folder), `u64 size`, `u64 mtime` |
| 10 | COPY   | `u16 length`, destination | `u64 bytes` written (a file or a folder, copied on the card; fails if the destination exists) |
| 11 | GETAT  | `u64 offset` | as GET from that byte on: `u64 bytes left`, the bytes, `u32 crc32` of them (to resume a download) |

PING's sizes are the card's. RENAME stays on one drive; COPY goes from one to the other.

Ops 7 to 11 came with 1.2.0. An older server hangs up on an op it doesn't know, so a client
reads the version in PING's text first.

PUT creates the folders on the way, writes to `<path>.ttpart` and renames it over the target
only when every byte arrived. The CRC-32 (zlib's) is computed on the console from the bytes
written to or read from the card. After an error in the middle of a transfer the server hangs
up.

## The USB drive's code

`source/usb` is nx2-flow's reader of USB drives with writing added: `usb:hs` (`usbms_hs.c`),
SCSI (`usbdisk.c`), [FatFs](http://elm-chan.org/fsw/ff/) (`fatfs`, its own licence beside it)
and the C library's device `usb:` (`usbdev.c`). `test/run.sh` runs it on a PC against images of
drives, and checks with `fsck` what it wrote.
