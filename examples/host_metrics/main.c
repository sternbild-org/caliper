/* The caller owns the core and waits for the job before it releases the run.
 * Return an error if the reader cannot recover all the loss samples. */
// --8<-- [start:example]
#include <caliper/embed.h>
#include <caliper/services/jobs_v1.h>
#include <caliper/services/metrics_v1_1.h>
#include <stdio.h>
#include <stdlib.h>

/* One value per step of the example run. */
enum { steps = 10 };

typedef struct WorkCtx {
    const CaliperMetricsV1* metrics;
    uint64_t run;
} WorkCtx;

static void log_job(void* user, const CaliperJobControl* ctl) {
    const WorkCtx* ctx = user;
    for (int i = 0; i < steps; ++i) {
        if (ctl->cancelled(ctl)) return;
        ctx->metrics->scalar(ctx->run, "train/loss", i, 1.0 / (i + 1));
        ctl->progress(ctl, (float)(i + 1) / steps, "log loss");
    }
}

static int read_count(const CaliperMetricsV1_1* reader, uint64_t run) {
    /* The decimal form of a uint64_t needs at most 20 digits. */
    const char query[] = "SELECT COUNT(*) FROM scalars WHERE run = %llu";
    char sql[sizeof query + 20];
    snprintf(sql, sizeof sql, query, (unsigned long long)run);
    struct ArrowArrayStream stream = {0};
    if (!reader->query(sql, &stream)) return 0;

    struct ArrowSchema schema = {0};
    int ok = stream.get_schema(&stream, &schema) == 0;
    if (schema.release) schema.release(&schema);

    int64_t count = -1;
    while (ok) {
        struct ArrowArray batch = {0};
        ok = stream.get_next(&stream, &batch) == 0;
        if (!batch.release) break;
        if (ok && batch.length) {
            const struct ArrowArray* column = batch.children[0];
            const int64_t* values = column->buffers[1];
            count = values[column->offset + batch.offset];
        }
        batch.release(&batch);
    }
    stream.release(&stream);
    if (ok) printf("logged scalars: %lld\n", (long long)count);
    return ok && count == steps;
}

int main(void) {
    CaliperCoreDesc desc = { .struct_size = sizeof desc };
    desc.data_dir = getenv("CALIPER_DATA_DIR");
    if (!desc.data_dir) desc.data_dir = "./embed-service-data";
    CaliperCore* core = caliper_core_create(&desc);
    if (!core) return 1;

    const CaliperMetricsV1* metrics = caliper_core_get_service(core, CALIPER_METRICS_V1);
    const CaliperMetricsV1_1* reader = caliper_core_get_service(core, CALIPER_METRICS_V1_1);
    const CaliperJobsV1* jobs = caliper_core_get_service(core, CALIPER_JOBS_V1);
    int ok = 0;
    if (metrics && reader && jobs) {
        uint64_t run = metrics->begin_run("embed-demo", "run-1");
        if (run) {
            WorkCtx ctx = { metrics, run };
            uint64_t job = jobs->submit("log-scalars", log_job, &ctx);
            while (job && jobs->is_running(job)) { }
            metrics->end_run(run);
            ok = job && read_count(reader, run);
        }
    }
    caliper_core_shutdown(core);
    return ok ? 0 : 1;
}
// --8<-- [end:example]
