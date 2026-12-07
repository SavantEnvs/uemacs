#!/usr/bin/env bash
#
# mayhem/test.sh — RUN this repo's OWN functional test suite (already built by mayhem/build.sh).
# exit 0 = pass. EDIT per repo. PATCH-grade oracle: after an agent patches the source, the grader
# rebuilds (build.sh) then runs this. DELETE this file if the repo has no meaningful tests.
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

# uEmacs ships no test suite, so this is a known-answer suite over the editor build.sh made with the
# project's normal flags (./em): each case is a macro script run by `em @script` that edits a buffer
# (insert, arithmetic and string functions, !while loops, replace, reading a file), writes it with
# write-file and leaves with exit-emacs. The written file must equal the expected text exactly.
EM="$SRC/em"
[ -x "$EM" ] || { echo "missing $EM — build.sh should have built it" >&2; emit_ctrf "uemacs-macro-kat" 0 1; exit 1; }

work=$(mktemp -d "${TMPDIR:-/tmp}/uemacs-test.XXXXXX")
trap 'rm -rf "$work"' EXIT
passed=0 failed=0

# run_case <name> <expected output> <<script
run_case() {
  local name="$1" expected="$2" dir="$work/$1"
  mkdir -p "$dir"
  cat > "$dir/case.rc"
  printf 'first line\nsecond line\n' > "$dir/in.txt"
  # The editor reads keys from stdin after the script; every script ends itself with exit-emacs, and
  # `timeout` only catches a script that failed before reaching it (the editor would wait for keys).
  ( cd "$dir" && HOME="$dir" TERM=vt100 timeout 20 "$EM" @case.rc </dev/null >/dev/null 2>&1 )
  if [ -f "$dir/out.txt" ] && [ "$(cat "$dir/out.txt")" = "$expected" ]; then
    passed=$((passed + 1)); echo "PASS $name"
  else
    failed=$((failed + 1)); echo "FAIL $name: expected [$expected] got [$(cat "$dir/out.txt" 2>/dev/null)]"
  fi
}

run_case insert "hello world" <<'RC'
insert-string "hello world"
write-file "out.txt"
exit-emacs
RC

run_case arithmetic "$(printf '5\n42\n3\n-4')" <<'RC'
insert-string &add 2 3
newline
insert-string &tim 6 7
newline
insert-string &div 17 5
newline
insert-string &sub 3 7
write-file "out.txt"
exit-emacs
RC

run_case strings "$(printf 'abcd\nXYZ\n5\nbcd\nTRUE')" <<'RC'
insert-string &cat "ab" "cd"
newline
insert-string &upp "xyz"
newline
insert-string &len "hello"
newline
insert-string &mid "abcdef" 2 3
newline
insert-string &seq "a" "a"
write-file "out.txt"
exit-emacs
RC

run_case while-loop "0-1-2-3-" <<'RC'
set %i 0
!while &les %i 4
	insert-string %i
	insert-string "-"
	set %i &add %i 1
!endwhile
write-file "out.txt"
exit-emacs
RC

run_case replace "a+b+c+d" <<'RC'
insert-string "a-b-c-d"
beginning-of-file
replace-string "-" "+"
write-file "out.txt"
exit-emacs
RC

run_case read-file "$(printf 'first line\nsecond line\nthird')" <<'RC'
find-file "in.txt"
end-of-file
insert-string "third"
write-file "out.txt"
exit-emacs
RC

emit_ctrf "uemacs-macro-kat" "$passed" "$failed"
