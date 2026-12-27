// A second host writes the requested schema. Its exit reports the result
// to the test that owns the data folder.
#include "runtime/instrument_host/instrument_loader.h"

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    return caliper_host::raise_data_schema_stamp(argv[1], std::stoul(argv[2])) ? 0 : 1;
}
