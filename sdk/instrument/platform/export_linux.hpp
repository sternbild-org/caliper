namespace detail {
inline void* cu_lib_open() {
    return dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL);
}
inline void* cu_lib_sym(void* lib, const char* name) {
    return dlsym(lib, name);
}
inline constexpr auto kHandleType = CU_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR;
inline constexpr uint32_t kBridgeHandleType = CALIPER_ALLOC_HANDLE_OPAQUE_FD;
inline void close_os_handle(void* handle) {
    const int fd = static_cast<int>(reinterpret_cast<intptr_t>(handle));
    if (fd >= 0) ::close(fd);
}
inline void configure_export(CUmemAllocationProp&) {}  // File descriptors need no NT metadata.
inline bool export_handle(const CuVmmApi& api, CUmemGenericAllocationHandle mem, void*& handle) {
    // The driver writes an int. Convert it to the opaque bridge type after export.
    int fd = -1;
    if (api.cuMemExportToShareableHandle(&fd, mem, kHandleType, 0) != kCudaSuccess) return false;
    handle = reinterpret_cast<void*>(static_cast<intptr_t>(fd));
    return true;
}
}  // namespace detail
