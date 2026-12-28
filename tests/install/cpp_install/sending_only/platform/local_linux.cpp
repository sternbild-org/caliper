#include "local.h"

bool start_local(caliper::Session& sess) {
    caliper::LocalOptions local;
    local.write_session_file = false;
    sess.open_local(local);
    return sess.local_open() && !sess.local_session().empty() && sess.local_session_file().empty();
}

bool check_local(caliper::Session& sess) {
    sess.close_local();
    return !sess.local_open() && sess.serving();
}
