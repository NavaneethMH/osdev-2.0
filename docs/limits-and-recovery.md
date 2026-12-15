# TinyOS limits, recovery, and versioning

TinyOS is an experimental learning OS. Use it in a disposable virtual machine and keep a backup of any data disk you care about.

## Known limits

- The maintained profile is a BIOS-booted 32-bit x86 PC in QEMU with one vCPU. Direct TinyOS boot in VirtualBox, UEFI boot, real hardware, and multicore execution are unverified or unsupported. TinyOS starts only the bootstrap processor.
- QEMU's emulated IDE primary master is the only supported storage device. The documented data disk is a 16 MiB raw image. The boot ISO and writable data disk are separate files.
- The filesystem holds at most 16 files and directories combined. Names are limited to 15 characters and file contents to 32,768 text bytes. Contents are text; embedded NUL bytes and general binary files are unsupported.
- Networking targets the QEMU RTL8139 adapter and user-mode network. TinyOS supports Ethernet/ARP, IPv4/ICMP, DHCP, DNS, and a small UDP interface; it is not a general TCP/IP stack and has no TLS support.
- User applications are small static ELF32 i386 executables using TinyOS's limited system calls and file API. TinyOS is not POSIX-compatible.
- Task switching and timer preemption are demonstrations with bounded task slots. Timer-driven preemption is enabled only for its demonstration; shared kernel services are not generally safe for concurrent use.
- Password storage and account separation are educational features. The salt source and PBKDF2 work factor are not suitable for protecting sensitive information. Do not use TinyOS credentials for real accounts.
- Memory, heap, page-table, file-count, and input sizes are bounded. Unsupported devices or missing optional framebuffer/audio/network features may be reported as unavailable.

The device matrix and tested fallback behavior are in [`platform-support.md`](platform-support.md). The filesystem layout is in [`filesystem-format.md`](filesystem-format.md).

## Protecting and resetting the data disk

`build/tinyos.iso` is boot media. Saved files and account settings live on `disk/tinyos.img`. Rebuilding the ISO and running `make clean` do not reset that data disk. Keep the VM powered off before copying or moving the raw image, and back it up before migration or recovery experiments.

To start with an empty filesystem without losing the old state, move the current disk aside and create a new one:

```bash
mv disk/tinyos.img disk/tinyos-backup.img
make disk-image
```

To restore the old state, power off TinyOS, move the empty `disk/tinyos.img` aside, and move `disk/tinyos-backup.img` back to `disk/tinyos.img`. Keep backup images named with the `.img` suffix so the repository ignores them.

Use `make recovery-run` for recovery experiments. It attaches `disk/tinyos-recovery.img`, separate from the normal data disk. The helper `tools/inject_fs_orphan.py` only accepts that recovery image name and should only be run while no VM has the image open.

`fsck` is read-only. If its only finding is unreferenced allocated clusters, `fsck repair` previews how many would be released; inspect the preview, then confirm with `fsck confirm` (or `fsck repair confirm`). This narrow repair only marks orphaned clusters free. It does not recover arbitrary damaged metadata, broken file chains, or lost file contents. It refuses repair when other errors are present. Keep a copy of the disk before confirming recovery. If the filesystem reports other corruption or a disk I/O error, stop file operations, power off cleanly if possible, and work on a copy or the recovery disk.

## Versioning

Software releases use `vMAJOR.MINOR.PATCH` tags. While the project is experimental, releases use `v0.x`; each tag identifies the source used to build its ISO. Pushing a `v*` tag runs the release workflow, checks the build, and creates a draft containing `tinyos.iso`, `tinyos.iso.sha256`, and a link to the VM guide. A maintainer reviews the draft before publishing it.

The on-disk filesystem format has its own version byte at LBA 0, independent of the software release tag. The current format is version 6. The kernel recognizes formats 1 through 6 and migrates versions 1-5 to version 6 during startup while preserving file data and supported metadata. Unknown versions and invalid metadata stop file-store use instead of silently reformatting the disk. See [`filesystem-format.md`](filesystem-format.md) for exact layouts and migration rules.

## Reporting a bug

Open a GitHub issue with the **TinyOS bug report** form. Include the TinyOS release tag or commit, host OS, VM and profile (`make serial-run`, `make compat-run`, or `make no-net-run`), exact commands, expected behavior, actual behavior, and relevant serial output. For intermittent problems, note whether a fresh disposable data disk reproduces them.

Do not include passwords, private data, or a personal raw disk image. For filesystem problems, reproduce with `disk/tinyos-recovery.img` and attach only the command output or a sanitized screenshot. If the system cannot boot, include the build command and the last visible boot/serial lines.
