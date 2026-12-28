// A skip (support/gpu_skip.h) and a doctest message print the text of a char pointer.
#include "support/gpu_skip.h"

#include <string>
#include <vector>

namespace {

std::vector<std::string>& messages() {
    static std::vector<std::string> texts;
    return texts;
}

// Keeps the text that doctest gives to its reporters.
struct MessageListener : caliper_test::CaseCounter {
    using CaseCounter::CaseCounter;
    void test_case_start(const doctest::TestCaseData&) override {}
    void log_message(const doctest::MessageData& message) override { messages().emplace_back(message.m_string.c_str()); }
};
REGISTER_LISTENER("gpu_skip_messages", 0, MessageListener);

} // namespace

TEST_CASE("a skip prints the text of its reason") {
    const char* const pointer = "a pointer";
    const std::string text = "a string";

    messages().clear();
    [] { CALIPER_SKIP_NO_GPU("a literal"); }();
    [&] { CALIPER_SKIP_NO_GPU(pointer); }();
    [&] { CALIPER_SKIP_NO_GPU(text); }();
    [&] { CALIPER_SKIP_NO_GPU("no device: " << pointer << ", code " << 7); }();
    [&] { CALIPER_SKIP_NOT_APPLICABLE(pointer); }();
    [&] { CALIPER_SKIP_NOT_APPLICABLE("no adapter: " << pointer); }();
    const std::vector<std::string> printed = messages();

    // These skips are the subject of the test, thus the program must not report them.
    const int no_gpu = caliper_test::skipped_no_gpu().exchange(0);
    const int not_applicable = caliper_test::skipped_not_applicable().exchange(0);
    CHECK(no_gpu == 4);
    CHECK(not_applicable == 2);

    REQUIRE(printed.size() == 6);
    CHECK(printed[0] == "a literal — skipping");
    CHECK(printed[1] == "a pointer — skipping");
    CHECK(printed[2] == "a string — skipping");
    CHECK(printed[3] == "no device: a pointer, code 7 — skipping");
    CHECK(printed[4] == "a pointer — not applicable here, skipping");
    CHECK(printed[5] == "no adapter: a pointer — not applicable here, skipping");
}

TEST_CASE("a message prints the text of a char pointer") {
    char changeable[] = "changeable";
    char* const pointer = changeable;
    const char* const none = nullptr;

    messages().clear();
    MESSAGE(pointer);
    MESSAGE("after a comma: ", pointer);
    MESSAGE(none);
    const std::vector<std::string> printed = messages();

    REQUIRE(printed.size() == 3);
    CHECK(printed[0] == "changeable");
    CHECK(printed[1] == "after a comma: changeable");
    CHECK(printed[2] == "nullptr");
}
