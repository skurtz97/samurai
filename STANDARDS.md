# z/OS C Programming Standards (samurai)

This document defines the engineering standards, language dialect, type conventions, memory safety rules, z/OS system interface patterns, and build-system rules for this z/OS fork of samurai. It is adapted from the shared z/OS C23 engineering standard and serves as an authoritative specification for automated agents and human developers.

## 1. Toolchain and Language Standard

### 1.1 Language Level
* Standard: Pure C23 (`-std=c23`).
* Compilers:
  * Linux (cross-development and sanitizers): Clang with `-std=c23`.
  * z/OS (native compilation): IBM Open XL C/C++ 2.2+ (`ibm-clang`) with `-std=c23`.
  * Forbidden: Classic IBM XL C/C++ (`xlc`). The legacy compiler does not support modern C standards and must not be targeted.
* Standard C23 Features:
  * Keywords and constants: `nullptr` (never `NULL`), `bool`, `true`, `false`, `static_assert` (1-argument or 2-argument), `alignas`, `alignof`. Note: z/OS Language Environment's `/usr/include/stddef.h` precedes Clang's `<stddef.h>` and omits `nullptr_t`; write `typeof(nullptr)` if the null-pointer type is ever needed.
  * Empty brace initialization (`= {}`): Use `= {}` as the default zero-initializer for locals, structs, arrays, and compound literals (`my_struct s = {};`, `char buf[256] = {};`) in preference to `{0}` and `memset(&s, 0, sizeof s)`.
  * Typed constants (`constexpr`): Prefer `static constexpr` for scalar compile-time constants, buffer limits, and capacities instead of `#define` numeric macros or anonymous-enum constant hacks. String literals cannot be initialized as `static constexpr char[]` due to an open Open XL 2.2 compiler bug regarding negative character representation; string constants must remain `static const char[]`. Constants evaluated by preprocessor `#if` directives must remain `#define` macros.
  * Typed enumerations: Every `enum` -- named or anonymous -- must declare an explicit fixed underlying type (`enum : unsigned { ... };`, `enum : int64_t { ... };`) so struct sizes and signedness are explicit and ABI-stable.
  * Binary literals and digit separators: Use `0b...` binary literals and `'` digit separators where they clarify bitmasks, flag bytes, and large capacities.
  * Preprocessor directives and variadic macros: Prefer `#elifdef` and `#elifndef` over `#elif defined(...)` / `#elif !defined(...)`; use `__has_include(<hdr.h>)` for optional header detection; and use C23 `__VA_OPT__` for variadic macro comma elision.
  * `auto` type inference (strictly restricted): Forbid `auto` for ordinary local variables, arithmetic, sizes, offsets, and pointers. Permit `auto` only inside type-generic macros for once-evaluated temporaries.
  * Function prototypes (`(void)`): Explicit `(void)` remains mandatory in parameterless declarations and definitions to satisfy `-Wstrict-prototypes`.
  * Qualifier-preserving string searches: Assign `strchr`, `strrchr`, `memchr`, `strstr`, and `strpbrk` on `const` inputs to `const`-qualified pointers; never strip `const` through search calls.
  * Checked integer arithmetic (`<stdckdint.h>`): Use standard C23 `ckd_add(&res, a, b)`, `ckd_sub(&res, a, b)`, and `ckd_mul(&res, a, b)` (returning `true` on overflow) for capacity and length calculations. Include `<stdckdint.h>` on Linux (`#if !defined(__MVS__) && __has_include(<stdckdint.h>)`) and fall back to `__builtin_add_overflow` / `__builtin_sub_overflow` / `__builtin_mul_overflow` on z/OS (`__MVS__`).
  * Attributes (use lightly, only where load-bearing): `[[noreturn]]` on non-returning error/exit functions, `[[nodiscard]]` on fallible public APIs where appropriate, `[[fallthrough]]` on intentional switch fallthroughs, and `[[maybe_unused]]` only for conditional-compilation parameters.
  * C23 features unsupported on z/OS Open XL C/C++ 2.2 + z/OS LE (do not use directly):
    * `<stdbit.h>` and `__builtin_stdc_*`.
    * `unreachable()` in `<stddef.h>` (use `__builtin_unreachable()`).
    * `memset_explicit()` in `<string.h>`.
    * Storage-class specifiers on compound literals `(static const T){...}`.
    * `%wN`/`%wfN`/`%b`/`%B` printf length/conversion specifiers.
    * Nameless variadic `void f(...)` and 1-argument `va_start(ap)` (z/OS LE `<stdarg.h>` requires 2-argument `va_start(ap, last_named)`).
    * Unparenthesized compound literals containing commas inside `assert(...)`.
    * `char8_t`, `<threads.h>`, `[[unsequenced]]` / `[[reproducible]]`.

### 1.2 Compiler Flags and Warnings
Warnings are treated as fatal defects. Code must compile warning-free under both Clang on Linux and `ibm-clang` on z/OS.

Required compiler warning flags:
```text
-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wpedantic -Werror
```

Optimised code is compiled with `-O3`, never `-O2`. Sanitizer builds (`-O1`) and debug builds (`-O0`) stay low so their reports name the frames and lines of the source.

Required platform and feature macros on z/OS:
```text
-D_XOPEN_SOURCE=600 -D_POSIX_C_SOURCE=200809L -D_ALL_SOURCE -D_EXT -D_OPEN_SYS_FILE_EXT=1 -D_OPEN_SYS_EXT=1
```
Note: z/OS exposes SUSv4 and POSIX 2008 symbols through `-D_POSIX_C_SOURCE=200809L`; setting `_XOPEN_SOURCE=700` is rejected by z/OS system headers.

### 1.3 Addressing Mode Architecture
* Programs are built 64-bit (`-m64`) XPLINK ASCII (`-fzos-le-char-mode=ascii`).
* For optimal per-process startup on z/OS, ensure `CEE.SCEERUN2` (including `CELQLIB`) is placed in dynamic LPA (`SETPROG LPA,ADD...`).

### 1.4 Target Platform and Verification
* z/OS is the target platform. Its process-creation (`spawn()`), file-tagging, and CVT/CSD CPU-count behavior is verified on z/OS.
* The Linux build is a co-development aid: it keeps the sources warning-free for both compilers and lets the sanitizers (ASan/UBSan) run between z/OS runs.
* The memory check of record on z/OS is Language Environment's (`RPTOPTS(ON) HEAPCHK(ON)`).
* Platform-specific code lives in `os-zos.c` (z/OS) and `os-posix.c` (Linux/POSIX), behind the narrow `os.h` interface.

## 2. Type Definitions and Naming Conventions

* Upstream samurai types (`struct node`, `struct edge`, `struct string`, etc.) are preserved to minimize diff against upstream and keep the codebase familiar; new types and modules use `snake_case` identifiers and `UPPER_CASE` for macros and enum constants.
* All new and modified functions, types, and files adhere to `.clang-tidy` naming rules (`lower_case` for functions/variables/types/members, `UPPER_CASE` for macros and enum constants).

## 3. Formatting, Linting, and Documentation

### 3.1 Clang-Format Specification
Formatting is strictly enforced via `.clang-format` based on LLVM style, and verified with `make format-check` (`clang-format --dry-run --Werror`):
* Indentation: 4 spaces (no tabs).
* Column limit: 80 characters.
* Braces: Attached (`BreakBeforeBraces: Attach`).
* Single-line statements: `AllowShortFunctionsOnASingleLine: None`, `AllowShortIfStatementsOnASingleLine: Never`.
* Switch statements: `IndentCaseLabels: false`.
* Includes: `SortIncludes: false` (order of z/OS system headers is semantically significant).

### 3.2 Clang-Tidy Policy
* `.clang-tidy` is an absolute project gate. Run `make tidy` before committing.
* Clean ratchet rule: A patch or pull request must introduce zero new clang-tidy findings.
* Suppressions: A false positive must be suppressed locally with `// NOLINT(check-name): reason`.

### 3.3 Documentation Standards
* Every new or modified file begins with a brief header comment describing its responsibility and platform assumptions.
* Focus comments on *why* (MVS control-block offsets, z/OS tagging invariants, process-economics tradeoffs), not what the C syntax already shows.

## 4. Memory Safety and Allocation Model

### 4.1 Zero Undefined Behavior Policy
* Absolute prohibition of uninitialized reads, signed integer overflows, and out-of-bounds array access.
* Banned functions: `strcpy`, `strcat`, `sprintf`, `vsprintf`, `gets`. Use bounded string builders, `snprintf`, or explicit length-tracked memory copies.
* Integer conversions: Avoid casting pointers to integers or integers to pointers unless interfacing with low-level MVS control blocks (e.g., PSA/CVT/CSD offset reads).
* Variable-Length Arrays (VLAs): Stack VLAs (`char buf[n];`) are strictly forbidden.

## 5. z/OS Platform and Character Set Rules

### 5.1 Character-Set Safety
* Projects build in 64-bit ASCII mode (`-fzos-le-char-mode=ascii`, CCSID 819 / ISO8859-1).
* Never assume contiguous alphabet values; use `<ctype.h>` with `(unsigned char)` casts.
* Always write character literals (`'a'`, `'\n'`), never raw ASCII hex codes.

### 5.2 File Tagging and Automatic Conversion
* On z/OS UNIX, source code and text files are tagged ISO8859-1 (`chtag -t -c ISO8859-1`).
* Files `samu` creates for text (`.ninja_log`, `rspfile`) are tagged ISO8859-1 (CCSID 819) with `ft_txtflag = 1` and `SETCVTON` enabled.
* Files `samu` creates for binary data (`.ninja_deps`) are opened in binary mode (`"r+b"` / `"wb"`) and tagged binary (`ft_ccsid = 65535`, `ft_txtflag = 0`, `SETCVTOFF`) so `_BPXK_AUTOCVT=ON` never corrupts binary records.
* Never retag or reconvert inherited `stdin`, `stdout`, or `stderr` descriptors or terminals.
* Child output pipes created by `samu` are tagged according to the writer's character set (IBM-1047 for `/bin/`, `/usr/bin/`, `/usr/sbin/` utilities; ISO8859-1 otherwise) with `SETCVTON` (`pccsid=0, fccsid=0`) enabled on both ends before the child writes.
* `samu` does not link `zoslib` (`ZOPEN_DONT_ADD_ZOSLIB_DEP="1"`).

### 5.3 System Data Areas and Control Blocks
* Read MVS control blocks (PSA, CVT, CSD) using explicit `memcpy` into fixed-width integers. Never cast raw memory addresses directly to structs.
* Multi-byte integers in MVS data areas are big-endian.

## 6. Process Economics on z/OS

* Never `fork()` on z/OS: `fork()` copies the entire build graph's address space (~0.4 ms/MB). Always use native z/OS `spawn()` with `fd_map`, which honors `_BPX_SHAREAS` and copies nothing.
* Never spawn `/bin/sh -c` for simple commands: parse simple command lines (including `: &&` / `true &&` prefixes, `VAR=val` env overrides, and shell quoting) and `spawn()` the executable directly using a cached `$PATH` lookup table.
* Execute trivial Ninja commands (`:`, `true`, `rm -f`, `mkdir -p`, `touch`) in-process with zero process creation.
* Account for `direct`, `shell`, `builtin`, and `path_cache` counts behind `SAMU_PROCSTAT=1`.

## 7. Build System (Makefiles)

### 7.1 POSIX Makefile Compliance
Makefiles must conform strictly to standard POSIX make specifications and execute correctly under both z/OS native `/bin/make` and GNU `make`:
* Forbidden: `:=`, `?=`, `ifeq`, `endif`, `$(shell ...)`, and pattern rules (`%.o: %.c`).
* Use standard `.c.o:` inference rules.
* Standard targets: `all`, `check`, `format`, `format-check`, `tidy`, `clean`, `install`.
* `clean` removes generated artifacts by pattern rather than brittle enumerated lists.
