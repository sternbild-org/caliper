// The launch log reads complete records as the producer appends them.

#include "app/alive/load_log.h"
#include "support/alive/log_files.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>

using namespace caliper_alive;
using namespace alive_test;

TEST_CASE("alive launch log: M27 TSV parsing, incremental file polling, Details toggle, and Python _launch_stages") {
    const fs::path tmp = fresh_test_dir("launch-log");

    // Test incremental polling including an incomplete line without newline.
    const fs::path poll_file = tmp / "incremental.tsv";
    LaunchLog poll_log;
    poll_log.note_launch_started(10'000'000'000LL, "MPS");
    CHECK_FALSE(poll_log.details_open());
    poll_log.toggle_details();
    CHECK(poll_log.details_open());
    poll_log.toggle_details();
    CHECK_FALSE(poll_log.details_open());

    write_bytes(poll_file,
                "launch.python\tready\t10000000000\t10150000000\t-1\t100\t1\n"
                "launch.torch_import.begin\tfirst_launch=1\t10150000000\t10150000000");  // partial line!
    CHECK(poll_log.poll_load_log_file(poll_file.u8string()) == 1);
    CHECK(poll_log.stage(LaunchStageKey::python).state == LaunchStageState::done);
    CHECK(poll_log.stage(LaunchStageKey::pytorch_import).state == LaunchStageState::pending);

    append_bytes(poll_file, "\t-1\t100\t1\n");
    CHECK(poll_log.poll_load_log_file(poll_file.u8string()) == 1);
    CHECK(poll_log.first_launch_scan_active());
    CHECK(poll_log.should_show_content_bar());
    CHECK(poll_log.one_line_summary(14'950'000'000LL) ==
          "macOS is verifying PyTorch (first launch only) \xC2\xB7 4.8 s");

    // Append the remaining launch stages through the first checkpoint.
    append_bytes(poll_file,
                 "launch.torch_import\tfirst_launch=1\t10150000000\t14950000000\t-1\t100\t1\n"
                 "run.warmup\tmps\t14950000000\t15550000000\t-1\t100\t1\n"
                 "run.compile\tmnist_probe\t15550000000\t15800000000\t-1\t100\t1\n"
                 "run.install\tmnist_probe\t15800000000\t16050000000\t-1\t100\t1\n"
                 "launch.first_step\tstep=1\t16050000000\t16250000000\t1\t100\t1\n");
    CHECK(poll_log.poll_load_log_file(poll_file.u8string()) == 5);
    CHECK_FALSE(poll_log.first_launch_scan_active());
    CHECK(poll_log.complete());
    // Event dismissal: Details was closed when first step arrived -> content bar dismissed immediately!
    CHECK(poll_log.has_launch());
    CHECK(poll_log.first_step_arrived());
    CHECK(poll_log.content_bar_dismissed());
    CHECK_FALSE(poll_log.should_show_content_bar());
    CHECK_FALSE(poll_log.should_show_details_dropdown());
    // Reopening from the status bar opens ONLY the floating drop-down, never re-inserts the content bar.
    poll_log.toggle_details();
    CHECK(poll_log.details_open());
    CHECK(poll_log.should_show_details_dropdown());
    CHECK_FALSE(poll_log.should_show_content_bar());
    poll_log.set_details_open(false);
    CHECK_FALSE(poll_log.should_show_details_dropdown());
    CHECK_FALSE(poll_log.should_show_content_bar());

    CHECK(poll_log.stage(LaunchStageKey::pytorch_import).label == "PyTorch import");
    CHECK(poll_log.stage(LaunchStageKey::pytorch_import).detail == "verified (first launch)");
    CHECK(poll_log.stage(LaunchStageKey::device_warmup).state == LaunchStageState::done);
    CHECK(poll_log.stage(LaunchStageKey::gpu_programs).state == LaunchStageState::done);
    CHECK(poll_log.stage(LaunchStageKey::gpu_programs).detail == "1 program");
    CHECK(poll_log.stage(LaunchStageKey::first_step).state == LaunchStageState::done);
    CHECK(poll_log.stage(LaunchStageKey::first_step).detail == "step 1");
    CHECK(poll_log.one_line_summary(16'250'000'000LL) == "First step ready \xC2\xB7 6.3 s");

    // Pre-attach 0 / N program status does not start GPU stage clock during PyTorch import.
    LaunchLog pre_gpu_log;
    pre_gpu_log.note_launch_started(10'000'000'000LL, "MPS");
    pre_gpu_log.set_gpu_program_counts(0, 12, 10'400'000'000LL);
    CHECK(pre_gpu_log.stage(LaunchStageKey::gpu_programs).state == LaunchStageState::pending);
    CHECK(pre_gpu_log.stage(LaunchStageKey::gpu_programs).start_ns == 0);
    CHECK(pre_gpu_log.stage(LaunchStageKey::gpu_programs).detail.empty());
    pre_gpu_log.ingest_tsv_line("launch.python\tready\t10000000000\t10500000000\t-1\t500\t1");
    pre_gpu_log.ingest_tsv_line("launch.torch_import\tfirst_launch=1\t10500000000\t22500000000\t-1\t500\t1");
    pre_gpu_log.ingest_tsv_line("launch.device_warmup\tmps\t22500000000\t27000000000\t-1\t500\t1");
    pre_gpu_log.ingest_tsv_line("run.compile\tprobe_0\t27000000000\t27050000000\t-1\t500\t1");
    pre_gpu_log.ingest_tsv_line("run.install\tprobe_0\t27000000000\t27100000000\t-1\t500\t1");
    pre_gpu_log.set_gpu_program_counts(12, 12, 27'100'000'000LL);
    CHECK(pre_gpu_log.stage(LaunchStageKey::gpu_programs).state == LaunchStageState::done);
    CHECK(pre_gpu_log.stage(LaunchStageKey::gpu_programs).elapsed_text() == "0.1 s");
    CHECK(pre_gpu_log.stage(LaunchStageKey::gpu_programs).detail == "12 programs");

    // Event dismissal when Details IS open at first step: stays open until user closes Details.
    LaunchLog open_log;
    open_log.note_launch_started(10'000'000'000LL, "MPS");
    open_log.set_gpu_program_counts(2, 4);
    CHECK(open_log.stage(LaunchStageKey::gpu_programs).detail == "2 / 4");
    open_log.set_gpu_program_counts(4, 4);
    CHECK(open_log.stage(LaunchStageKey::gpu_programs).detail == "4 programs");
    open_log.set_details_open(true);
    open_log.note_first_step_arrived(12'400'000'000LL);
    CHECK(open_log.first_step_arrived());
    CHECK(open_log.should_show_content_bar());
    CHECK(open_log.should_show_details_dropdown());
    open_log.set_details_open(false);
    CHECK(open_log.content_bar_dismissed());
    CHECK_FALSE(open_log.should_show_content_bar());
    CHECK_FALSE(open_log.should_show_details_dropdown());
}

TEST_CASE("alive launch log: unsigned thread ID, first checkpoint, chunked polling, and bounds") {
    LaunchLog log;
    log.note_launch_started(10'000'000'000LL, "MPS");
    REQUIRE(log.ingest_tsv_line(
        "launch.torch_import.begin\tfirst_launch=1\t10200000000\t10200000000\t-1\t4201\t18446744073709551615"));
    CHECK(log.first_launch_scan_active());
    CHECK(log.stage(LaunchStageKey::python).state == LaunchStageState::done);
    CHECK(log.stage(LaunchStageKey::pytorch_import).state == LaunchStageState::active);

    // The first checkpoint closes the active stages even when the import end row is absent.
    REQUIRE(log.ingest_tsv_line(
        "launch.first_step\tstep=1\t15200000000\t15400000000\t1\t4201\t18446744073709551615"));
    CHECK(log.complete());
    CHECK_FALSE(log.first_launch_scan_active());
    CHECK(log.stage(LaunchStageKey::pytorch_import).state == LaunchStageState::done);
    CHECK(log.stage(LaunchStageKey::pytorch_import).label == "PyTorch import");
    CHECK(log.stage(LaunchStageKey::pytorch_import).detail == "verified (first launch)");
    CHECK(log.stage(LaunchStageKey::first_step).detail == "step 1");

    // A resumed checkpoint can have nonzero startup publications before it advances.
    LaunchLog direct_log;
    direct_log.note_launch_started(1'000'000'000LL, "CUDA");
    REQUIRE(direct_log.ingest_tsv_line("launch.device_warmup.begin\tcuda\t1200000000\t1200000000\t-1\t9\t9223372036854775808"));
    REQUIRE(direct_log.ingest_tsv_line("run.first_publish\tstep=8\t2200000000\t2300000000\t8\t9\t9223372036854775808"));
    REQUIRE(direct_log.ingest_tsv_line("run.step\tstep=8\t2300000000\t2400000000\t8\t9\t9223372036854775808"));
    CHECK_FALSE(direct_log.first_step_arrived());
    REQUIRE(direct_log.ingest_tsv_line("launch.first_step\tstep=9\t2400000000\t2500000000\t9\t9\t9223372036854775808"));
    CHECK(direct_log.stage(LaunchStageKey::python).state == LaunchStageState::done);
    CHECK(direct_log.stage(LaunchStageKey::device_warmup).state == LaunchStageState::done);
    CHECK(direct_log.stage(LaunchStageKey::first_step).state == LaunchStageState::done);

    // Chunked polling (> 64 KiB) across chunk boundaries + path switch resets offset.
    const fs::path tmp = fresh_test_dir("launch-log-chunked");
    const fs::path big_file = tmp / "big.tsv";
    const fs::path other_file = tmp / "other.tsv";
    std::string payload;
    payload.reserve(90 * 1024);
    for (int i = 0; i < 1500; ++i) {
        const std::int64_t t = 10'000'000'000LL + static_cast<std::int64_t>(i) * 1'000'000LL;
        payload += "run.cadence\tframe_" + std::to_string(i) + "\t" + std::to_string(t) + "\t" +
                   std::to_string(t + 500'000LL) + "\t" + std::to_string(i) +
                   "\t100\t18446744073709551615\n";
    }
    payload += "launch.first_step\tstep=1\t20000000000\t20100000000\t1\t100\t18446744073709551615\n";
    REQUIRE(payload.size() > 70 * 1024);
    write_bytes(big_file, payload);

    LaunchLog chunk_log;
    CHECK(chunk_log.poll_load_log_file(big_file.u8string()) == 1501);
    CHECK(chunk_log.complete());
    CHECK(chunk_log.file_offset() == payload.size());

    write_bytes(other_file, "launch.python\tready\t1000\t2000\t-1\t1\t18446744073709551615\n");
    CHECK(chunk_log.poll_load_log_file(other_file.u8string()) == 1);
    CHECK(chunk_log.file_offset() < payload.size());

    // One-decimal seconds formatting (0.1 s units everywhere) and bounds safety.
    CHECK(format_elapsed_seconds(-5.0) == "0.0 s");
    CHECK(format_elapsed_seconds(std::numeric_limits<double>::quiet_NaN()) == "0.0 s");
    CHECK(format_elapsed_seconds(std::numeric_limits<double>::infinity()) == "0.0 s");
    CHECK(format_elapsed_seconds(0.0) == "0.0 s");
    CHECK(format_elapsed_seconds(0.18) == "0.2 s");
    CHECK(format_elapsed_seconds(4.80) == "4.8 s");
    CHECK(format_elapsed_seconds(12.34) == "12.3 s");
    CHECK(format_elapsed_seconds(64.2) == "64.2 s");
    CHECK_FALSE(format_elapsed_seconds(1.0e300).empty());

    LaunchStageEntry entry;
    entry.state = LaunchStageState::done;
    entry.start_ns = std::numeric_limits<std::int64_t>::min();
    entry.end_ns = 1000;
    CHECK(entry.elapsed_seconds(0) > 0.0);
    entry.start_ns = 5000;
    entry.end_ns = 1000;
    CHECK(entry.elapsed_seconds(0) == doctest::Approx(0.0));
}
