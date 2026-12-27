#pragma once
#include <doctest/doctest.h>

#include <caliper/caliper.hpp>

#include "run_impl.h"
#include "caliper/live_net.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"

#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;
namespace wire = caliper_net::wire;
using caliper_net::Json;

void check_link_access(const std::filesystem::path& link_file);
