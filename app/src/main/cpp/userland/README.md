# Userland gate and loader

Groundwork for the Userland engine, an engine that needs neither root nor a hypervisor: a guest program runs as an
ordinary process of the app, and every system call it makes is caught and answered in user space. Stages U0 (the gate)
and U1 (the loader) exist and pass on a Linux host. Neither has been confirmed on a phone beyond the U0 gate, and no
ROM can boot with it yet.

## How the gate works

- `vu_raw_syscall` is the only code that may enter the kernel. It lives alone in the ELF section `vgate`, so its
  address range is known at run time.
- `vu_gate_install` loads a seccomp filter that allows `rt_sigreturn`, thread creation and the `vgate` range, and traps
  everything else with `SECCOMP_RET_TRAP`. The kernel then raises SIGSYS at the call site.
- The SIGSYS handler reads the call number and arguments from the saved registers, asks the handler given to
  `vu_gate_install`, and either writes its answer into the result register or lets the call through the gate.
- The filter is process wide, inherited by threads and children, and cannot be removed.

## Rules the handler must keep

- SIGSYS is never blocked, or the next trapped call kills the process. `rt_sigprocmask` is therefore answered by
  editing the mask in the saved context, which the kernel restores on return, and SIGSYS is stripped from it.
- Only a `clone` with `CLONE_VM` and without `CLONE_VFORK` goes through the filter, which is a thread. Every other
  `clone`, and `vfork` on x86_64, is trapped and emulated as a plain fork, because a vfork child would share the
  handler stack. `clone3` answers ENOSYS so libc falls back to `clone`.
- A guest `sigaction` on SIGSYS is acknowledged and ignored.
- Never cache a process id across `fork`. A faked pid must be translated back to the real one in every call that takes a
  pid (`kill`, `tgkill`, `rt_sigqueueinfo`, `rt_tgsigqueueinfo` so far, wait and process group calls later), and a libc may
  use any of them for `raise`.
- Read guest memory with `vu_copy_from_guest` and `vu_copy_to_guest`, which return `-EFAULT` instead of crashing.
- A libc may answer `getpid` without a system call, so tests that need a trap use the raw call.
- A process started from the app inherits the signal mask of the Java thread that started it, and ART blocks SIGUSR1,
  SIGQUIT and SIGPIPE there. A guest must start with a clean mask or its handlers for those signals never run.
- Handler and loader code run while a guest has replaced the thread pointer, so they must not use thread local storage.
  `gate.c` and `loader.c` are built with `-fno-stack-protector`, call no libc function that touches `errno`, and enter
  the kernel only through `vu_raw_syscall`.

## The loader (stage U1)

The loader runs a program inside the gated process, in user space. A kernel `execve` is not an option, because the
filter would survive but the new image would not contain the `vgate` range or the SIGSYS handler.

- `vu_loader_start(path, argv, envp)` maps the program and its `PT_INTERP` interpreter, builds the System V initial
  stack (argc, argv, envp and the auxiliary vector) and jumps to the entry point. It only returns on failure.
- `vu_loader_syscall` goes first in the gate handler. It answers `execve` and `execveat`, `rseq` and
  `readlink` of `/proc/self/exe`, and sets `handled` when it did.
- An exec from a guest validates everything first, then commits: it resets caught signal handlers and the alternate
  signal stack, closes close-on-exec descriptors, unmaps the old image, maps the new one on a fresh 8 MiB stack and
  rewrites the saved registers so that sigreturn lands on the new entry point. Shebang scripts work up to depth 4.
- Static (`ET_EXEC`), static-pie and dynamic (`ET_DYN` with an interpreter) programs load. Segments are mapped from the
  file when the offset and address agree modulo the page size, and copied into anonymous memory otherwise. The copy
  path is also the fallback when the host refuses an executable file mapping, which SELinux may do on Android.
- `open_exec` in `vu_loader_config` lets the engine open guest paths itself (a virtual file system later). `NULL` opens
  host paths. `keep_fd_from` protects engine descriptors from the close-on-exec sweep.

Limits of U1:

- An exec from a process with more than one thread answers ENOSYS.
- `execveat` only works with `AT_FDCWD` and no `AT_EMPTY_PATH`.
- Anonymous mappings and the `brk` heap of the old image leak across an exec.
- A vfork parent is not suspended, since `vfork` runs as a fork.
- `rseq` is answered with ENOSYS once a guest has been loaded, so glibc and bionic fall back to not using it.
- On a 16 KB page host a segment that is not page aligned in the file always takes the copy path.
- Neither the file mapping path nor the copy path has run on a phone yet.

## Probes and runner

`probe_main.c` builds `libvine_uprobe.so`, an executable the app runs from its native library directory so that the
app's own seccomp policy applies. It prints `key=value` lines: capabilities, then 14 checks (emulated calls, a virtual
file, a pipe, `fork`, signal masks, threads, signals sent with a raw call and with `raise`, a 4 thread stress run, a
loaded guest and a guest that execs another) and `result=pass` or `result=fail`. The two loader checks use tiny
hand written guests embedded in the probe, so they run on a phone without any extra file. In the app, Developer
settings, engine self test, shows it as the row "Userland gate" and the device report carries the raw lines.

`urun_main.c` builds `libvine_urun.so`, `vine_urun PROGRAM [ARGS...]`, which installs the gate and loads one program. It
is the first piece of the later bionic guest stage and for now a development tool, used on the host.

Host tests: `sh app/src/main/cpp/tests/native/run_userland_tests.sh` (gcc, builds at -O2 and -O0, runs the probe also
with ART's blocked signal mask, then runs `tests/native/userland_guest.c` as static, static-pie and dynamic guests, a
shell pipeline and a shebang script through `vine_urun`, and cross compiles the arm64 build).
