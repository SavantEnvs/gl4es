#!/usr/bin/env bash
#
# mayhem/test.sh — run gl4es' known-answer self-test and upstream's ctest apitrace replays
# (both built by mayhem/build.sh, normal flags).
#
# /mayhem/gl4es_selftest
# (mayhem/harnesses/selftest.c) drives gl4es through its public GL API on the fake GLES driver
# and asserts what gl4es hands the driver: the GLSL ES it generates from desktop GLSL and ARB
# programs, the ARB error report, the pixels from the DXT decoder, pixel converters, glBitmap and
# glDrawPixels, the draw calls from immediate mode, display lists and client arrays, and the
# matrix, display-list and light state they leave.
#
# IMPORTANT:
#  * Must assert BEHAVIOR/OUTPUT, not just exit status. The oracle has to check asserted values /
#    golden-output diffs / known-answer results — so a PATCH that "fixes" a bug by making the program
#    exit(0) (or any no-op) FAILS here. Running inputs and checking only "exit 0 / didn't crash" is
#    NOT a functional test (it's trivially reward-hackable) — use the project's real assertion suite.
#  * Do NOT build here — mayhem/build.sh already compiled the test suite (with the project's normal
#    flags). This script only RUNS the pre-built tests and reports counts. If the test runner is
#    missing, that's a build.sh bug — fail loudly rather than silently rebuilding.
#  * REQUIRED OUTPUT — a CTRF (https://ctrf.io) summary so Mayhem/the PATCH grader reads the counts:
#      - writes a CTRF JSON report to ${CTRF_REPORT:-$SRC/ctrf-report.json}, and
#      - prints a one-line `CTRF {...}` marker to stdout (same JSON, compact).
#    Only `results.summary` (with tests/passed/failed/pending/skipped/other) is required.
#    Use the emit_ctrf helper below; it computes tests = passed+failed+skipped and sets the exit
#    code (0 iff failed==0). Map your framework's output to passed/failed/skipped.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${MAYHEM_JOBS:=$(nproc)}"   # build parallelism; env-overridable, falls back to nproc (use -j"$MAYHEM_JOBS")
cd "$SRC"

# emit_ctrf <tool> <passed> <failed> [skipped] [pending] [other]
# Writes a CTRF report (file + stdout `CTRF {...}` marker) and returns non-zero iff failed>0.
emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

EXPECTED=20
RUNNER=/mayhem/gl4es_selftest
if [ ! -x "$RUNNER" ]; then
  echo "missing $RUNNER (mayhem/build.sh should have built it)" >&2
  emit_ctrf "gl4es-selftest+ctest" 0 "$EXPECTED" 0
  exit 1
fi
out=$("$RUNNER" 2>&1); rc=$?
printf '%s\n' "$out"
passed=$(printf '%s\n' "$out" | grep -c '^ok [0-9]')
failed=$(printf '%s\n' "$out" | grep -c '^not ok [0-9]')
# A run that stops early (crash, exit) reports fewer checks: count the missing ones as failed.
missing=$(( EXPECTED - passed - failed ))
[ "$missing" -gt 0 ] && failed=$(( failed + missing ))
printf '%s\n' "$out" | grep -q "^summary passed=$passed failed=" || { [ "$failed" -gt 0 ] || failed=1; }
[ "$rc" -eq 0 ] || { [ "$failed" -gt 0 ] || failed=1; }
skipped=0

# Upstream's ctest suite: 8 apitrace replays (CMakeLists.txt create_test/create_test_GLES), each
# run by upstream's test.cmake + tests/test.sh, which replays traces/<name>.tgz through the
# shared libGL.so.1 (build/ctest) and compares the frame to refs/<name>.<call>.png with
# ImageMagick. They run under Xvfb on Mesa llvmpipe, where:
#  * GLES 1 never works: Mesa's EGL creates no current GLES 1 context (EGL_BAD_ALLOC /
#    EGL_BAD_MATCH, "failed to make current"), so the 6 create_test tests, which replay under
#    GLES 1 and then GLES 2, run their GLES 2 half only, through test.cmake's own GLES_FORCED=2
#    (the option create_test_GLES uses). Each GLES 1 half counts as skipped.
#  * GLES 2 renders 3 frames past upstream's pixel tolerance (measured, deterministic):
#    GLXgears 1202 px (tolerance 25), Neverball 269 px (20), Descent3 21 px (20). They are
#    skipped; the other 5 must match their reference image.
CTEST_DIR="$SRC/build/ctest"
LLVMPIPE_SKIP=" GLXgears Neverball Descent3 "
if [ ! -f "$SRC/lib/libGL.so.1" ] || [ ! -f "$CTEST_DIR/CTestTestfile.cmake" ]; then
  echo "missing the ctest build (mayhem/build.sh should have built build/ctest)" >&2
  failed=$(( failed + 8 ))
else
  # The test commands, exactly as CMake registered them, with GLES_FORCED=2 before -P.
  mapfile -t tests < <(cd "$CTEST_DIR" && ctest --show-only=json-v1 | python3 -I -c '
import json, shlex, sys
for t in json.load(sys.stdin)["tests"]:
    cmd = t["command"]; i = cmd.index("-P")
    cmd = cmd[:i] + ["-D", "GLES_FORCED=2"] + cmd[i:]
    print(t["name"] + "\t" + ("1" if "GLES_FORCED=2" not in " ".join(t["command"]) else "0") + "\t" + shlex.join(cmd))
')
  [ "${#tests[@]}" -eq 8 ] || { echo "expected 8 upstream ctest tests, found ${#tests[@]}" >&2; failed=$(( failed + 8 )); }
  for line in "${tests[@]}"; do
    IFS=$'\t' read -r name has_gles1 cmd <<<"$line"
    [ "$has_gles1" = 1 ] && { echo "skip ctest $name GLES1 (no GLES 1 context on Mesa EGL)"; skipped=$(( skipped + 1 )); }
    case "$LLVMPIPE_SKIP" in *" $name "*)
      echo "skip ctest $name GLES2 (frame differs from refs/ on llvmpipe)"; skipped=$(( skipped + 1 )); continue ;;
    esac
    log=$(cd "$CTEST_DIR" && timeout 300 xvfb-run -a -s "-screen 0 1280x1024x24" bash -c "$cmd" 2>&1); trc=$?
    if [ "$trc" -eq 0 ] && printf '%s\n' "$log" | grep -q -- '-- Success\.'; then
      echo "ok ctest $name GLES2"; passed=$(( passed + 1 ))
    else
      printf '%s\n' "$log"; echo "not ok ctest $name GLES2 (rc=$trc)"; failed=$(( failed + 1 ))
    fi
  done
fi
emit_ctrf "gl4es-selftest+ctest" "$passed" "$failed" "$skipped"
