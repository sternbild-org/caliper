# The Metal backend shares IOSurface handles and owns Cocoa objects with ARC.
target_sources(caliper-instrument-host PRIVATE ${_surface_dir}/platform/child_mac.mm)
target_sources(caliper_shared_surface PRIVATE ${_surface_dir}/platform/shared_surface_mac.mm)
target_sources(caliper_surface PRIVATE ${_surface_dir}/platform/surface_mac.mm)
target_link_libraries(caliper_shared_surface PUBLIC "-framework IOSurface" "-framework Foundation")
foreach(target caliper-instrument-host caliper_shared_surface caliper_surface)
    target_compile_options(${target} PRIVATE -fobjc-arc)
endforeach()
