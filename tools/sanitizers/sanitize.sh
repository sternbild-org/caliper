#!/bin/zsh
# Sanitizer suites: build a worktree with AddressSanitizer and UndefinedBehaviorSanitizer (asan)
# or ThreadSanitizer (tsan) in its own build folder, then run the native suites (CPU and Metal)
# that CI runs, without the Python-driven acceptance suites and without caliper_cpp_install, whose
# relocatability check rejects any dylib linked to the sanitizer runtime. Each sanitizer report goes to a file
# under <build>/sanitizer-reports-<step>. The summary at the end lists them, and
# tools/sanitizers/sanitize-summary.py groups them by their first Caliper frame. A report in Caliper code is
# a blocking fault, like a review finding.
#
# usage: sanitize.sh <worktree> asan|tsan build|test|test-cpu|test-gpu|test-gpu-blueprint|test-gpu-other|test-stress [configure arguments]
# test-gpu runs the suites with a GPU label (gfx, export, embed, torch, live, blueprint_runtime,
# the match suites and the shot and wgsl suites). test-cpu runs the others, and test runs both.
# test-gpu-blueprint and test-gpu-other are the two parts of test-gpu for the CI shards: the suites
# with the blueprint_runtime label, and the other GPU suites.
# test-stress repeats the suites of the threaded modules for the CI shard stress. A sanitizer
# reports a race only in a run that takes the bad order of the threads, thus each pass is one more chance to
# take it. Two passes are the minimum that exercises a repeat.
# The configure arguments after the step go to each configure of the build folder. They hold
# --preset for hosted builds and what belongs to the machine: the compiler launcher (-DCMAKE_<LANG>_COMPILER_LAUNCHER=ccache or
# sccache), a LibTorch folder (-DTorch_DIR=...) and the test Python (-DCALIPER_ACCEPTANCE_PYTHON=...).
# cmake and ninja must be on PATH. Each test step also writes <build>/sanitize-junit-<step>.xml.
set -u
if [ $# -lt 3 ]; then
  echo "usage: sanitize.sh <worktree> asan|tsan build|test|test-cpu|test-gpu|test-gpu-blueprint|test-gpu-other|test-stress [configure arguments]" >&2
  exit 2
fi
W=$1
KIND=$2
STEP=$3
shift 3
case $STEP in
  build|test|test-cpu|test-gpu|test-gpu-blueprint|test-gpu-other|test-stress) ;;
  *) echo "step must be build, test, test-cpu, test-gpu, test-gpu-blueprint, test-gpu-other, or test-stress" >&2; exit 2 ;;
esac
case $KIND in
  asan|tsan) ;;
  *) echo "kind must be asan or tsan" >&2; exit 2 ;;
esac
cd $W || exit 2
W=$PWD
# Use one worker per CPU. Respect a lower machine limit from CMake.
NCPU=$(sysctl -n hw.ncpu 2>/dev/null || getconf _NPROCESSORS_ONLN) || exit 1
JOBS=$NCPU
if [[ -n ${CMAKE_BUILD_PARALLEL_LEVEL:-} ]]; then
  JOBS=$(( NCPU < CMAKE_BUILD_PARALLEL_LEVEL ? NCPU : CMAKE_BUILD_PARALLEL_LEVEL ))
fi
B=cmake-build-$KIND
mkdir -p $B
echo "HEAD $(git rev-parse --short HEAD) $KIND $STEP"
if [ $STEP = build ]; then
  preset=$KIND
  if [[ $OSTYPE == linux* ]]; then preset=$KIND-notorch; fi
  if [[ ${1:-} == --preset ]]; then
    preset=$2
    shift 2
  fi
  cmake --preset "$preset" "$@" \
      > $B/sanitize-configure.log 2>&1 || { echo "configure failed"; cat $B/sanitize-configure.log; exit 1; }
  cmake --build --preset "$preset" --parallel $JOBS > $B/sanitize-build.log 2>&1 || {
    # Keep linker diagnostics such as undefined symbols. They can span
    # several lines before the compiler prints the word "error".
    echo "build failed"
    grep -vE '^\[[0-9]+/[0-9]+\] ' $B/sanitize-build.log
    exit 1
  }
  echo "build done"
  exit 0
fi
R=$W/$B/sanitizer-reports-$STEP
rm -rf $R && mkdir -p $R
# ASan stops on memory damage. The macOS runtime lacks LeakSanitizer.
# UBSan and TSan can log multiple findings for the report checker.
export ASAN_OPTIONS="halt_on_error=1:log_path=$R/asan:detect_container_overflow=1"
# The UBSan runtime reads UBSAN_OPTIONS after ASAN_OPTIONS or TSAN_OPTIONS, thus its log_path names every report
# file of the process (ASan reports were in ubsan.<pid> files). The files are asan.<pid> or tsan.<pid> by the build.
export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=0:log_path=$R/${KIND}"
export TSAN_OPTIONS="halt_on_error=0:second_deadlock_stack=1:log_path=$R/tsan"
if [[ $OSTYPE == darwin* ]]; then
  # The allocator reuse reports in the suppression file are specific to macOS.
  ASAN_OPTIONS+=":detect_leaks=0"
  TSAN_OPTIONS+=":suppressions=$W/tools/sanitizer-suppressions/tsan.txt"
else
  # libstdc++.so has no instrumentation, thus its exit handler for a future needs an entry.
  TSAN_OPTIONS+=":suppressions=$W/tools/sanitizer-suppressions/tsan-linux.txt"
fi
# The native suites set their own window and test variables. CALIPER_TEST_NO_WINDOW would leak
# into the data guard test, which expects no CALIPER_TEST_* variable from outside.
source "$W/tools/sanitizers/env.gen.zsh"
export CALIPER_HIDDEN=1 "${CALIPER_ENV_AGENT_OFFLINE}=1"
preset=$KIND-$STEP
if [[ $OSTYPE == linux* ]]; then
  case $STEP in
    test|test-cpu) preset=linux-$KIND ;;
    *) echo "Linux sanitizer builds contain only headless tests" >&2; exit 2 ;;
  esac
fi
LOG=$B/sanitize-ctest-$STEP.log
JUNIT=$W/$B/sanitize-junit-$STEP.xml
rm -f $JUNIT
run_ctest() {
  ctest --preset "$preset" --parallel "$JOBS" --output-junit "$JUNIT" 2>&1 | tee -a "$LOG"
  return ${pipestatus[1]}
}
: > "$LOG"
case $STEP in
  test-stress)
    # Two passes are the minimum for repetition. A new thread order is possible, never guaranteed.
    # Stop at the first failure or report because a new pass would replace its JUnit file.
    for pass in initial repeat; do
      echo "== stress pass $pass" >> "$LOG"
      rm -f "$JUNIT"
      run_ctest
      stress_rc=$?
      if [ "$stress_rc" -ne 0 ] || [ -n "$(ls -A "$R")" ]; then break; fi
    done
    (exit "$stress_rc") ;;
  *) run_ctest ;;
esac
rc=$?
cp $LOG $B/sanitize-ctest.log
grep -E "tests passed|\(Failed\)|\(Timeout\)|\(SEGFAULT\)|\(Subprocess aborted\)" $LOG
echo "ctest status $rc"
n=$(ls $R | wc -l | tr -d ' ')
echo "report files: $n"
for f in $R/*(N); do
  echo "== $(basename $f)"
  grep -m1 -E "^SUMMARY:|runtime error:" $f
done
exit $rc
