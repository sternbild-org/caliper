// A host program that ends with a live core. test_core_exit.cpp starts it with a data folder. It
// writes to each store and returns 7 from main without caliper_core_shutdown.
#include <caliper/embed.h>
#include <caliper/services/artifacts_v1.h>
#include <caliper/services/data_v1.h>
#include <caliper/services/metrics_v1.h>

#include <string>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    CaliperCoreDesc desc{};
    desc.struct_size = sizeof desc;
    desc.data_dir = argv[1];
    CaliperCore* core = caliper_core_create(&desc);
    if (!core) return 2;

    auto* metrics = static_cast<const CaliperMetricsV1*>(caliper_core_get_service(core, "caliper.metrics.v1"));
    const uint64_t run = metrics->begin_run("exit", "live core");
    if (!run) return 3;
    metrics->scalar(run, "loss", 1, 0.5);

    auto* artifacts = static_cast<const CaliperArtifactsV1*>(caliper_core_get_service(core, "caliper.artifacts.v1"));
    char digest[65];
    if (!artifacts->put("weights", "abc", 3, run, digest)) return 4;

    auto* data = static_cast<const CaliperDataV1*>(caliper_core_get_service(core, "caliper.data.v1"));
    if (!data->register_dataset("points", (std::string(argv[1]) + "/points.csv").c_str())) return 5;
    return 7;
}
