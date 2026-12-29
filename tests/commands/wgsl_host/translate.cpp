// Translate each compute entry through the public C interface. This process
// owns each module, writes its text and binding sizes, and fails on any error
// but one: an entry whose SPIR-V the library refuses gets no .spv file.
#include "compute/wgsl/include/caliper/wgsl.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    const std::string source(std::istreambuf_iterator<char>(std::cin), {});
    caliper_wgsl_error error{};
    auto check = [&](caliper_wgsl_status status) {
        if (status == CALIPER_WGSL_OK) return;
        std::cerr << argv[1] << ":" << error.line << ":" << error.column << " "
                  << (error.report ? error.report : "Reflection failed.") << "\n";
        std::exit(1);
    };
    caliper_wgsl_module* module = nullptr;
    caliper_wgsl_options options{};
    caliper_wgsl_options_init(&options);
    // List all passes together. Compute uses no vertex buffers, so only
    // the Metal sizes buffer reserves a slot in the 31-slot table.
    options.metal_vertex_buffer_base = 31;
    check(caliper_wgsl_module_create(source.data(), source.size(), &options, &module, &error));
    for (size_t i = 0; i < caliper_wgsl_module_entry_point_count(module); ++i) {
        caliper_wgsl_entry_point entry{};
        check(caliper_wgsl_module_entry_point(module, i, &entry));
        if (entry.stage != CALIPER_WGSL_STAGE_COMPUTE) continue;
        options.entry_point = entry.name;
        caliper_wgsl_module* single = nullptr;
        check(caliper_wgsl_module_create(source.data(), source.size(), &options, &single, &error));
        caliper_wgsl_buffer text{};
        check(caliper_wgsl_translate_cuda(single, entry.name, &text, &error));
        if (text.data[text.size] != 0) return 1;
        const auto name = std::string(argv[1]) + "." + entry.name;
        std::ofstream file(name + ".cu");
        file.write(reinterpret_cast<char*>(text.data), text.size);
        file.close();
        if (!file) return 1;
        caliper_wgsl_buffer spirv{};
        if (caliper_wgsl_translate_spirv(single, entry.name, CALIPER_WGSL_STAGE_COMPUTE, &spirv, nullptr) == CALIPER_WGSL_OK)
            std::ofstream(name + ".spv", std::ios::binary).write(reinterpret_cast<char*>(spirv.data), spirv.size);
        std::cout << name;
        for (auto n : entry.workgroup_size) std::cout << ' ' << n;
        for (size_t j = 0; j < caliper_wgsl_module_binding_count(single); ++j) {
            caliper_wgsl_binding b{};
            check(caliper_wgsl_module_binding(single, j, &b));
            const char kind = b.kind == CALIPER_WGSL_BINDING_UNIFORM_BUFFER ? 'u' :
                              b.access & CALIPER_WGSL_ACCESS_WRITE ? 'w' : 'r';
            std::cout << ' ' << kind << b.size;
        }
        std::cout << '\n';
        caliper_wgsl_buffer_free(&text);
        caliper_wgsl_buffer_free(&spirv);
        caliper_wgsl_module_destroy(single);
    }
    caliper_wgsl_module_destroy(module);
}
