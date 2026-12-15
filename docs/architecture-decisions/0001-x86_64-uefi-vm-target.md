# ADR 0001: x86_64 and UEFI as the long-term VM target

- **Status:** Accepted for future development
- **Date:** 2026-12-15
- **Scope:** Long-term guest architecture and boot firmware; this does not change the currently supported release profile.

## Context

TinyOS currently boots as a 32-bit x86 kernel through GRUB/Multiboot and QEMU's legacy PC BIOS. Its shell, user apps, account and permission model, filesystem, network demo, and device reports are built around a small educational kernel. The current BIOS image is tested and must remain available while the architecture changes. A 64-bit kernel and UEFI boot path will require changes to startup, paging, interrupt setup, user execution, and build/release tooling.

The product goal is a VM-first ISO that can be developed and tested without writing to the host OS or its disks. The first qualified target will remain QEMU; choosing a new architecture does not qualify UEFI, VirtualBox, real hardware, or a new device automatically.

## Decision

1. **Target x86_64 for the long-term kernel.** New kernel architecture work should use 64-bit virtual addresses, page tables, interrupt handling, and calling conventions. Keep one vCPU as the default until the SMP readiness gates are met.
2. **Target UEFI for the long-term boot profile.** Stage 15 will prototype and qualify a UEFI boot path in QEMU using OVMF. Secure Boot is outside this decision. The required bootloader/protocol implementation will be chosen during that prototype based on reproducible builds, diagnostics, and a maintainable handoff contract.
3. **Preserve the existing 32-bit BIOS image during migration.** Do not replace or remove the known-good image until the new image meets the acceptance gates below. It may then remain as a clearly labeled legacy or educational build while maintenance is practical; the release policy will decide its support lifetime separately.
4. **Keep guest data separate from boot media.** The ISO remains replaceable, and writable state remains on a separate VM-owned virtual disk. Do not use physical host disks or change host boot configuration.

## Feature continuity

| Existing feature or contract | Decision for the x86_64/UEFI path |
| --- | --- |
| QEMU ISO boot and serial diagnostics | Retain. Add a UEFI profile without removing the known-good BIOS profile during transition. |
| Shell, console, keyboard input, basic demos | Retain user-visible behavior; replace architecture-specific startup and input plumbing where needed. |
| Separate persistent virtual disk and filesystem data | Retain the user-data contract. Read format 6 and preserve names, contents, directory structure, credentials, owners, and modes through an explicit, tested compatibility path. |
| Root/guest roles and filesystem permissions | Retain as current behavior during migration; do not represent the educational password scheme as production security. Revisit the account model under Stage 20. |
| ELF32 i386 applications and syscall ABI | Not a long-term compatibility requirement. Rebuild bundled apps for a documented native ABI. Any ELF32 compatibility layer requires a separate design, isolation analysis, and tests before it is promised. |
| Multiboot 32-bit entry, protected-mode setup, 32-bit GDT/IDT and interrupt assembly, current paging/context-switch code | Replace or redesign for 64-bit mode and the selected boot handoff. Keep old code in the legacy image until the new path passes its gates. |
| Current Multiboot/BIOS handoff and legacy-only fallback paths | Replace or redesign for the selected 64-bit boot handoff and UEFI system tables. Preserve ACPI-based power reporting where supported; optional power functions must report unavailable rather than prevent boot. |
| PCI discovery and current QEMU IDE, RTL8139, PS/2, VGA, and PC-speaker features | Preserve user-visible behavior where practical behind driver interfaces. Requalify each device and fallback independently; no feature is assumed to work merely because the kernel is 64-bit. |
| Single-CPU scheduler demos | Retain only after they work with the new interrupt and address-space model. SMP remains disabled until its separate prerequisites pass. |

## Compatibility and migration rules

- Keep the format-6 disk layout stable while the architecture prototype is underway. CPU width and firmware mode alone do not justify changing persistent metadata.
- Before a future format change, write a versioned migration plan. Validate the complete source image, create or require a powered-off backup, and test migration and rollback on disposable copies.
- A newer kernel must refuse an unknown or corrupt filesystem safely. It must not auto-format, partially migrate, or silently discard saved files to complete boot.
- Never open the same writable data image in two running VMs. Migration and recovery operate on one offline disk image or its copy.
- Keep the release ISO bootable and the separate-disk workflow intact at each stage. The 32-bit BIOS build is the recovery path until the new build can boot, use the data disk, and run the retained feature set reliably.

## Acceptance gates before replacing the supported image

The x86_64/UEFI image cannot replace the current supported BIOS image until all of the following are demonstrated on a documented QEMU/OVMF profile:

1. A clean build creates a bootable ISO, boots repeatedly, reports early boot failures over serial, and remains usable when optional display, network, audio, or mouse support is absent.
2. The kernel validates firmware memory information and device mappings, handles exceptions and interrupts, and maintains correct user/kernel memory boundaries.
3. The selected single-CPU QEMU device profile initializes and reports its disk, console/input, and other claimed devices. Each optional network, audio, and power function has explicit pass/fallback checks.
4. A disposable copy of a format-6 data disk boots with the new image; `fsck` is clean; files, directories, credentials, ownership, and modes are preserved; reboot persistence passes. Unknown and damaged formats fail without writes or formatting.
5. Bundled applications are rebuilt for the chosen native ABI; their documented workflows and account permission checks pass under the new kernel.
6. The project documents the exact OVMF/QEMU versions, firmware files, machine settings, data-disk procedure, unsupported profiles, and recovery steps. Stage 14 automation and Stage 22 production gates still apply before any production claim.

## Consequences

- The 64-bit work is a staged parallel implementation rather than a risky replacement of the current image.
- Firmware and kernel architecture changes can be qualified independently from the existing data format and user-facing feature contracts.
- Maintaining both images has a cost. After the new path reaches feature and recovery parity, release policy can decide whether the BIOS image becomes legacy-only or is retired.
- UEFI boot success alone does not grant support for VirtualBox, Secure Boot, arbitrary devices, multiple CPUs, or production use.

## Implementation boundary

This ADR records the selected direction and its gates; it does not implement the 64-bit kernel, UEFI loader, new syscall ABI, ELF64 loader, or a filesystem migration. Those changes belong to later roadmap stages and must be reviewed and tested independently.
