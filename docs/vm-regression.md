# TinyOS QEMU regression checks

Stage 14 Milestone 1 adds a repeatable booted-VM baseline alongside the existing host-side `make test` and `make check` targets. The VM suite drives the TinyOS keyboard through QEMU's QMP monitor and checks the shell's serial output for explicit success results.

## Run the suite

From the Ubuntu project directory with the documented QEMU tools installed:

```sh
make -B vm-check
```

The target rebuilds the ISO, starts one QEMU `pc` machine with one `qemu32` CPU and the standard virtual devices, then reports each command as `PASS`. It covers:

- shell help and the active root identity on a new test filesystem;
- PCI, RTL8139, gateway ping, ACPI power, PC speaker, CPU topology, PS/2 mouse, framebuffer, and IDE disk reporting;
- heap, virtual-memory, ring-3, syscall, user-memory protection, ELF validation, and address-space demos;
- filesystem format reporting and bounds checks;
- installing and running the bundled `hello` and `filedemo` ELF apps;
- creating, reading, checking, and removing a temporary file, with clean `fsck` checks before and after cleanup.

The suite creates a fresh 16 MiB disk in a unique directory under the Ubuntu system's temporary folder (usually `/tmp`). The QMP socket and logs are also kept there because VirtualBox shared folders may not support Unix sockets. It never opens or modifies `disk/tinyos.img`, `disk/tinyos-recovery.img`, or another user's disk. On success, QEMU and the temporary image are removed. On failure, the serial log, QEMU launch log, and disposable disk are retained under the printed `/tmp/tinyos-vm-regression-*` path for diagnosis. The suite does not yet test reboot persistence, fault injection, compatibility/no-network variants, or migration; those belong to later Stage 14 milestones.

## Requirements and troubleshooting

- Run from the Ubuntu checkout, not from Windows PowerShell. The QMP keyboard driver uses a local Unix socket.
- `qemu-system-i386` must be available on `PATH`; set `QEMU=/path/to/qemu-system-i386` to select another executable.
- QEMU must support QMP keyboard events, the `pc` machine's PC-speaker audio device, user networking, and the `qemu32` CPU model.
- A boot timeout or failed output check prints QEMU's launch diagnostics and the last serial lines, then preserves the disposable test disk. Fix the reported failure before treating the baseline as passing.

The existing `make test` continues to run host ELF-parser and heap tests. `make check` runs those tests and rebuilds/verifies ISO contents; it does not require QEMU. CI integration is reserved for Stage 14 Milestone 4.
