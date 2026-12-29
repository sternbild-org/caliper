// The rule that starts the training of `mnist_train --mode attach`. The suite of the Caliper C++ sender has this case,
// because it has a WebSocket viewer (commands/native_examples.cmake).
#include "sending_support.h"
#include "test_viewer_helper.h"
#include "mnist/attach_rule.hpp"

// The expected rule of this system (mnist_attach_linux.cpp, mnist_attach_mac.cpp).
bool network_viewer_starts_training();

TEST_CASE("mnist_train attach mode starts for any macOS viewer and for a Linux local reader") {
    Run sess;
    caliper::LocalOptions lo;
    lo.write_session_file = false;
    sess.open_local(lo);
    caliper::ServeOptions so;
    so.port = 0;
    so.script = "attach_rule_test";
    sess.serve(so);
    CHECK_FALSE(mnist::attach_ready(sess));

    // VIEWS with a session confirms the attachment of a WebSocket viewer.
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views, [](const wire::Views& v) { return v.session.has_value(); }));
    REQUIRE(sess.attached() > 0);
    CHECK_FALSE(sess.local_attached());
    CHECK(mnist::attach_ready(sess) == network_viewer_starts_training());
    viewer.close();
    sess.close();
}
