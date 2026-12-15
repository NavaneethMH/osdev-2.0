# TinyOS VM-First Scaling Roadmap

This roadmap describes how to grow the existing TinyOS project into a dependable, useful operating system that boots from an ISO inside a virtual machine. The host computer remains untouched: TinyOS runs as a guest, with its own virtual disk for persistent data. This plan does not include installing TinyOS on a physical computer or writing to a host disk.

“Production” is scoped to the VM platforms and use cases that TinyOS explicitly supports. It does not mean compatibility with every PC, or suitability for safety-critical, regulated, or security-sensitive use. Each release must state its tested VM profile and known limits.

## Starting point

The Stage 12 roadmap is complete, and v0.1.0 has been published. The current project is an experimental 32-bit x86 kernel booted through GRUB/Multiboot. QEMU is the supported and tested VM path; direct VirtualBox boot remains experimental. The kernel has a shell, paging and allocator demos, limited user-mode ELF32 apps and system calls, a persistent versioned text-oriented filesystem, basic account/permission features, and small networking and device demos. These are a useful learning foundation, not yet a general-purpose OS.

Keep the existing milestone history in `README.md`. Use the stages below for future work. A stage is complete only when its acceptance checks pass, its limits are documented, and the VM ISO still boots with a separate persistent virtual disk.

## Product rules

- QEMU is the first supported target. Add another VM, such as VirtualBox, to the supported list only after its profile passes the same repeatable test suite.
- Boot from an ISO and attach a separate virtual disk for writable data. Build, install, update, recovery, and test procedures must not write to the physical host disk.
- Test risky storage changes on disposable copies or the dedicated recovery disk. Never use the user's personal data disk for fault injection.
- Prefer small, reviewable changes with a working bootable ISO at every stage. Keep known-good releases and their checksums available for rollback.
- Start with one CPU. Enable SMP only after locking, interrupt routing, per-CPU state, and race testing are ready.
- Do not call a release production-ready merely because it boots. It must meet the release gates near the end of this roadmap for its stated VM profiles and use cases.

## Stage 13 — Define the VM product

**Goal:** turn “a better TinyOS in a VM” into a testable product contract before major architecture changes.

1. **M1 — Use cases and non-goals. Complete.** [`vm-product-scope.md`](vm-product-scope.md) defines the intended VM users and tasks, keeps the host OS and disks out of scope, and excludes high-consequence workloads, arbitrary hardware, and general-purpose compatibility.
2. **M2 — VM support contract. Complete; verified in QEMU.** [`vm-support-contract.md`](vm-support-contract.md) records the QEMU machine, BIOS boot, CPU profiles, 128 MiB RAM, virtual disk, display, input, network, audio, and serial setup. The standard, explicit `qemu32`, and missing-NIC profiles booted; PCI/network/audio/power/CPU checks passed and `fsck` reported zero errors in all three. VirtualBox remains experimental pending the same repeatable checks.
3. **M3 — User and data model. Complete.** [`user-and-data-model.md`](user-and-data-model.md) defines the built-in account roles, application expectations, state locations, backup/reset/recovery rules, and explicit compatibility and migration requirements. It separates current format-6 behavior from requirements scheduled for later reliability and storage stages.
4. **M4 — Architecture decision. Complete.** [`architecture-decisions/0001-x86_64-uefi-vm-target.md`](architecture-decisions/0001-x86_64-uefi-vm-target.md) selects x86_64 and UEFI as the long-term QEMU target, keeps the tested BIOS image during migration, defines feature continuity and disk compatibility requirements, and sets gates before replacing the supported image. The current BIOS profile remains the only qualified boot profile.

**Exit gate:** a contributor can identify the supported VM profile, boot ISO, data disk, data-safety rules, and non-goals from the project docs without guessing.

## Stage 14 — Make changes reproducible

**Goal:** detect regressions quickly and make failures reproducible without relying on manual inspection alone.

1. **M1 — Baseline regression suite. Complete.** [`vm-regression.md`](vm-regression.md) documents `make -B vm-check`, which boots an isolated disposable disk and checks the shell, user-mode apps/demos, filesystem, network, and VM devices with explicit pass/fail output. Verified in Ubuntu/QEMU: all 34 shell checks passed, including both installed ELF apps and filesystem cleanup.
2. **M2 — Host-side tests and fuzzing. In progress; first slice verified in Ubuntu.** `make test` now applies 20,000 deterministic mutations to ELF inputs and 5,000 allocation/free operations to the heap in both normal and debug modes. `make sanitize-test` runs the ELF and heap suites under AddressSanitizer and UBSan; both targets passed. Host coverage for filesystem metadata and the remaining disk/user-input parsers is still outstanding.
3. **M3 — VM fault and persistence tests.** Exercise empty/full disks, invalid images, restart persistence, interrupted writes, recovery, and corrupted copies. Ensure tests never touch the normal user disk.
4. **M4 — CI and build provenance.** Build and test from a clean checkout, verify ISO contents, retain useful logs, and record the source commit and toolchain for every release artifact.

**Exit gate:** pull requests run deterministic host and QEMU checks; failures identify the failed scenario; data-disk tests use disposable images.

## Stage 15 — Establish a modern VM boot foundation

**Goal:** migrate deliberately toward a maintainable 64-bit VM kernel while keeping a known-good boot path available.

1. **M1 — Boot path prototype.** Build a separate x86_64 kernel image and boot it in QEMU with the selected firmware profile. Do not replace the known-good release image yet.
2. **M2 — Early platform and memory setup.** Validate firmware-provided memory regions, reserve kernel and device ranges, and initialize physical and virtual memory without assuming fixed addresses.
3. **M3 — Exceptions and interrupt foundation.** Add reliable exception reporting, a modern timer and interrupt-controller path for the selected VM, and serial diagnostics that work when graphics fail.
4. **M4 — Boot profile qualification.** Exercise cold boot, reboot, low-memory failure, missing optional devices, and ISO checksum/install instructions on the target QEMU profile.

**Exit gate:** the new kernel boots repeatably in the documented QEMU profile and fails safely with useful diagnostics. Keep the 32-bit image available until feature parity and disk migration are proven.

## Stage 16 — Isolated processes and safe memory

**Goal:** make user applications separate, bounded units that cannot read or corrupt kernel or peer-process memory.

1. **M1 — Per-process address spaces.** Create, switch, inspect, and destroy independent address spaces with explicit ownership and cleanup rules.
2. **M2 — User/kernel boundary.** Centralize checked copy-in/copy-out helpers, validate every syscall argument and length, and test invalid, unmapped, and boundary-crossing pointers.
3. **M3 — Process lifecycle and scheduling.** Add process creation, exit status, wait/reap behavior, resource limits, and a documented single-CPU scheduling model.
4. **M4 — Isolation regression.** Run multiple untrusted test apps that attempt invalid memory access, malformed syscalls, resource exhaustion, and exit/restart loops; the kernel must remain responsive and other processes must remain isolated.

**Exit gate:** hostile test applications cannot access kernel memory or another process's memory through supported interfaces, and cleanup returns resources to the system.

## Stage 17 — VM device and storage foundations

**Goal:** replace assumptions tied to one emulated device with checked interfaces and a small, explicit VM device set.

1. **M1 — Device discovery and driver boundaries.** Harden PCI enumeration and define driver interfaces, timeouts, error handling, and ownership for device I/O.
2. **M2 — Block-device abstraction.** Separate filesystem operations from IDE details; keep the existing device as a compatibility path during migration.
3. **M3 — Paravirtualized VM devices.** Add and qualify a virtio block device in QEMU; add virtio network only after the block and interrupt paths are stable.
4. **M4 — Device failure behavior.** Test missing, malformed, delayed, and failing devices. Boot without optional devices and report unavailable features instead of hanging or corrupting memory.

**Exit gate:** the supported QEMU profile has a documented, automated device matrix and clean fallback behavior. Other VM profiles remain experimental until they pass it.

## Stage 18 — Durable files and disk upgrades

**Goal:** provide a filesystem suitable for repeated VM use, with explicit crash behavior and safe upgrades.

1. **M1 — Filesystem requirements and format design.** Specify directories, file sizes, names, metadata, limits, integrity checks, and upgrade compatibility before choosing an implementation.
2. **M2 — Atomic updates and crash recovery.** Ensure interrupted writes recover to a consistent old or new state; test power-off at write boundaries using disposable images.
3. **M3 — Migration and backup tools.** Add versioned, tested migrations, disk checking, backup/restore instructions, and refusal behavior for unsupported or damaged formats.
4. **M4 — Storage stress and recovery.** Test full disks, large files, many entries, repeated create/rewrite/delete, corruption, and recovery across reboot and supported VM profiles.

**Exit gate:** documented data formats can be checked, backed up, restored, and upgraded without silently formatting or discarding user data.

## Stage 19 — Build a usable system environment

**Goal:** make TinyOS useful beyond shell demonstrations while keeping applications unprivileged by default.

1. **M1 — Stable application ABI.** Version and document process startup, system calls, error reporting, and file interfaces.
2. **M2 — Core user-space services.** Add a system startup process, process supervision, logging, configuration, and essential command-line tools.
3. **M3 — Application delivery.** Define a package or app bundle format, install/remove/upgrade behavior, dependency checks, and rollback. Verify downloaded or imported app integrity.
4. **M4 — Interactive VM session.** Improve the desktop or terminal experience for the chosen use case, including input, display resizing, and graceful shutdown; treat audio and advanced graphics as optional until qualified.

**Exit gate:** a user can boot the ISO, complete first-run setup, launch and remove supported applications, preserve data across reboots, and recover from a failed app update.

## Stage 20 — Security, accounts, and networking

**Goal:** replace demo-grade controls with a documented security model for the declared VM threat model.

1. **M1 — Threat model and least privilege.** Identify trusted components, attacker capabilities, sensitive assets, privilege transitions, and deliberate exclusions.
2. **M2 — Kernel and process defenses.** Enforce writable/executable separation, stack and heap protections where available, strict user-memory boundaries, capability or permission checks, and safe handling of untrusted files.
3. **M3 — Account and secret handling.** Use a cryptographically strong random source, reviewed password derivation parameters, secure reset procedures, and clear limits. Do not claim host-grade protection until independently reviewed.
4. **M4 — Network safety.** Define the supported protocols and services, bound all packet parsing, test malformed traffic, isolate applications' network access, and use a maintained TLS implementation before sending credentials over a network.

**Exit gate:** a published threat model maps each security claim to a test or review. Unsupported protections are called out plainly in the release notes.

## Stage 21 — Updates and release operations

**Goal:** ship VM releases that can be verified, installed, recovered, and maintained.

1. **M1 — Signed release artifacts.** Sign ISO and update metadata, publish checksums and build provenance, and document independent verification.
2. **M2 — Safe update and rollback.** Update the VM boot image without touching the host; preserve or migrate the separate data disk with backup and rollback paths.
3. **M3 — Support and vulnerability process.** Publish supported-version lifetime, security contact, issue triage, severity policy, and a way to distribute fixes.
4. **M4 — Release candidate operations.** Run clean-install, upgrade, rollback, recovery, VM matrix, and long-running stability checks on release candidates; publish known issues and recovery instructions.

**Exit gate:** a user can verify a release, install it in a new VM, upgrade an existing VM, and recover to a known-good release without risking the host or losing data silently.

## Stage 22 — Production qualification for the declared VM target

**Goal:** decide whether TinyOS is dependable enough for a narrowly defined production use case.

1. **M1 — Independent code and security review.** Review boot, memory management, syscalls, storage, network parsing, update path, and release pipeline; track findings to resolution or documented risk acceptance.
2. **M2 — Reliability qualification.** Complete sustained boot/use/reboot testing, filesystem power-loss testing, resource exhaustion testing, and all supported VM profiles with reproducible logs.
3. **M3 — User-facing acceptance.** Have people unfamiliar with the project install the ISO into a VM, follow first-run and recovery documentation, and complete the target workflows without developer assistance.
4. **M4 — Release decision.** Publish a supported-platform list, security and reliability notes, maintenance commitment, known limitations, and a go/no-go decision for the specific production use case.

**Exit gate:** only declare production readiness for the tested VM profiles and use cases after all critical issues are fixed, high-risk exceptions are disclosed, recovery is proven, and someone is committed to maintaining updates. This is not a claim that every possible defect has been eliminated.

## Release labels

- **Experimental:** features are changing; expect gaps and back up virtual disks.
- **Preview:** the declared VM profile and main user workflows have automated regression coverage; data migration and recovery are tested.
- **Release candidate:** intended behavior is frozen; only fixes are accepted while qualification runs.
- **Production for a named VM profile:** Stage 22 exit gate is met and a maintenance plan exists. The label must name the tested profile and limitations.

## Practical sequencing

Do not implement every stage at once. Complete Stage 13 first, then use its decisions to order the rest. Maintain a bootable ISO and a disposable data disk for every change. Keep feature work behind tests, and do not enable SMP, broader VM support, or production claims until their prerequisites and acceptance gates pass.
