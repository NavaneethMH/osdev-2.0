# SMP readiness

TinyOS currently runs only on the bootstrap processor (BSP). Stage 11,
Milestone 3 adds read-only CPUID topology reporting and records the safety
gates that must be completed before application processors (APs) are started.
The `smpinfo` command does not enable the Local APIC or launch APs.

## Current boundary

- Boot enters one kernel instance from the GRUB Multiboot handoff; there is no
  AP startup trampoline or AP bootstrap protocol.
- Interrupt setup programs the legacy 8259 PIC. There is no Local APIC timer,
  inter-processor interrupt (IPI), or per-CPU interrupt routing.
- The scheduler and kernel services share global task, filesystem, account,
  network, heap, and display state. Those paths have no SMP locks.
- The GDT/TSS setup provides one kernel execution context; there is no per-CPU
  GDT/TSS, current-task pointer, or interrupt stack.
- CPUID leaf 1 reports the processor vendor, Local APIC capability bit,
  logical-processor count for the package when that field is nonzero, and the
  BSP APIC ID. Some virtual CPU profiles return zero for the count field; TinyOS
  reports the count as unavailable in that case. The running BSP means at least
  one CPU is online. Reported package topology does not mean those processors
  are online.

## Required design gates

1. Define lock and interrupt-state rules for shared kernel data. Locks used by
   interrupt handlers must not deadlock when an interrupt interrupts a lock
   holder on the same CPU.
2. Add Local APIC initialization, APIC-ID discovery, interrupt destination
   routing, and bounded IPI delivery. Keep the legacy PIC masked or route it
   through a deliberate compatibility policy.
3. Allocate and initialize per-CPU state, GDT/TSS, interrupt stacks, scheduler
   state, and an idle task for every processor.
4. Add an AP startup trampoline and bounded rendezvous so failed AP startup
   leaves the BSP usable and reports which AP failed.
5. Protect allocators, filesystem transactions, account state, device drivers,
   and serial/display output before allowing multiple CPUs to use them.
6. Validate on one-CPU and multi-CPU QEMU profiles, including repeated boot,
   timer/keyboard interrupts, task scheduling, filesystem checks, and orderly
   shutdown/reboot. Only then should the kernel report APs as online.

Until these gates are implemented and tested, use a single-CPU VM profile.
