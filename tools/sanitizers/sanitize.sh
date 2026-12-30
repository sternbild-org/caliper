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
# test-stress repeats the suites of the threaded modules (STRESS_LABELS) for the CI shard stress. A sanitizer
# reports a race only in a run that takes the bad order of the threads, thus each pass is one more chance to
# take it. Two passes are the minimum that exercises a repeat.
# The configure arguments after the step go to each configure of the build folder. They hold
# what belongs to the machine: the compiler launcher (-DCMAKE_<LANG>_COMPILER_LAUNCHER=ccache or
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
# Keep frame pointers and line tables for report attribution.
case $KIND in
  asan) SAN="-fsanitize=address,undefined -fno-omit-frame-pointer -gline-tables-only" ;;
  tsan) SAN="-fsanitize=thread -fno-omit-frame-pointer -gline-tables-only" ;;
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
  # Refresh existing trees too. Keep the factor of four until Old Test
  # Conversion removes scaled_wait and its deadlines together.
  preset=release
  targets=()
  if [[ $OSTYPE == linux* ]]; then
    # The hosted CPU jobs have no Torch archive, CUDA toolkit or display.
    preset=release-notorch
    targets=(--target caliper_headless_tests)
  fi
  cmake --preset "$preset" -B $B -DCALIPER_TEST_TIMEOUT_SCALE:STRING=4 \
      "-DCMAKE_C_FLAGS=$SAN" "-DCMAKE_CXX_FLAGS=$SAN" "-DCMAKE_OBJC_FLAGS=$SAN" "-DCMAKE_OBJCXX_FLAGS=$SAN" \
      "-DCMAKE_EXE_LINKER_FLAGS=$SAN" "-DCMAKE_SHARED_LINKER_FLAGS=$SAN" "-DCMAKE_MODULE_LINKER_FLAGS=$SAN" \
      "$@" \
      > $B/sanitize-configure.log 2>&1 || { echo "configure failed"; cat $B/sanitize-configure.log; exit 1; }
  cmake --build $B --parallel $JOBS "${targets[@]}" > $B/sanitize-build.log 2>&1 || {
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
GPU_LABELS='^(gpu|gfx|export|embed|torch|live|blueprint_runtime|ui_parity|wgsl|shot|surface_match|image_match|depth_match|segmentation_match|boxes_match|mesh_match)$'
# The blueprint_runtime label is one of GPU_LABELS. Its suites run one at a time and take most of the tsan GPU time.
BLUEPRINT_LABEL='^blueprint_runtime$'
# The suites of test-stress. live_session is caliper_live_tests: the network receiver and the shared-memory
# session. live is the hidden app on a live stream (caliper_app_live_tests and caliper_app_live_controls).
# The owner of a module with threads adds its label here.
STRESS_LABELS='^(live|live_session)$'
# CMake adds linux_sanitizer only in the Mac platform build. A boundary entry is a Python check of the source
# files. It starts no instrumented program, and the macos job of the Build workflow runs it.
SKIP_LABELS='^(long|manual|acceptance|slow|soak|linux_sanitizer|boundary)$'
SKIP_TESTS='^(builder_agent_py|caliper_cpp_install)$'
LOG=$B/sanitize-ctest-$STEP.log
JUNIT=$W/$B/sanitize-junit-$STEP.xml
rm -f $JUNIT
# Each test registration sets TIMEOUT 0. The output size options keep full JUnit output.
# Write the notice and thread stacks to the job log while the test runs.
run_ctest() {
  ctest --test-dir "$B" --no-tests=error --parallel "$JOBS" --output-on-failure -V \
    --test-output-size-passed 0 --test-output-size-failed 0 --output-junit "$JUNIT" "$@" 2>&1 | tee -a "$LOG"
  return ${pipestatus[1]}
}
: > "$LOG"
case "$OSTYPE:$STEP" in
  linux*:test|linux*:test-cpu) run_ctest -L '^headless$' -LE "$SKIP_LABELS" ;;
  linux*:*) echo "Linux sanitizer builds contain only headless tests" >&2; exit 2 ;;
  *:test-gpu) run_ctest -L "$GPU_LABELS" -LE "$SKIP_LABELS" -E "$SKIP_TESTS" ;;
  *:test-cpu) run_ctest -LE "$SKIP_LABELS|$GPU_LABELS" -E "$SKIP_TESTS" ;;
  *:test-gpu-blueprint) run_ctest -L "$BLUEPRINT_LABEL" -LE "$SKIP_LABELS" -E "$SKIP_TESTS" ;;
  *:test-gpu-other) run_ctest -L "$GPU_LABELS" -LE "$SKIP_LABELS|$BLUEPRINT_LABEL" -E "$SKIP_TESTS" ;;
  *:test) run_ctest -LE "$SKIP_LABELS" -E "$SKIP_TESTS" ;;
  *:test-stress)
    # Two passes are the minimum for repetition. A new thread order is possible, never guaranteed.
    # Stop at the first failure or report because a new pass would replace its JUnit file.
    for pass in initial repeat; do
      echo "== stress pass $pass" >> "$LOG"
      rm -f "$JUNIT"
      run_ctest -L "$STRESS_LABELS" -LE "$SKIP_LABELS" -E "$SKIP_TESTS"
      stress_rc=$?
      if [ "$stress_rc" -ne 0 ] || [ -n "$(ls -A "$R")" ]; then break; fi
    done
    (exit "$stress_rc") ;;
  *) echo "step must be build, test, test-cpu, test-gpu, test-gpu-blueprint, test-gpu-other, or test-stress" >&2; exit 2 ;;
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
