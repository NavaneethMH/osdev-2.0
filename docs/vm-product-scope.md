# TinyOS VM Product Scope

## Product statement

TinyOS is a from-scratch operating-system project for learning, experimentation, and small interactive demos inside a virtual machine. It is distributed as a bootable ISO. The host computer's operating system remains the system the user boots; TinyOS runs only as a guest VM. Persistent TinyOS data lives on a separate virtual disk attached to that guest.

TinyOS is experimental. This scope does not claim that it is secure for sensitive data, suitable for production workloads, or compatible with arbitrary computers. Production qualification, if achieved later, will apply only to named VM profiles and use cases.

## Intended users

- **Learners** who want to explore how a small OS boots and how its kernel, shell, memory, filesystem, and virtual devices work.
- **Contributors** who want to develop or review TinyOS and need a repeatable VM-based build and test path.
- **VM users** who want to boot the released ISO, explore the documented shell and demos, and keep TinyOS files on a separate virtual disk.

## Primary tasks

1. Build or download a TinyOS ISO and boot it in the documented supported VM profile without changing the host bootloader or host disks.
2. Explore the shell, bundled demos, and currently supported virtual devices.
3. Save and inspect basic TinyOS files across VM reboots using the separate virtual data disk.
4. Back up, reset, or recover the virtual data disk using the documented procedures and disposable copies.
5. Reproduce a bug in a disposable VM and share sanitized logs, exact steps, and the VM profile without sharing private data or a personal disk image.

## Explicit non-goals

- Installing TinyOS on a physical computer, replacing the host OS, changing a host bootloader, or writing to a host disk.
- Passing a physical disk through to TinyOS or using a host disk as TinyOS storage. TinyOS storage is a VM-owned virtual disk.
- Serving as a daily-use desktop, general-purpose server, cloud host, or replacement for Linux, Windows, or macOS.
- Safety-critical, regulated, medical, financial, confidential, or otherwise high-consequence workloads.
- Protecting sensitive passwords or data, resisting a malicious host or hypervisor, or isolating mutually hostile tenants.
- Running arbitrary third-party software, providing POSIX compatibility, or promising broad physical-hardware support.
- Treating unqualified VM profiles, experimental drivers, or unsupported devices as supported merely because they happen to boot.

## Operating boundaries

- QEMU is the current supported and tested VM path. Direct VirtualBox boot is experimental until it passes the same declared acceptance suite.
- The ISO is boot media; the writable data disk is a separate guest-owned virtual disk. Keep backups and recovery experiments separate from normal data.
- Current credentials are educational features. Do not reuse real passwords or save sensitive information in TinyOS.
- Network and device capabilities are limited to the documented VM configuration. They do not imply general internet access or compatibility with host hardware.
- The host's VM application and hypervisor remain responsible for the boundary between guest and host. TinyOS does not claim to replace that isolation boundary.

## M1 acceptance criteria

- This document names the intended users and the five primary VM tasks above.
- The non-goals explicitly exclude physical-host installation and disks, high-consequence use, arbitrary hardware, and general-purpose compatibility.
- The VM-first roadmap and README link to this scope so future architecture and release decisions can be checked against it.
