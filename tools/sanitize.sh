#!/bin/zsh
# Sanitizer suites: build a worktree with AddressSanitizer and UndefinedBehaviorSanitizer (asan)
# or ThreadSanitizer (tsan) in its own build folder, then run the native suites (CPU and Metal)
# that CI runs, without the Python-driven acceptance suites and without caliper_cpp_install, whose
# relocatability check rejects any dylib linked to the sanitizer runtime. Each sanitizer report goes to a file
# under <build>/sanitizer-reports-<step>. The summary at the end lists them, and
# tools/sanitize-summary.py groups them by their first Caliper frame. A report in Caliper code is
# a blocking fault, like a review finding.
#
# usage: sanitize.sh <worktree> asan|tsan <step> [configure arguments]
# The steps are build, test, test-cpu, test-cpu-builder, test-cpu-other, test-gpu, test-gpu-blueprint,
# test-gpu-exemplars, test-gpu-other and test-stress.
# test-gpu runs the suites with a GPU label (gfx, export, embed, torch, live, blueprint_runtime,
# the match suites and the shot and wgsl suites). test-cpu runs the others, and test runs both.
# The CI jobs divide both sets. test-cpu-builder runs the CPU suites with the builder label, and
# test-cpu-other runs the other CPU suites. test-gpu-exemplars runs the exemplars suite of Blueprint
# Runtime, which takes as long as the other suites with the blueprint_runtime label together.
# test-gpu-blueprint runs those, and test-gpu-other runs the other GPU suites.
# test-stress repeats the suites of the threaded modules (STRESS_LABELS) for the nightly lane. A sanitizer
# reports a race only in a run that takes the bad order of the threads, thus each pass is one more chance to
# take it. Two passes are the minimum that exercises a repeat.
# The configure arguments after the step go to each configure of the build folder. They hold
# what belongs to the machine: the compiler launcher (-DCMAKE_<LANG>_COMPILER_LAUNCHER=ccache or
# sccache), a LibTorch folder (-DTorch_DIR=...) and the test Python (-DCALIPER_ACCEPTANCE_PYTHON=...).
# cmake and ninja must be on PATH. Each test step also writes <build>/sanitize-junit-<step>.xml.
set -u
if [ $# -lt 3 ]; then
  echo "usage: sanitize.sh <worktree> asan|tsan <step> [configure arguments]" >&2
  exit 2
fi
W=$1
KIND=$2
STEP=$3
shift 3
case $STEP in
  build|test|test-cpu|test-cpu-builder|test-cpu-other|test-gpu|test-gpu-blueprint|test-gpu-exemplars|test-gpu-other|test-stress) ;;
  *) echo "unknown step $STEP. The head of this file lists the steps." >&2; exit 2 ;;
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
  cmake --preset release -B $B -DCALIPER_TEST_TIMEOUT_SCALE:STRING=4 \
      "-DCMAKE_C_FLAGS=$SAN" "-DCMAKE_CXX_FLAGS=$SAN" "-DCMAKE_OBJC_FLAGS=$SAN" "-DCMAKE_OBJCXX_FLAGS=$SAN" \
      "-DCMAKE_EXE_LINKER_FLAGS=$SAN" "-DCMAKE_SHARED_LINKER_FLAGS=$SAN" "-DCMAKE_MODULE_LINKER_FLAGS=$SAN" \
      "$@" \
      > $B/sanitize-configure.log 2>&1 || { echo "configure failed"; cat $B/sanitize-configure.log; exit 1; }
  cmake --build $B --parallel $JOBS > $B/sanitize-build.log 2>&1 || {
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
export ASAN_OPTIONS="halt_on_error=1:detect_leaks=0:log_path=$R/asan:detect_container_overflow=1"
# The UBSan runtime reads UBSAN_OPTIONS after ASAN_OPTIONS or TSAN_OPTIONS, thus its log_path names every report
# file of the process (ASan reports were in ubsan.<pid> files). The files are asan.<pid> or tsan.<pid> by the build.
export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=0:log_path=$R/${KIND}"
export TSAN_OPTIONS="halt_on_error=0:second_deadlock_stack=1:log_path=$R/tsan:suppressions=$W/tools/sanitizer-suppressions/tsan.txt"
# The native suites set their own window and test variables. CALIPER_TEST_NO_WINDOW would leak
# into the data guard test, which expects no CALIPER_TEST_* variable from outside.
export CALIPER_HIDDEN=1 CALIPER_AGENT_OFFLINE=1
GPU_LABELS='^(gpu|gfx|export|embed|torch|live|blueprint_runtime|ui_parity|wgsl|shot|surface_match|image_match|depth_match|segmentation_match|boxes_match|mesh_match)$'
# The blueprint_runtime label is one of GPU_LABELS. Its suites run one at a time and take most of the tsan GPU time.
BLUEPRINT_LABEL='^blueprint_runtime$'
EXEMPLARS_TEST='^caliper_blueprint_runtime_gpu_exemplars$'
BUILDER_LABEL='^builder$'
# The suites of test-stress. live_session is caliper_live_tests: the network receiver and the shared-memory
# session. live is the hidden app on a live stream (caliper_app_live_tests and caliper_app_live_controls).
# The owner of a module with threads adds its label here.
STRESS_LABELS='^(live|live_session)$'
SKIP_LABELS='^(nightly|manual|acceptance|slow|soak)$'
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
case $STEP in
  test-gpu) run_ctest -L "$GPU_LABELS" -LE "$SKIP_LABELS" -E "$SKIP_TESTS" ;;
  test-cpu) run_ctest -LE "$SKIP_LABELS|$GPU_LABELS" -E "$SKIP_TESTS" ;;
  test-cpu-builder) run_ctest -L "$BUILDER_LABEL" -LE "$SKIP_LABELS|$GPU_LABELS" -E "$SKIP_TESTS" ;;
  test-cpu-other) run_ctest -LE "$SKIP_LABELS|$GPU_LABELS|$BUILDER_LABEL" -E "$SKIP_TESTS" ;;
  test-gpu-blueprint) run_ctest -L "$BLUEPRINT_LABEL" -LE "$SKIP_LABELS" -E "$SKIP_TESTS|$EXEMPLARS_TEST" ;;
  test-gpu-exemplars) run_ctest -L "$BLUEPRINT_LABEL" -LE "$SKIP_LABELS" -R "$EXEMPLARS_TEST" -E "$SKIP_TESTS" ;;
  test-gpu-other) run_ctest -L "$GPU_LABELS" -LE "$SKIP_LABELS|$BLUEPRINT_LABEL" -E "$SKIP_TESTS" ;;
  test) run_ctest -LE "$SKIP_LABELS" -E "$SKIP_TESTS" ;;
  test-stress)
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
