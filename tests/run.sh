#!/bin/sh
# Copyright (c) 2026 Sean Kurtz
# Test suite for samurai (z/OS C23 process-economics fork).
# Runs on both Linux and z/OS (under /bin/sh or zash).
set -u

SAMU_BIN="${SAMU:-./samu}"
case "$SAMU_BIN" in
    /*) ;;
    *) SAMU_BIN="$(pwd)/$SAMU_BIN" ;;
esac

ROOT="$(pwd)/tests/out"
rm -rf "$ROOT"
mkdir -p "$ROOT"

passed=0
skipped=0
failed=0
IS_ZOS=0
if [ "$(uname -s)" = "OS/390" ]; then
    IS_ZOS=1
    _BPXK_AUTOCVT=ON
    _TAG_REDIR_OUT=txt
    _TAG_REDIR_ERR=txt
    export _BPXK_AUTOCVT _TAG_REDIR_OUT _TAG_REDIR_ERR
fi

pass() {
    passed=$((passed + 1))
    printf 'PASS: %s\n' "$1"
}

skip() {
    skipped=$((skipped + 1))
    printf 'SKIP: %s (%s)\n' "$1" "$2"
}

fail() {
    failed=$((failed + 1))
    printf 'FAIL: %s (%s)\n' "$1" "$2"
}

mkcase() {
    d="$ROOT/$1"
    rm -rf "$d"
    mkdir -p "$d"
    printf '%s' "$d"
}

# 1. --version
out="$("$SAMU_BIN" --version 2>&1)"
if [ "$out" = "1.9.0" ]; then
    pass "version"
else
    fail "version" "got '$out'"
fi

# 2. Basic build and incremental no-op
d="$(mkcase basic)"
cat > "$d/build.ninja" <<'EOF'
rule cp_rule
  command = cp $in $out

build out.txt: cp_rule in.txt
EOF
printf 'hello world\n' > "$d/in.txt"
if "$SAMU_BIN" -C "$d" > "$d/run1.log" 2>&1 &&
   [ -f "$d/out.txt" ] &&
   [ "$(cat "$d/out.txt")" = "hello world" ]; then
    pass "basic_build"
else
    fail "basic_build" "$(cat "$d/run1.log")"
fi

out2="$("$SAMU_BIN" -C "$d" 2>&1)"
case "$out2" in
    *"nothing to do"*) pass "incremental_noop" ;;
    *) fail "incremental_noop" "got '$out2'" ;;
esac

# 3. Direct execution (no /bin/sh) + PATH cache hits
d="$(mkcase direct_exec)"
cat > "$d/build.ninja" <<'EOF'
rule cp_rule
  command = cp $in $out

build a.out: cp_rule src.txt
build b.out: cp_rule src.txt
build c.out: cp_rule src.txt
EOF
printf 'data\n' > "$d/src.txt"
stat_out="$(SAMU_PROCSTAT=1 "$SAMU_BIN" -C "$d" -j 1 2>&1)"
case "$stat_out" in
    *"procstat: direct=3 shell=0 builtin=0 path_cache=2/3"*)
        pass "direct_exec_and_path_cache" ;;
    *)
        fail "direct_exec_and_path_cache" "got: $stat_out" ;;
esac

# 4. CMake/Meson `: && ` and `true && ` prefix stripping
d="$(mkcase noop_prefix)"
cat > "$d/build.ninja" <<'EOF'
rule r1
  command = : && cp $in $out

rule r2
  command = true && cp $in $out

build a.out: r1 src.txt
build b.out: r2 src.txt
EOF
printf 'prefix\n' > "$d/src.txt"
stat_out="$(SAMU_PROCSTAT=1 "$SAMU_BIN" -C "$d" -j 1 2>&1)"
case "$stat_out" in
    *"procstat: direct=2 shell=0 builtin=0"*)
        pass "noop_prefix_direct" ;;
    *)
        fail "noop_prefix_direct" "got: $stat_out" ;;
esac

# 5. VAR=val environment override via direct exec
d="$(mkcase env_override)"
cat > "$d/build.ninja" <<'EOF'
rule check_env
  command = MY_TEST_VAR=zos_fast env

build out: check_env
EOF
stat_out="$(SAMU_PROCSTAT=1 "$SAMU_BIN" -C "$d" -j 1 2>&1)"
case "$stat_out" in
    *"MY_TEST_VAR=zos_fast"*"procstat: direct=1 shell=0 builtin=0"*)
        pass "env_override_direct" ;;
    *)
        fail "env_override_direct" "got: $stat_out" ;;
esac

# 6. Quoting in direct exec (single, double, backslash)
d="$(mkcase quoting)"
cat > "$d/build.ninja" <<'EOF'
rule cp_q
  command = cp 'in file.txt' "out file.txt"

build out$ file.txt: cp_q in$ file.txt
EOF
printf 'quoted ok\n' > "$d/in file.txt"
stat_out="$(SAMU_PROCSTAT=1 "$SAMU_BIN" -C "$d" -j 1 2>&1)"
if [ -f "$d/out file.txt" ] && [ "$(cat "$d/out file.txt")" = "quoted ok" ]; then
    case "$stat_out" in
        *"procstat: direct=1 shell=0 builtin=0"*) pass "quoting_direct" ;;
        *) fail "quoting_direct" "unexpected procstat: $stat_out" ;;
    esac
else
    fail "quoting_direct" "output missing or wrong: $stat_out"
fi

# 7. Shell fallback for pipelines / redirections / subshells
d="$(mkcase shell_fallback)"
cat > "$d/build.ninja" <<'EOF'
rule sh_rule
  command = echo hello | tr a-z A-Z > $out

build upper.txt: sh_rule
EOF
stat_out="$(SAMU_PROCSTAT=1 "$SAMU_BIN" -C "$d" -j 1 2>&1)"
if [ -f "$d/upper.txt" ] && [ "$(cat "$d/upper.txt")" = "HELLO" ]; then
    case "$stat_out" in
        *"procstat: direct=0 shell=1 builtin=0"*) pass "shell_fallback" ;;
        *) fail "shell_fallback" "unexpected procstat: $stat_out" ;;
    esac
else
    fail "shell_fallback" "output wrong: $stat_out"
fi

# 8. In-process builtins: :, true, mkdir -p, touch, rm -f (ZERO processes!)
d="$(mkcase builtins)"
printf 'stale\n' > "$d/stale.tmp"
cat > "$d/build.ninja" <<'EOF'
rule noop1
  command = :

rule noop2
  command = true

rule mkd
  command = mkdir -p sub/dir/deep

rule tch
  command = touch sub/dir/deep/stamp

rule rmf
  command = rm -f stale.tmp nonexistent.tmp

build s1: noop1
build s2: noop2 | s1
build sub/dir/deep: mkd | s2
build sub/dir/deep/stamp: tch | sub/dir/deep
build done: rmf | sub/dir/deep/stamp
EOF
stat_out="$(SAMU_PROCSTAT=1 "$SAMU_BIN" -C "$d" -j 1 done 2>&1)"
if [ -d "$d/sub/dir/deep" ] && [ -f "$d/sub/dir/deep/stamp" ] &&
   [ ! -e "$d/stale.tmp" ]; then
    case "$stat_out" in
        *"procstat: direct=0 shell=0 builtin=5"*) pass "inprocess_builtins" ;;
        *) fail "inprocess_builtins" "unexpected procstat: $stat_out" ;;
    esac
else
    fail "inprocess_builtins" "fs state wrong: $stat_out"
fi

# 9. Builtin safety downgrade (rm -rf must NOT run as builtin)
d="$(mkcase builtin_downgrade)"
mkdir -p "$d/adir"
printf 'x\n' > "$d/adir/f"
cat > "$d/build.ninja" <<'EOF'
rule rmrf
  command = rm -rf adir

build gone: rmrf
EOF
stat_out="$(SAMU_PROCSTAT=1 "$SAMU_BIN" -C "$d" -j 1 gone 2>&1)"
if [ ! -e "$d/adir" ]; then
    case "$stat_out" in
        *"procstat: direct=1 shell=0 builtin=0"*) pass "builtin_downgrade" ;;
        *) fail "builtin_downgrade" "unexpected procstat: $stat_out" ;;
    esac
else
    fail "builtin_downgrade" "dir not removed: $stat_out"
fi

# 10. rspfile creation and cleanup
d="$(mkcase rspfile)"
cat > "$d/build.ninja" <<'EOF'
rule use_rsp
  command = cp $rspfile $out
  rspfile = $out.rsp
  rspfile_content = alpha beta gamma

build result.txt: use_rsp
EOF
if "$SAMU_BIN" -C "$d" > "$d/run.log" 2>&1 &&
   [ "$(cat "$d/result.txt")" = "alpha beta gamma" ] &&
   [ ! -e "$d/result.txt.rsp" ]; then
    pass "rspfile"
else
    fail "rspfile" "$(cat "$d/run.log")"
fi

# 11. deps = gcc and .ninja_deps persistence
d="$(mkcase deps_gcc)"
printf 'header1\n' > "$d/hdr.h"
printf 'src1\n' > "$d/src.c"
cat > "$d/build.ninja" <<'EOF'
rule cc
  command = sh -c 'cat $in hdr.h > $out && printf "%s: hdr.h\n" "$out" > $depfile'
  depfile = $out.d
  deps = gcc

build obj.o: cc src.c
EOF
if "$SAMU_BIN" -C "$d" > "$d/run1.log" 2>&1 &&
   [ -f "$d/.ninja_deps" ] && [ ! -e "$d/obj.o.d" ]; then
    # Second run must be a no-op
    out2="$("$SAMU_BIN" -C "$d" 2>&1)"
    case "$out2" in
        *"nothing to do"*)
            # Bump hdr.h mtime by 2 seconds to trigger rebuild via .ninja_deps
            sleep 2
            printf 'header2\n' > "$d/hdr.h"
            if "$SAMU_BIN" -C "$d" > "$d/run3.log" 2>&1 &&
               grep -q "header2" "$d/obj.o"; then
                pass "deps_gcc_persistence"
            else
                fail "deps_gcc_persistence" "did not rebuild on header change"
            fi
            ;;
        *)
            fail "deps_gcc_persistence" "expected noop on 2nd run, got '$out2'"
            ;;
    esac
else
    fail "deps_gcc_persistence" "$(cat "$d/run1.log")"
fi

# 12. restat pruning
d="$(mkcase restat)"
printf 'v1\n' > "$d/in.txt"
cat > "$d/build.ninja" <<'EOF'
rule gen
  command = sh -c 'if [ ! -f $out ]; then echo same > $out; fi'
  restat = 1

rule use
  command = cp $in $out

build mid.txt: gen in.txt
build final.txt: use mid.txt
EOF
"$SAMU_BIN" -C "$d" > "$d/run1.log" 2>&1
sleep 2
printf 'v2\n' > "$d/in.txt"
out2="$("$SAMU_BIN" -C "$d" 2>&1)"
case "$out2" in
    *"[1/2]"*)
        case "$out2" in
            *"cp mid.txt final.txt"*) fail "restat_prune" "downstream ran: $out2" ;;
            *) pass "restat_prune" ;;
        esac
        ;;
    *) fail "restat_prune" "unexpected output: $out2" ;;
esac

# 13. Tools: targets, commands, compdb, clean
d="$(mkcase tools)"
printf 'a\n' > "$d/a.c"
cat > "$d/build.ninja" <<'EOF'
rule cc
  command = cp $in $out

build a.o: cc a.c
EOF
"$SAMU_BIN" -C "$d" > /dev/null 2>&1
t_all="$("$SAMU_BIN" -C "$d" -t targets all 2>/dev/null)"
t_cmd="$("$SAMU_BIN" -C "$d" -t commands 2>/dev/null)"
t_cdb="$("$SAMU_BIN" -C "$d" -t compdb cc 2>/dev/null)"
"$SAMU_BIN" -C "$d" -t clean > /dev/null 2>&1
if [ "$t_all" = "a.o: cc" ] && [ "$t_cmd" = "cp a.c a.o" ] &&
   [ ! -e "$d/a.o" ]; then
    case "$t_cdb" in
        *'"file": "a.c"'*) pass "tools_suite" ;;
        *) fail "tools_suite" "bad compdb: $t_cdb" ;;
    esac
else
    fail "tools_suite" "all='$t_all' cmd='$t_cmd'"
fi

# 14. Subcommand failure propagates non-zero exit
d="$(mkcase fail_exit)"
cat > "$d/build.ninja" <<'EOF'
rule bad
  command = false

build x: bad
EOF
if "$SAMU_BIN" -C "$d" > "$d/run.log" 2>&1; then
    fail "fail_exit" "expected non-zero exit"
else
    pass "fail_exit"
fi

# 15. Builtin failure (rm -f on directory) propagates non-zero exit
d="$(mkcase builtin_fail)"
mkdir -p "$d/cannot_unlink_dir"
cat > "$d/build.ninja" <<'EOF'
rule bad_rm
  command = rm -f cannot_unlink_dir

build x: bad_rm
EOF
if "$SAMU_BIN" -C "$d" > "$d/run.log" 2>&1; then
    fail "builtin_fail" "expected non-zero exit on rm -f dir"
else
    pass "builtin_fail"
fi

# 16. z/OS-specific checks: file tagging, EBCDIC pipe conversion, _BPX_SHAREAS
if [ "$IS_ZOS" -eq 1 ]; then
    d="$(mkcase zos_tagging)"
    printf 'hdr\n' > "$d/h.h"
    printf 'src\n' > "$d/s.c"
    cat > "$d/build.ninja" <<'EOF'
rule cc
  command = /bin/sh -c 'echo ZOS_EBCDIC_OK && cat $in > $out && printf "%s: h.h\n" "$out" > $depfile'
  depfile = $out.d
  deps = gcc

build o.o: cc s.c
EOF
    zos_out="$(_BPX_SHAREAS=YES "$SAMU_BIN" -C "$d" 2>&1)"
    case "$zos_out" in
        *"ZOS_EBCDIC_OK"*) pass "zos_ebcdic_pipe_and_shareas" ;;
        *) fail "zos_ebcdic_pipe_and_shareas" "got: $zos_out" ;;
    esac

    deps_tag="$(chtag -p "$d/.ninja_deps" 2>&1)"
    case "$deps_tag" in
        *"b "*"binary"*) pass "zos_deps_binary_tag" ;;
        *) fail "zos_deps_binary_tag" "got: $deps_tag" ;;
    esac

    log_tag="$(chtag -p "$d/.ninja_log" 2>&1)"
    case "$log_tag" in
        *"t "*"ISO8859-1"*) pass "zos_log_ascii_tag" ;;
        *) fail "zos_log_ascii_tag" "got: $log_tag" ;;
    esac
else
    skip "zos_ebcdic_pipe_and_shareas" "not on z/OS"
    skip "zos_deps_binary_tag" "not on z/OS"
    skip "zos_log_ascii_tag" "not on z/OS"
fi

printf 'samurai tests: %d passed, %d skipped, %d failed\n' \
    "$passed" "$skipped" "$failed"
[ "$failed" -eq 0 ]
