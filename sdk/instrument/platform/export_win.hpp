namespace detail {
inline void* cu_lib_open() {
    return reinterpret_cast<void*>(LoadLibraryA("nvcuda.dll"));
}
inline void* cu_lib_sym(void* lib, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
}
inline constexpr auto kHandleType = CU_MEM_HANDLE_TYPE_WIN32;
inline constexpr uint32_t kBridgeHandleType = CALIPER_ALLOC_HANDLE_OPAQUE_WIN32;
inline void close_os_handle(void* handle) {
    if (handle) CloseHandle(reinterpret_cast<HANDLE>(handle));
}
inline void configure_export(CUmemAllocationProp& prop) {
    // Hardware finding (RTX 500 Ada, driver 596.47): cuMemCreate REJECTS a
    // WIN32-shareable request with null win32HandleMetaData
    // (CUDA_ERROR_INVALID_VALUE). An exportable NT handle needs
    // SECURITY_ATTRIBUTES (the CUDA memMapIPCDrv sample's precedent); the
    // default descriptor is enough for same-user DuplicateHandle import.
    static SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
    prop.win32HandleMetaData = &sa;
}
inline bool export_handle(const CuVmmApi& api, CUmemGenericAllocationHandle mem, void*& handle) {
    return api.cuMemExportToShareableHandle(&handle, mem, kHandleType, 0) == kCudaSuccess;
}
}  // namespace detail
