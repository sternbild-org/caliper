// A failure in either file of a demo must preserve that file and leave no partial copy.
#include "cli/demo_receipt.h"
#include "cli/tests/demo_support.h"
#include "support/platform/test_proc_posix.h"

TEST_CASE("demo receipt: a late write failure leaves the old file alone") {
    TempDir dir("write-failure");
    DemoSpec demo;
    demo.id = "example";
    const auto env = dir.path / "env.sh";
    const auto receipt = dir.path / "demo.json";
    REQUIRE(DemoReceipt::write(dir.path, demo, "old", {}, false, nullptr));
    const auto old = slurp(receipt);
    const auto shell = slurp(env);
    REQUIRE_FALSE(shell.empty());
    std::string why;
    bool saved;
    SUBCASE("environment") {
        write_text(env, "old environment");
        {
            const caliper_test::FileSizeLimit limit(shell.size() - 1);
            saved = DemoReceipt::write(dir.path, demo, "new", {}, false, &why);
        }
        CHECK(why.starts_with("failed writing " + env.string()));
        CHECK(slurp(env) == "old environment");
    }
    SUBCASE("receipt") {
        // Permit the complete environment, then only a prefix of the new receipt.
        const std::string revision(shell.size(), 'a');
        {
            const caliper_test::FileSizeLimit limit(shell.size());
            saved = DemoReceipt::write(dir.path, demo, revision, {}, false, &why);
        }
        CHECK(why.starts_with("failed writing " + receipt.string()));
        CHECK(slurp(env) == shell);
    }
    CHECK_FALSE(saved);
    CHECK(slurp(receipt) == old);
    for (const auto& entry : fs::directory_iterator(dir.path))
        CHECK((entry.path() == env || entry.path() == receipt));
}
