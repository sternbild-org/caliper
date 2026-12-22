#pragma once
#include <doctest/doctest.h>
#include "../support/gpu_skip.h"

#include "runtime/instrument_host/host_services.h"
#include "core/stores/export_service.h"
#include "../support/test_temp.h"
#include "runtime/renderer/host_renderer.h"

#include <caliper/caliper.hpp>
#include <caliper/fixture_host.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;
using namespace caliper_host;

namespace {

// This run's folder for the files the cases write (../support/test_temp.h), removed when
// the process exits.
struct ExportTmp {
    fs::path dir = caliper_test::unique_temp_path("caliper_export_tests");
    ~ExportTmp() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string tmp_path(const char* leaf) {
    static ExportTmp tmp;
    std::error_code ec;
    fs::create_directories(tmp.dir, ec);
    return (tmp.dir / leaf).string();
}

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

}  // namespace
