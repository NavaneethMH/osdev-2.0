# TinyOS VM Support Contract

This document defines the VM profile TinyOS currently supports and the profiles that remain experimental. It describes guest virtual hardware only; it does not authorize physical-host installation, host-disk access, or physical-device passthrough.

The project has selected x86_64 with UEFI as its long-term direction in [ADR 0001](architecture-decisions/0001-x86_64-uefi-vm-target.md). That decision does not change this contract: the currently supported image remains 32-bit and BIOS-booted until the new profile passes the documented migration and qualification gates.

## Required QEMU profile

Use the QEMU build included in Ubuntu's `qemu-system-x86` package. The repository does not yet pin a minimum QEMU package version; include `qemu-system-i386 --version` in reports for compatibility problems. Version capture and clean-environment reproducibility are planned under Stage 14.

| Setting | Required profile |
| --- | --- |
| Emulator | `qemu-system-i386` |
| Machine | `pc` PC platform (legacy i440FX/PIIX-compatible machine) |
| Firmware and boot | Legacy PC BIOS supplied by QEMU; boot the GRUB El Torito ISO. UEFI is not supported. |
| CPU | One 32-bit x86 vCPU. The qualification command `make compat-run` selects QEMU's `qemu32` CPU model explicitly. |
| Memory | 128 MiB RAM, as set by the Makefile run targets. Other sizes are not qualified. |
| Boot media | `build/tinyos.iso` attached as a CD-ROM and selected first in boot order. |
| Writable storage | Separate 16 MiB raw image, attached as IDE primary master. The default is `disk/tinyos.img`; recovery tests use `disk/tinyos-recovery.img`. Never attach a host physical disk. |
| Display | PC VGA with GRUB framebuffer handoff. GRUB requests `1024x768x32,auto`; TinyOS validates the returned mode and supports text-only fallback. QEMU may provide a different valid resolution/pixel depth. |
| Keyboard and mouse | Emulated PS/2 keyboard (IRQ1) and PS/2 mouse (IRQ12). Missing mouse support must not prevent keyboard shell use. |
| Timer and interrupts | PIT and legacy PIC. Local APIC/SMP operation is not enabled. |
| Network | RTL8139 NIC connected to QEMU user-mode networking (`-netdev user`). This provides a NAT-style guest network for the supported DHCP, DNS, IPv4/ICMP, and bounded UDP features. No bridge, port forwarding, or inbound service is part of this profile. |
| Audio | QEMU PC speaker connected to the PulseAudio-compatible `pa` backend. Audio can be omitted for a no-audio host, but audio behavior is then outside that run's acceptance checks. |
| Serial | `-serial stdio` for the repeatable test profile and diagnostics. |

The standard launch targets preserve `disk/tinyos.img` and create it only if missing. They do not reset it. Power off TinyOS before copying or moving a virtual disk. See [`vm-setup.md`](vm-setup.md) and [`limits-and-recovery.md`](limits-and-recovery.md) for the safe disk workflow.

The standard, explicit `qemu32`, and missing-NIC profiles were verified in QEMU on 2026-12-15. Each passed the PCI, power, audio, CPU, uptime, and filesystem checks; `fsck` reported zero errors. The missing-NIC profile found five PCI functions, reported the RTL8139 unavailable, and kept the shell usable.

## Qualification commands

Run these from the Ubuntu project directory. `make -B serial-run` is the normal rebuild-and-boot path. `make compat-run` is the explicit CPU qualification profile used for reproducibility; it selects one `qemu32` vCPU. `make no-net-run` removes the NIC and checks graceful network fallback.

```sh
make -B serial-run
make compat-run
make no-net-run
```

Keep one QEMU VM open at a time when using the same data disk. For release qualification, use a disposable data disk or a clean VM copy, then check `netinfo`, `powerinfo`, `audioinfo`, `smpinfo`, `uptime`, and `fsck`. The full profile-specific checklist is in [`platform-support.md`](platform-support.md).

## Experimental or unsupported profiles

- **VirtualBox:** direct TinyOS boot remains experimental until the same boot, persistence, recovery, device-fallback, and filesystem checks are repeatably recorded for a named VirtualBox version and VM configuration.
- **UEFI, q35, real hardware, multiple vCPUs, host-bridged networking, physical disk passthrough, and other storage controllers:** not supported by this contract. Do not infer support from a successful partial boot.
- **Display/audio variations:** optional features may be unavailable on other host backends. The kernel must report unavailable optional features and preserve shell access where possible.

## Keeping this contract current

If a Makefile launch option changes, update this table and `platform-support.md` in the same change. Add a VM profile to the supported list only after its exact configuration, QEMU/VirtualBox version, disk setup, checks, and results are recorded. Until Stage 14 adds versioned automated VM coverage, profile verification remains a documented manual check.
