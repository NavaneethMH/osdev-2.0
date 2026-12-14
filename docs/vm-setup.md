# TinyOS VM setup

TinyOS is a 32-bit x86 learning OS. The supported and tested VM path is QEMU on Ubuntu. This guide also explains the VirtualBox disk layout, but direct TinyOS boot in VirtualBox has not been verified.

## Boot image and data disk

- The bootable CD image is `build/tinyos.iso`. It contains GRUB, the kernel, and bundled installer apps. Rebuilding or replacing this ISO does not erase saved files.
- The persistent raw data disk is `disk/tinyos.img`. TinyOS stores its files and account settings here. Keep this disk to retain data between boots, and back it up before storage experiments.
- These are separate devices. Do not use the ISO as the writable data disk or overwrite an existing data disk when creating a fresh VM.

## Recommended QEMU setup

Install the build and VM tools listed in the README, clone the repository into the Ubuntu filesystem, and run:

```bash
make check
make -B serial-run
```

`make check` runs the host parser and allocator tests and rebuilds the ISO. `make -B serial-run` boots that ISO and attaches `disk/tinyos.img` as the primary IDE master. It creates a 16 MiB blank data disk only when that file does not already exist. The CD image is booted first; the raw disk remains attached for filesystem storage.

At the first setup shell, set a root password with `passwd root`. Set a separate guest password with `passwd guest` if you want to test guest access. Then run `fsck` and confirm the filesystem is clean. Use `shutdown` as root to power off from TinyOS; otherwise close QEMU after it has finished disk activity.

## Boot a downloaded release ISO

Download `tinyos.iso` and `tinyos.iso.sha256` from the same GitHub Release. In a terminal, verify the file before booting:

```bash
sha256sum -c tinyos.iso.sha256
```

Create a separate disk once, and leave any existing `tinyos-data.img` in place on later runs:

```bash
mkdir -p tinyos-vm
cd tinyos-vm
if [ ! -e tinyos-data.img ]; then truncate -s 16M tinyos-data.img; fi
qemu-system-i386 -boot order=d -cdrom /path/to/tinyos.iso \
  -drive file=tinyos-data.img,format=raw,if=ide,index=0,media=disk \
  -serial stdio -m 128M -netdev user,id=net0 \
  -device rtl8139,netdev=net0
```

Replace `/path/to/tinyos.iso` with the downloaded ISO's absolute path. The guarded `truncate` creates only a missing data disk and leaves an existing one untouched. The `-cdrom` ISO is boot media, while `tinyos-data.img` is the persistent writable disk.

## VirtualBox layout (experimental)

If you want to try direct VirtualBox boot, create a 32-bit Linux VM with at least 128 MiB RAM, disable EFI, and add an IDE controller. Attach the writable data VDI as the primary master and the ISO as a CD-ROM on the secondary IDE position. Set the optical drive before the hard disk in boot order. Keep the ISO and VDI as separate files. TinyOS's direct VirtualBox boot path has not yet been validated; use the QEMU steps above for the supported setup.

## Resetting or backing up

To save state, power off TinyOS and copy `disk/tinyos.img` to a safe location. To start with an empty filesystem, first power off TinyOS, then move the existing data disk aside and create a new blank one:

```bash
mv disk/tinyos.img disk/tinyos-backup.img
make disk-image
```

This reset creates an empty data disk and does not alter the ISO. It also means TinyOS will no longer see the files and account settings on the moved disk unless you restore it. Never reset the ISO to clear user data; the ISO contains no persistent user data.

For recovery experiments, use `make recovery-run`, which attaches `disk/tinyos-recovery.img` instead of the normal data disk. Keep the two disks separate.
