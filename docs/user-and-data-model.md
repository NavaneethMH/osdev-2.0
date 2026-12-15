# TinyOS user and data model

This document defines the user, application, and persistent-data rules for the VM-first TinyOS product. It distinguishes behavior that the current kernel already provides from requirements for later stages. It does not claim that TinyOS is suitable for confidential data or hostile multi-user workloads.

## User roles

TinyOS currently has two built-in accounts:

| Account | UID/GID | Intended role | Current behavior |
| --- | ---: | --- | --- |
| `root` | 0/0 | System administration and recovery | Bypasses file permission checks and can change ownership. The initial setup flow allows root to set a password. |
| `guest` | 1000/1000 | Ordinary interactive use and demonstrations | Cannot change ownership and is limited by file and directory permissions. |

These identities and password hashes are stored on the virtual data disk. Password input is hidden, but credential generation and password derivation are educational implementations. Never reuse a real password or store sensitive data in TinyOS.

### Rules for applications

- Interactive use should run as `guest` by default. Administrative actions require an explicit root session; future startup flows must not silently grant applications root privileges.
- A user application runs with the identity and filesystem permissions of the account that launched it. Applications must not gain authority from their executable file or from the identity of the installer.
- Applications use documented TinyOS system calls and file operations. They must treat failed calls, unavailable devices, and missing files as normal errors. POSIX compatibility, arbitrary binaries, and concurrency-safe shared kernel services are not promised by the current ABI.
- Application data belongs on the persistent virtual disk. Bundled programs and files shipped in the ISO are replaceable boot content and must not be treated as the only copy of user data.
- A future account-management design may add multiple users, private home directories, groups, and per-app permissions. Until those features have an isolation model and tests, the built-in root/guest model remains the supported boundary.

## Where state lives

| State | Location | Expected lifetime |
| --- | --- | --- |
| Kernel, GRUB, bundled apps | `build/tinyos.iso` | Replaceable on rebuild or release update. |
| User files and directories | `disk/tinyos.img` filesystem | Persists across reboot and ISO replacement when the same disk is attached. |
| Root/guest credentials and file owner/mode metadata | `disk/tinyos.img` filesystem metadata | Persists with the data disk. A blank replacement disk starts fresh. |
| Runtime state, shell session, and in-memory process state | Guest RAM | Lost on shutdown or reboot. |

The supported profile uses a 16 MiB raw IDE virtual disk. The filesystem currently supports at most 16 combined file/directory entries, names up to 15 characters, and text files up to 32,768 bytes; it does not support embedded NUL bytes or general binary files. The ISO and the data disk are separate guest devices. Never attach a physical host disk or treat a shared host folder as the guest's authoritative storage.

## Persistence, backup, and reset

- Shut down TinyOS and close the VM before copying, moving, resizing, or repairing its data disk. A live raw-image copy may capture inconsistent sectors.
- Keep at least one known-good backup outside the active VM directory. Preserve the original image and make recovery attempts on a separate copy. Record which TinyOS release and filesystem format were used with the backup.
- To test the current documented recovery path, use `make recovery-run` and `disk/tinyos-recovery.img`; do not inject faults into `disk/tinyos.img`.
- Resetting means intentionally starting with a new blank data disk. Keep the old disk as a backup, then create a replacement only after confirming the guest is powered off. Resetting the ISO does not reset user data; replacing the data disk does.
- Do not promise undelete or general repair. Current `fsck` is read-only by default. Its confirmation-gated repair handles only unreferenced allocated clusters when no other errors are present; other corruption requires preserving the image and investigating a copy.

The concrete QEMU commands are in [`vm-setup.md`](vm-setup.md), and the limitations of the existing checker and recovery command are in [`limits-and-recovery.md`](limits-and-recovery.md).

## Compatibility and upgrade policy

Software release versions and filesystem format versions are separate. Updating the boot ISO must leave the attached data disk in place. Each disk format has an explicit version and documented interpretation; a newer kernel must never silently reinterpret unknown or invalid metadata as a blank disk.

Current filesystem behavior is documented in [`filesystem-format.md`](filesystem-format.md): formats 1 through 5 have known migration paths to version 6, and invalid metadata or unknown versions make file storage unavailable instead of triggering automatic formatting. Some supported migrations update the disk in place. Back up the disk before running a new kernel against valuable data, especially across a format migration.

Rules for future format changes:

1. Keep a reader for every format that the release claims to support, or state plainly that the format is no longer supported before the user boots the updater.
2. Validate the complete source disk and required free space before changing persistent state. Reject unknown versions and malformed metadata without writing to the disk.
3. Preserve the old disk or a recoverable copy until migration has passed integrity checks. Prefer a staged migration to a new image or a transaction with a tested rollback path; never rely on an untested in-place conversion for a future incompatible format.
4. On interruption or migration failure, leave the original data readable or stop with clear recovery instructions. Do not auto-format, partially accept a migration, or discard user files to make the new kernel boot.
5. Test migration, rollback, and repeated boot on disposable copies for every supported source format before releasing the new ISO.

These are product requirements, not all current implementation guarantees. Stage 14 adds repeatable persistence and fault tests; Stage 18 implements stronger atomic upgrade and recovery behavior.

## Milestone 3 acceptance criteria

- Account roles and current root/guest boundaries are explicit, including the educational password limitation.
- The ISO, persistent data disk, and volatile runtime state are distinguished.
- Backup, reset, and recovery rules preserve the original disk and use disposable copies for experiments.
- Known, unknown, and damaged filesystem versions have explicit compatibility behavior, and future migration requirements prohibit silent formatting or untested destructive conversion.
- README and the VM-first roadmap link to this model, and the Markdown roadmap PDF reflects the milestone status.
