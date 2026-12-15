# Host-side tests

Stage 14 Milestone 2 is adding fast host checks for code that can run without a booted VM.

## Current checks

From the project root:

```sh
make test
```

This runs the ELF32 validator and heap allocator checks in normal and debug configurations. In addition to named boundary cases, the ELF test submits 20,000 deterministic random and valid-image mutation inputs, then checks the invariants of every accepted parse. The heap test performs 5,000 deterministic allocate/free operations, checking allocation accounting, data boundaries, and final coalescing in both configurations.

Run the same suite with compiler sanitizers when the host compiler supports them:

```sh
make sanitize-test
```

The target builds the ELF, heap, and debug-heap host tests with AddressSanitizer and UndefinedBehaviorSanitizer. Override `HOST_CC` or `SANITIZER_FLAGS` if the host toolchain uses different option names.

## Coverage still to add

Filesystem metadata validation and the remaining parsers for disk and user input are still part of M2. They currently live in kernel code, so add a host test seam or move a pure validation routine into a small shared module before claiming coverage. The booted disk tests remain in `make -B vm-check`; M3 will add persistence and fault scenarios.
