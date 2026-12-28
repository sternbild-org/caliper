// Copy the control values before the network thread publishes them.
#include "runtime/live/live_net_control_decode.h"

#include "caliper/live_net.h"
#include "runtime/live/live_net_source_internal.h"

#include <cstdint>
#include <utility>

namespace caliper_live {

namespace wire = caliper_net::wire;
using caliper_net::Json;

Controls decode_control_values(const wire::Controls& c) {
    Controls out;
    out.run_state = str_or(c.run.find("state"), CALIPER_NET_RUN_NONE);
    uint64_t u = 0;
    if (const Json* st = c.run.find("step"); st && st->get_u64(&u)) {
        out.has_step = true;
        out.step = u;
    }
    if (const Json* sl = c.run.find("steps_left"); sl && sl->get_u64(&u)) out.steps_left = u;
    for (const Json& p : c.params.items()) {
        ControlParam cp;
        cp.name = str_or(p.find("name"), "");
        cp.type = str_or(p.find("type"), "");
        cp.help = str_or(p.find("help"), "");
        if (const Json* v = p.find("value")) cp.value = *v;
        if (const Json* v = p.find("pending")) cp.pending = *v;
        if (const Json* v = p.find("min"); v && v->is_number()) {
            cp.has_min = true;
            cp.min = v->as_double();
        }
        if (const Json* v = p.find("max"); v && v->is_number()) {
            cp.has_max = true;
            cp.max = v->as_double();
        }
        if (const Json* v = p.find("log"); v && v->is_bool()) cp.log = v->as_bool();
        if (const Json* ch = p.find("choices"); ch && ch->is_array())
            for (const Json& x : ch->items())
                if (x.is_string()) cp.choices.push_back(x.as_string());
        out.params.push_back(std::move(cp));
    }
    for (const Json& a : c.actions.items()) {
        ControlAction ca;
        ca.name = str_or(a.find("name"), "");
        ca.help = str_or(a.find("help"), "");
        if (const Json* v = a.find("running"); v && v->is_bool()) ca.running = v->as_bool();
        if (const Json* v = a.find("queued"); v && v->is_bool()) ca.queued = v->as_bool();
        out.actions.push_back(std::move(ca));
    }
    out.interventions = c.interventions;
    return out;
}

}  // namespace caliper_live
