# Vine Translate

A portable user-mode instruction translator that lets a 64-bit host run 32-bit
guest programs (and later other ISAs) without a kernel feature. Guest memory is
the host address space (32-bit guests are mapped below 4 GiB), system calls are
translated by name, and faults in guest memory become guest signals.

| Folder | What it holds |
|---|---|
| `core/` | Process and threads, guest memory, system call translation, ELF loader, thunks (guest calls into host code), fault catching, CPU backend registry |
| `a32/` | ARM backend: ARM state interpreter (all integer instructions of ARMv7-A, media and saturating ops, exclusives, kernel helper page, CP15 thread register) |
| `runner/` | `vinex`, runs one guest program: `vinex [--coverage] [--stats] [--trace] [--no-env] program [args...]` |

## Status

* ARM state integer code runs. Thumb, VFP and NEON are not done yet, a program
  that needs them stops with SIGILL and `vinex --coverage` lists the encodings
  that were missing.
* Signal delivery to guest handlers and `rt_sigreturn` for ARM are not done.
* Speed of the plain interpreter is about 150 to 170 million guest
  instructions per second on one core of the build machine (`vinex --stats`).
  A decode cache and a JIT come after correctness.

## Tests

`sh app/src/main/cpp/tests/xlate/run_tests.sh` needs g++, gcc, clang and lld,
and runs everything under ASan and UBSan with `-Werror`:

* `unit/` checks the core and the ARM backend (calls from the host into guest
  code, thunks with 64-bit arguments, faults, exit codes, self-modifying code).
* `corpus/` has freestanding C programs (SHA-256, MD5, CRC32, sorting, 64-bit
  math, bit tricks, atomics, recursion, varargs) that are built for ARM with
  several optimisation levels and CPU models, run through `vinex`, and compared
  byte for byte with the same program built for the host.
* `diff/` runs random single instructions through the interpreter and through
  Unicorn and compares every register, flag and memory byte. It runs when
  `pip install unicorn` has been done.
