# samurai (z/OS fork)

Fast, ninja-compatible build tool written in C23, rewritten for z/OS process economics (64-bit ASCII, native `spawn()`, direct command execution, cached `$PATH`, in-process trivial builtins, zero `fork()`, no `zoslib`).

## STANDARDS.md is mandatory

@/home/skurtz/src/samurai/STANDARDS.md is the authoritative engineering standard for this repository and applies to every C file.

- Read @/home/skurtz/src/samurai/STANDARDS.md in full before writing or modifying any C.
- Every change must comply with it. A standards violation is a blocking defect: fix it before calling work done.
- Compiler flags are mandatory: `-std=c23 -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wpedantic -Werror`.
- Run `make format-check`, `make tidy`, and `make check` before finishing.
- Keep `LICENSE` and all upstream copyright/attribution notices intact.

## z/OS documentation

For anything z/OS-specific (libc semantics, `spawn()`, `fd_map`, file tagging, `F_SETTAG`/`F_CONTROL_CVT`, `_BPXK_*`/`_BPX_SHAREAS`, CVT/CSD offsets, Open XL flags), search the IBM manuals in `~/docs/mainframe/txt` before writing code or stating a fact. When a manual and `cbt` disagree, `cbt` is the truth.

## Workflow

- Build & test (Linux): `make`, `make check`, `make asan`, `make tidy`, `make format`, `make format-check`
- Build & test (z/OS host `cbt`): `make OS=zos`, `make OS=zos check`, `zopen build`
- Makefiles must stay strictly POSIX (`:=`, `?=`, `ifeq`, `$(shell ...)`, and `%.o: %.c` are forbidden).
- Platform separation: z/OS-only code stays in `os-zos.c` behind `os.h`; Linux builds use `os-posix.c` and hold zero z/OS symbols.
