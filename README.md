# samurai (z/OS C23 fork)

samurai is a ninja-compatible build tool with a focus on simplicity, speed,
and portability. This fork is upgraded to strict C23 and rewritten for z/OS
process economics (64-bit ASCII, native `spawn()`, direct command execution,
cached `$PATH`, in-process trivial builtins, zero `fork()`, no `zoslib`).

## z/OS process economics

On z/OS, `fork()` copies the parent's address space (~0.4 ms/MB) and spawning
`/bin/sh -c` for every build edge adds an extra EBCDIC process/enclave plus
repeated `$PATH` `stat()` calls. This fork addresses those costs directly:

- **Native z/OS `spawn()` (`os-zos.c`)**: Zero `fork()` calls; passes `fd_map`
  directly using a single cached `/dev/null` descriptor and honors
  `_BPX_SHAREAS`, `_BPX_SPAWN_SCRIPT`, and `STEPLIB`.
- **Direct command execution (`exec.c`)**: Parses simple commands (including
  quoting, leading `VAR=val` environment overrides, and CMake/Meson's
  `: && cmd` / `true && cmd` prefixes) and spawns executables directly via a
  cached `$PATH` hash table, bypassing `/bin/sh -c`. Falls back to `/bin/sh -c`
  for pipelines, redirections, globs, expansions, and shell keywords.
- **In-process trivial builtins**: Executes `:`, `true`, `rm -f`, `mkdir -p`,
  and `touch` in-process with zero process creation.
- **Process accounting**: Set `SAMU_PROCSTAT=1` to print `direct`, `shell`,
  `builtin`, and `path_cache` counts on `stderr` at exit.
- **z/OS runtime layer**: Zero-syscall online CPU count via MVS control blocks
  (`PSA -> CVT -> CSD -> CSDCPUOL`), writer-aware child output pipe tagging
  (IBM-1047 for `/bin/` utilities, ISO8859-1 for ASCII tools), ISO8859-1 text
  tagging for `.ninja_log` / `rspfile`, and binary tagging for `.ninja_deps`.
- **zopen port**: Includes an in-tree `buildenv` (`ZOPEN_COMP="CLANG"`,
  `ZOPEN_DONT_ADD_ZOSLIB_DEP="1"`) and strictly POSIX `Makefile`.

Measured on z/OS 3.1/3.2 (IBM z16, 100 edges, `-j 1`):

| Mode | Wall time | `SAMU_PROCSTAT=1` |
| --- | --- | --- |
| Traditional `/bin/sh -c` | 0.33 s | `direct=0 shell=100 builtin=0` |
| Direct `spawn()` (no `/bin/sh`) | 0.12 s | `direct=100 shell=0 builtin=0` |
| In-process builtins (`touch`) | 0.00 s | `direct=0 shell=0 builtin=100` |

## Building

- Linux (Clang C23): `make`, `make check`, `make asan`, `make tidy`, `make format-check`
- z/OS (IBM Open XL C/C++ 2.2+): `make zos`, `make zos-check`, or `zopen build`

## License

Ported to C23 and rewritten for z/OS by Sean Kurtz (2026). This fork retains
the original samurai `LICENSE` (ISC, Apache 2.0, and MIT notices) verbatim.
See `LICENSE` for full details.

## Status

samurai implements the ninja build language through version 1.9.0 except
for MSVC dependency handling (`deps = msvc`). It uses the same format
for `.ninja_log` and `.ninja_deps` as ninja, currently version 5 and 4
respectively.

It is feature-complete and supports most of the same options as ninja.

## Requirements

samurai requires various POSIX.1-2008 interfaces.

Scheduling jobs based on load average requires the non-standard
`getloadavg` function. This feature can be enabled by defining
`HAVE_GETLOADAVG` in your `CFLAGS`, along with any other necessary
definitions for your platform.

Spawning subprocesses is done using `posix_spawn`. If this interface
isn't available on your operating system, define `NO_POSIX_SPAWN`
in your `CFLAGS` to use `fork` and `exec` instead.

samurai uses `clock_gettime`, which requires `-l rt` when linking
on some operating systems to ensure that this interface is made
available. While it is a POSIX requirement to support this flag
(even if it's a no-op), some operating systems don't. If you get
an error about a missing `rt` library, you can build without it
by clearing `LDLIBS`.

## Building

samurai can be built with `make`. `CFLAGS` and `LDLIBS` can be set
in the environment, or straight on the command-line.

## Differences from ninja

samurai tries to match ninja behavior as much as possible, but there
are several cases where it is slightly different:

- samurai uses the [variable lookup order] documented in the ninja manual,
  while ninja has a quirk ([ninja-build/ninja#1516]) that if the build
  edge has no variable bindings, the variable is looked up in file scope
  *before* the rule-level variables.
- samurai schedules jobs using a stack, so the last scheduled job is
  the first to execute, while ninja schedules jobs based on the pointer
  value of the edge structure (they are stored in a `std::set<Edge*>`),
  so the first to execute depends on the address returned by `malloc`.
  This may result in build failures due to insufficiently specified
  dependencies in the project's build system.
- samurai does not post-process the job output in any way, so if it
  includes escape sequences they will be preserved, while ninja strips
  escape sequences if standard output is not a terminal. Some build
  systems, like meson, force color output from gcc by default using
  `-fdiagnostics-color=always`, so if you plan to save the output to a
  log, you should pass `-Db_colorout=auto` to meson.
- samurai follows the [POSIX Utility Syntax Guidelines], in particular
  guideline 9, so it requires that any command-line options precede
  the operands. It does not do GNU-style argument permutation.

[ninja-build/ninja#1516]: https://github.com/ninja-build/ninja/issues/1516
[variable lookup order]: https://ninja-build.org/manual.html#ref_scope
[POSIX Utility Syntax Guidelines]: https://pubs.opengroup.org/onlinepubs/9699919799/basedefs/V1_chap12.html#tag_12_02
