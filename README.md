# samurai (z/OS C23 fork)

samurai is a ninja-compatible build tool with a focus on simplicity, speed,
and portability. This fork is ported to z/OS, upgraded to strict C23, and
rewritten for z/OS process economics (64-bit ASCII, native `spawn()`, direct
command execution, cached `$PATH`, in-process trivial builtins, zero `fork()`,
and no `zoslib` dependency).

## What needed to be ported for z/OS

Upstream samurai targets POSIX.1-2008 Linux/BSD systems and hits several
platform gaps on z/OS UNIX:

- **No `posix_spawn()`**: z/OS libc does not provide `posix_spawn()`. Without a
  z/OS backend, upstream samurai falls back to `NO_POSIX_SPAWN` (`fork()` +
  `execvp()`), which copies the entire build graph's address space (~0.4 ms/MB)
  on every build edge. Replaced with native z/OS `spawn()` (`<spawn.h>`) in
  `os-zos.c`.
- **No `st_mtim` in `struct stat`**: z/OS `struct stat` exposes 1-second
  `st_mtime` rather than `st_mtim.tv_nsec`. `os-zos.c` scales `st_mtime` to
  nanoseconds to match Ninja's internal mtime unit (`clock_gettime(CLOCK_MONOTONIC)`
  is natively available on z/OS 3.1/3.2 and used directly).
- **No `_SC_NPROCESSORS_ONLN`**: `sysconf(_SC_NPROCESSORS_ONLN)` is not
  available on z/OS, causing upstream `osnproc()` to default to 1 CPU (`-j 2`).
  `os-zos.c` reads the online CP count directly from MVS control blocks in
  problem state with zero syscalls (`PSA+0x10 -> CVT+0x294 -> CSD+0x0A`,
  `CSDCPUOL`).
- **No `strsignal()`**: z/OS libc omits `strsignal()`. Added `osstrsignal()`
  behind `os.h`.
- **Dual-encoding (ASCII / EBCDIC) and file tagging**:
  - Built 64-bit ASCII (`-m64 -fzos-le-char-mode=ascii`) with automatic
    conversion enabled at startup (`__ae_autoconvert_state(_CVTSTATE_ON)`).
  - `.ninja_deps` is a binary file; opened in binary mode (`"r+b"`/`"wb"`) and
    explicitly tagged binary (`ft_ccsid = 65535`, `SETCVTOFF`) so
    `_BPXK_AUTOCVT=ON` never corrupts binary records.
  - `.ninja_log` and `rspfile` outputs are tagged `ISO8859-1` text; `build.ninja`
    and `.d` depfile reads configure conversion from the file tag.
  - Child output pipes are tagged before either end is used (`IBM-1047` for
    `/bin/`, `/usr/bin/`, `/usr/sbin/` writers; `ISO8859-1` otherwise) with
    `SETCVTON` (`pccsid=0, fccsid=0`) on both ends, so both EBCDIC IBM tools
    and ASCII zopen tools produce readable output. Inherited `stdin`, `stdout`,
    `stderr`, and terminals are never retagged or reconverted.
  - Added `.gitattributes` (`zos-working-tree-encoding=ISO8859-1`) so `git clone`
    on z/OS checks out and tags all text files automatically.
- **POSIX `Makefile` and `-lrt`**: Removed GNU `?=` assignments (rejected by
  IBM `/bin/make`) and dropped `-lrt` (not present on z/OS).

## What was rewritten for z/OS process economics

Even after replacing `fork()` with `spawn()`, upstream samurai invokes
`/bin/sh -c <command>` for every single build edge. On z/OS, each `/bin/sh -c`
invocation adds an extra EBCDIC process/enclave, shell parsing, and repeated
`$PATH` `stat()` calls:

- **Native `spawn()` with `fd_map` (`os-zos.c`)**: Zero `fork()` calls; reuses
  a single cached `/dev/null` descriptor across all jobs and passes `fd_map`
  directly to `spawn()`, honoring `_BPX_SHAREAS`, `_BPX_SPAWN_SCRIPT`, and
  `STEPLIB`.
- **Direct command execution (`exec.c`)**: Parses simple commands (single,
  double, and backslash quoting, leading `VAR=val` environment overrides, and
  CMake/Meson's `: && cmd` / `true && cmd` prefixes) and spawns executables
  directly via a cached `$PATH` hash table, bypassing `/bin/sh -c`. Any shell
  metacharacter (`|`, `&`, `;`, `<`, `>`, `$`, `` ` ``, globs, subshells, etc.)
  or shell keyword/builtin falls back cleanly to `/bin/sh -c`.
- **In-process trivial builtins (`exec.c`, `build.c`)**: Executes `:`, `true`,
  `rm -f`, `mkdir -p`, and `touch` synchronously in-process with zero process
  creation. Unsupported flags (such as `rm -rf` or `mkdir -m`) are downgraded
  to external execution.
- **Process accounting**: Set `SAMU_PROCSTAT=1` to print `direct`, `shell`,
  `builtin`, and `path_cache` counts on `stderr` at exit.

Measured on z/OS 3.1/3.2 (IBM z16, 100 edges, `-j 1`):

| Mode | Wall time | `SAMU_PROCSTAT=1` |
| --- | --- | --- |
| Traditional `/bin/sh -c` | 0.33 s | `direct=0 shell=100 builtin=0` |
| Direct `spawn()` (no `/bin/sh`) | 0.12 s | `direct=100 shell=0 builtin=0` |
| In-process builtins (`touch`) | 0.00 s | `direct=0 shell=0 builtin=100` |

## What was modernized and added

- **Strict C23 (`-std=c23`)**: Upgraded all sources from C99 to C23 (`nullptr`,
  `= {}`, typed enums, `static constexpr`, `[[noreturn]]`, `[[nodiscard]]`,
  `[[fallthrough]]`, checked integer arithmetic via `<stdckdint.h>` /
  `__builtin_*_overflow`), compiling warning-free under
  `-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wpedantic -Werror`
  on both Clang (Linux) and IBM Open XL C/C++ 2.2+ (`ibm-clang` on z/OS).
- **Engineering standards & static analysis**: Added `STANDARDS.md`, `AGENTS.md`,
  `.clang-format`, and `.clang-tidy` (0 warnings on `make tidy` and
  `make format-check`).
- **In-tree zopen port**: Added `buildenv` (`ZOPEN_COMP="CLANG"`,
  `ZOPEN_DONT_ADD_ZOSLIB_DEP="1"`, `ZOPEN_DEV_TYPE="LOCAL"`).
- **Test suite**: Added `tests/run.sh` (16 tests on Linux + ASan/UBSan, 19
  tests on z/OS including binary `.ninja_deps` tagging, ISO8859-1 `.ninja_log`
  tagging, EBCDIC pipe conversion, and `_BPX_SHAREAS=YES`).

## Building

- **z/OS (IBM Open XL C/C++ 2.2+)**:
  - `make zos` / `make zos-check`
  - or `zopen build` (using the in-tree `buildenv`)
- **Linux (Clang C23 co-development)**:
  - `make`, `make check`, `make asan`, `make tidy`, `make format-check`

## Status

samurai implements the ninja build language through version 1.9.0 except for
MSVC dependency handling (`deps = msvc`). It uses the same format for
`.ninja_log` (version 7, rapidhashv1) and `.ninja_deps` (version 4) as ninja.

## Differences from ninja

samurai tries to match ninja behavior as much as possible, with a few
intentional differences inherited from upstream:

- samurai uses the [variable lookup order] documented in the ninja manual,
  while ninja has a quirk ([ninja-build/ninja#1516]) that if the build
  edge has no variable bindings, the variable is looked up in file scope
  *before* the rule-level variables.
- samurai schedules jobs using a stack, so the last scheduled job is
  the first to execute, while ninja schedules jobs based on the pointer
  value of the edge structure (`std::set<Edge*>`).
- samurai does not post-process job output (escape sequences are preserved).
- samurai follows the [POSIX Utility Syntax Guidelines] (options precede
  operands).

## License

Ported to C23 and rewritten for z/OS by Sean Kurtz (2026). This fork retains
the original samurai `LICENSE` (ISC, Apache 2.0, and MIT notices) verbatim.
See `LICENSE` for full details.

[ninja-build/ninja#1516]: https://github.com/ninja-build/ninja/issues/1516
[variable lookup order]: https://ninja-build.org/manual.html#ref_scope
[POSIX Utility Syntax Guidelines]: https://pubs.opengroup.org/onlinepubs/9699919799/basedefs/V1_chap12.html#tag_12_02
