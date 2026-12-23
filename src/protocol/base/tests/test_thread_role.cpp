#include "protocol/base/thread_role.h"

#include "protocol/caliper_codes.gen.h"

#include <doctest/doctest.h>

#include <future>
#include <stdexcept>
#include <string>

namespace {

// An owner in the form that the header states.
class Tally {
public:
    void add(int value) {
        thread_.check();
        add_checked(value);
    }
    int total() const {
        thread_.check();
        return total_;
    }
#ifdef CALIPER_THREAD_ROLE_USE_WITHOUT_CHECK
    // The test caliper_thread_role_use_without_check compiles this file with the definition, and the compiler must
    // refuse this function. Without the definition the same file compiles with the same flags.
    int total_without_check() const { return total_; }
#endif

private:
    void add_checked(int value) CALIPER_REQUIRES(thread_) { total_ += value; }

    caliper_host::ThreadRole thread_;
    int total_ CALIPER_GUARDED_BY(thread_) = 0;
};

// The refusal that `call` gets on another thread, or an empty text.
template <typename Call>
std::string refusal_on_other_thread(Call call) {
    return std::async(std::launch::async, [&]() -> std::string {
        try {
            call();
        } catch (const std::logic_error& refusal) {
            return refusal.what();
        }
        return {};
    }).get();
}

}  // namespace

TEST_CASE("thread_role: the first call binds the thread, and another thread gets the refusal") {
    Tally tally;
    tally.add(2);
    CHECK(refusal_on_other_thread([&] { tally.add(40); }) == caliper_codes::kThreadNotOwner);
    CHECK(refusal_on_other_thread([&] { tally.total(); }) == caliper_codes::kThreadNotOwner);
    // The refused call changed nothing, and the owner continues.
    tally.add(3);
    CHECK(tally.total() == 5);
}

TEST_CASE("thread_role: the thread of the first call owns an object that another thread made") {
    Tally tally;
    CHECK(refusal_on_other_thread([&] { tally.add(1); }).empty());
    CHECK_THROWS_WITH_AS(tally.total(), caliper_codes::kThreadNotOwner, std::logic_error);
}
