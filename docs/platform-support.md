# Supported virtual hardware profiles

Stage 11 targets BIOS-booted 32-bit x86 virtual machines. These profiles are
kept intentionally small so hardware behavior can be reproduced without
changing the persistent disk image.

The required machine, firmware, memory, disk, display, input, networking, and
audio settings are defined in [`vm-support-contract.md`](vm-support-contract.md).

## Device support matrix

| Device or service | Standard QEMU profile | Compatibility profile | Missing-NIC profile |
| --- | --- | --- | --- |
| CPU | QEMU default, one vCPU | `qemu32`, one vCPU | `qemu32`, one vCPU |
| Boot/display | PC machine, GRUB Multiboot, VGA framebuffer | Same | Same |
| Keyboard/mouse | PS/2 keyboard and mouse | Same | Same |
| Timer/interrupts | PIT with legacy PIC | Same | Same |
| Storage | IDE primary master, 16 MiB raw TinyOS disk | Same disk | Same disk |
| Network | RTL8139 with QEMU user networking | RTL8139 with QEMU user networking | No network device |
| Audio | QEMU PC speaker audio backend | QEMU PC speaker audio backend | QEMU PC speaker audio backend |
| Power | ACPI tables with QEMU-compatible fallback | Firmware-dependent; fallback is reported | Firmware-dependent; fallback is reported |

The current supported baseline is QEMU's default PC machine with one vCPU, IDE
disk, RTL8139 user networking, PC speaker audio, PS/2 input, PIT/PIC interrupts,
and a GRUB-provided framebuffer. A direct TinyOS boot in VirtualBox remains an
unverified profile; the documented QEMU network checks use QEMU user networking
and are not expected to work unchanged on VirtualBox networking.

## Repeatable profiles

The standard QEMU boot, shell, user-mode demo, filesystem, and device baseline
can also run unattended with `make -B vm-check`. It uses a fresh disposable
disk and checks each command's serial output; see [`vm-regression.md`](vm-regression.md).
The profile-specific steps below remain useful for compatibility and fallback
checks.

From Ubuntu, in the shared project directory:

```sh
make -B serial-run
```

This is the standard profile. In TinyOS, run `pci`, `netinfo`, `powerinfo`,
`audioinfo`, `smpinfo`, `netdemo`, `uptime`, and `fsck`. The expected profile
includes an RTL8139, a usable QEMU user-network gateway, PC speaker access,
ACPI reporting, and a clean filesystem.

```sh
make compat-run
```

This selects QEMU's older `qemu32` CPU model while keeping one vCPU and the
standard devices. Repeat `pci`, `netinfo`, `powerinfo`, `audioinfo`, `smpinfo`,
`uptime`, and `fsck`. CPU-specific information may be absent; `smpinfo` should
report unavailable fields without preventing the shell from running.

```sh
make no-net-run
```

This uses the same older CPU model but removes network devices. Run `pci`,
`netinfo`, `powerinfo`, `audioinfo`, `smpinfo`, `uptime`, and `fsck`. `netinfo`
should report that no RTL8139 is present. Network operations may fail or time
out, but they should return control to the shell; disk, timer, power, and audio
commands remain available.

All profiles reuse `disk/tinyos.img`; they do not recreate it. Close the QEMU
instance before starting another profile. The alternate profiles are manual
verification targets and do not run during the default build.

## Graceful fallback behavior

- Missing RTL8139: network status reports unavailable; network commands return
  an error or timeout without blocking normal shell use.
- Missing or unusable ACPI tables: `powerinfo` reports what was found and power
  controls use the documented QEMU/VirtualBox fallback paths when available.
- Missing framebuffer handoff: boot continues in the text display path and
  graphics-only demos report that the framebuffer is unavailable.
- Missing PS/2 mouse: boot continues, `mouseinfo` reports unavailable, and
  keyboard-driven commands remain usable.
- Missing CPU topology fields: `smpinfo` labels them unavailable. TinyOS starts
  only the bootstrap processor until the SMP prerequisites in
  [`smp-readiness.md`](smp-readiness.md) are implemented and verified.

Verified in QEMU on 2026-12-15: the standard and explicit `qemu32` profiles each
found six PCI functions, including RTL8139 at `00:03.0`; the missing-NIC profile
found five and reported `RTL8139 PCI device not found`. The power, audio, CPU,
uptime, and filesystem checks passed in all three profiles, with `fsck`
reporting zero errors. A direct TinyOS boot in VirtualBox remains unverified.
