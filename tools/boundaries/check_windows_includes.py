#!/usr/bin/env python3
"""Check on macOS that the code the Windows lane compiles reaches no macOS-only or POSIX-only header.

    python3 tools/boundaries/check_windows_includes.py --build cmake-build-release [--list] [--keep <folder>] [unit...]

It preprocesses every first-party C and C++ translation unit that the Windows
lane of the Build workflow compiles, as clang would for MSVC
(-target x86_64-pc-windows-msvc, so _WIN32, _WIN64 and _MSC_VER are defined
and __APPLE__ is not), with none of the macOS SDK's or the toolchain's headers
reachable (-nostdinc). Each header comes instead from a folder of stand-ins
that this script writes:

- the C++ standard library, the C library and the CRT headers that MSVC
  ships (sys/stat.h, fcntl.h, io.h, process.h, ...), as empty files;
- the Windows SDK headers that the code includes (windows.h, winsock2.h, ...),
  as empty files, and the headers the Windows build generates or fetches
  (volk, the Vulkan headers, the SPIR-V headers, and zlib, which the core
  build provides there), as empty files;
- the headers of CPython that nanobind includes, as empty files with the
  version of the language, because the Mac's own pyconfig.h describes a Mac;
- every macOS-only or POSIX-only header that MSVC lacks (unistd.h, libproc.h,
  pthread.h, dlfcn.h, sys/mman.h, sys/socket.h, mach/..., ...), as a file
  whose only line is an #error.

So an include of such a header on the Windows path fails here as it fails
with MSVC, with the chain of includes that reached it. A header in none of
these lists stops its translation unit with "file not found", which is
reported too. Then it scans what each first-party file contributes to the
preprocessed output, on the Windows path only, for identifiers that MSVC's
headers do not declare although the headers exist (sigaction, kill, SIGKILL,
O_CLOEXEC, S_ISDIR, clock_gettime, M_PI without _USE_MATH_DEFINES, ...) and
for GCC and Clang extensions MSVC does not have (__attribute__, __builtin_*,
__atomic_*). A function that the first-party code of the unit declares itself,
such as the member Server::poll(int), is not the POSIX function of that name.

The translation units are those of the macOS build's compile_commands.json,
minus the macOS-only ones and plus the Windows-only ones, as CMakeLists.txt,
tests/CMakeLists.txt and the instrument folders choose them (WINDOWS_ONLY and
MACOS_ONLY below), and the instruments that tools/package/build_instruments_against_sdk.sh
builds in the Windows lane. It needs a macOS build configured with libtorch
and the tests (the release preset). It cannot see a type error, an overload that
differs, a missing declaration in a Windows header, a link error or anything
the C++ standard library headers decide, since every one of those headers is
empty here; MSVC itself is the check for those. The exit code is 1 when
anything is found.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# ---- which translation units the Windows lane compiles --------------------------------------
# macOS-only translation units of the macOS build (if(APPLE), if(NOT WIN32) and the
# live-session filter of CMakeLists.txt; the live and socket tests of tests/CMakeLists.txt).
MACOS_ONLY = {
    # The Mac instrument session transfers a private socket over its inherited descriptor.
    "tests/commands/test_service_proxies.cpp",
    # The POSIX client maps shared memory. Windows builds live_unsupported.cpp.
    "src/compute/live/live_client.cpp",
    "src/compute/live/discovery.cpp",
    "src/compute/live/live_reader_control.cpp",
    "src/compute/live/live_run.cpp",
    "src/compute/live/live_run_reclamation.cpp",
    "src/compute/live/live_socket.cpp",
    "src/compute/live/live_stream_discovery.cpp",
    "src/compute/live/live_view_mapping.cpp",
    "src/compute/live/live_view_segment_check.cpp",
    "src/compute/live/shared_source.cpp",
    "src/compute/live/tests/test_discovery.cpp",
    "src/compute/live/tests/test_live_posix.cpp",
    "src/compute/live/tests/test_live_reader_control.cpp",
    "src/compute/live/tests/test_live_run_reclamation.cpp",
    "src/compute/live/tests/test_live_stream_discovery.cpp",
    "src/compute/live/tests/test_live_view_mapping.cpp",
    "src/compute/live/tests/test_live_view_segment_check.cpp",
    "src/compute/live/tests/test_shared_source.cpp",
    "src/runtime/live/live_core.cpp",
    "src/runtime/live/live_attach.cpp",
    # The Windows job uses the release preset without Python bindings.
    "sdk/python/src/_live.cpp",
    "sdk/python/src/_netio.cpp",
    # The sidecar fixtures and the run controls require POSIX.
    "tests/commands/conformance_main.cpp",
    "tests/commands/test_inline_chat_e2e.cpp",
    "tests/commands/test_run_controls.cpp",
    "tests/interface/test_live.cpp",
    "tests/interface/test_live_controls.cpp",
    "tests/interface/test_live_net.cpp",
    "tests/interface/test_live_views.cpp",
    "sdk/cpp/tests/test_cpp_producer.cpp",
}
# Translation units the Windows lane does not compile because the builder is off
# there: CALIPER_WITH_BUILDER defaults to OFF on Windows (CMakeLists.txt), and
# these folders and files are built only with it. Their POSIX code (process
# spawning, sockets, the macOS Keychain) is ported when the builder comes to
# Windows; design/windows-parity.md lists what that takes. A path that ends in
# "/" excludes a folder.
OFF_ON_WINDOWS = (
    "src/core/blueprint/",
    "src/core/catalog/",
    "src/core/commands/",
    "src/core/loaders/",
    "src/core/operators/",
    "src/core/platform/time_posix.cpp",
    "src/core/platform/file_time_mac.cpp",
    "src/core/platform/child_process_posix.cpp",
    "src/core/platform/child_process_win.cpp",
    "src/core/platform/fd_io_posix.cpp",
    "src/core/platform/subprocess_posix.cpp",
    "src/core/platform/spawn_mac.cpp",
    "src/core/platform/pipe_mac.cpp",
    "src/core/platform/tests/test_subprocess.cpp",
    "src/core/session/",
    "src/core/text/",
    "src/compute/programs/",
    "src/agent/",
    "src/app/builder/",
    "src/runtime/blueprint_runtime/",
    "src/runtime/catalog_providers/",
    "src/core/runner/",   # the model runner (design/hosted-runs.md); its Windows process code is untested
    "src/app/api/session_gateway.cpp",
    "tests/support/builder/test_main.cpp",
    "tests/support/live_attention_producer.cpp",
    "tests/commands/test_api_commands.cpp",
    "tests/commands/test_command_claims.cpp",
    "tests/commands/test_job_events.cpp",
    "tests/interface/test_app_live.cpp",
    "tests/interface/test_app_route.cpp",
    "tests/commands/test_app_session.cpp",
    "tests/commands/test_blueprint_instrument_session.cpp",
)


def off_on_windows(rel: str) -> bool:
    # The app builds its stubs and the agent platform tests use the key store
    # and the digest even when the builder is off.
    if rel in {
        "src/core/workspace/workspace_files.cpp",
        "src/core/commands/sha256.cpp",
        "src/agent/sidecar/key_store.cpp",
        "src/app/builder/demo_files.cpp",
        "src/app/builder/app_providers.cpp",
        "src/app/builder/app_session.cpp",
        "src/app/builder/approval_cards.cpp",
        "src/app/builder/blueprint_page.cpp",
        "src/app/builder/chat_pane.cpp",
        "src/app/builder/demo_navigation.cpp",
        "src/app/builder/instrument_actions.cpp",
    }:
        return False
    return any(rel == p or (p.endswith("/") and rel.startswith(p)) for p in OFF_ON_WINDOWS)


# Windows-only translation units, each with the macOS translation unit whose
# include paths and definitions it shares (its target's).
WINDOWS_ONLY = {
    "src/agent/acp/platform/channel_win.cpp": "src/agent/acp/platform/channel_posix.cpp",
    "src/agent/acp/tests/platform/test_spawn_win.cpp": "src/agent/acp/tests/platform/test_jsonrpc_posix.cpp",
    "src/agent/sidecar/platform/store_unsupported.cpp": "src/agent/sidecar/key_store.cpp",
    "src/agent/sidecar/tests/platform/test_store_unsupported.cpp": "src/agent/sidecar/tests/test_key_store.cpp",
    "src/core/platform/subprocess_win.cpp": "src/core/platform/subprocess.cpp",
    "src/compute/device/cuda/tests/stream.cpp": "src/compute/device/tests/conformance.cpp",
    "src/runtime/renderer/platform/backend_win.cpp": "src/runtime/renderer/platform/backend_mac.cpp",
    "src/runtime/instrument_process/platform/surface_unsupported.cpp": "src/app/main.cpp",
    "src/cli/platform/tools_win.cpp": "src/cli/platform/tools_posix.cpp",
    "src/app/alive/platform/device_names_desktop.cpp": "src/app/alive/platform/device_names_mac.cpp",
    "src/app/api/platform/startup_win.cpp": "src/app/api/platform/startup_posix.cpp",
    "src/app/pages/platform/recent_lock_win.cpp": "src/app/pages/platform/recent_lock_posix.cpp",
    "src/app/pages/tests/platform/test_recent_win.cpp": "src/app/pages/tests/platform/test_recent_posix.cpp",
    "src/app/platform/background_process_other.cpp": "src/app/platform/background_process_mac.mm",
    "src/app/platform/browser_other.cpp": "src/app/platform/browser_mac.cpp",
    "src/app/platform/desktop_other.cpp": "src/app/platform/desktop_mac.cpp",
    "src/app/platform/login_shell_env_other.cpp": "src/app/platform/login_shell_env_mac.cpp",
    "src/app/platform/shortcuts_desktop.cpp": "src/app/platform/shortcuts_mac.cpp",
    "src/app/platform/tests/test_login_shell_env_other.cpp": "src/app/platform/tests/test_login_shell_env_mac.cpp",
    "src/app/shell/tests/platform/installed_handler_win.cpp": "src/app/shell/tests/platform/installed_handler_posix.cpp",
    "sdk/cpp/src/platform/local_shm_win.cpp": "sdk/cpp/src/platform/local_shm_mac.cpp",
    "sdk/cpp/src/platform/producer_unsupported.cpp": "sdk/cpp/src/platform/producer_mac.cpp",
    "sdk/cpp/src/platform/run_link_win.cpp": "sdk/cpp/src/platform/run_link_posix.cpp",
    "sdk/cpp/tests/platform/test_embed_win.cpp": "sdk/cpp/tests/platform/test_embed_mac.cpp",
    "sdk/cpp/tests/platform/test_sending_win.cpp": "sdk/cpp/tests/platform/test_sending_mac.cpp",
    "sdk/cpp/tests/platform/torch_audio_win.cpp": "sdk/cpp/tests/platform/torch_audio_mac.cpp",
    "examples/mnist/platform/attach_other.cpp": "examples/mnist/platform/attach_mac.cpp",
    "examples/mnist/platform/local_win.cpp": "examples/mnist/platform/local_posix.cpp",
    "tests/commands/platform/blueprint_links_win.cpp": "tests/commands/platform/blueprint_links_posix.cpp",
    "tests/interface/platform/load_win.cpp": "tests/interface/platform/load_posix.cpp",
    "tests/interface/platform/test_embed_linux_win.cpp": "tests/interface/platform/test_embed_mac.cpp",
    "tests/interface/platform/stderr_win.cpp": "tests/interface/platform/stderr_posix.cpp",
    "tests/interface/platform/test_export_win.cpp": "tests/interface/test_export.cpp",
    "tests/support/platform/child_win.cpp": "tests/support/platform/child_posix.cpp",
    "tests/support/platform/stacks_win.cpp": "tests/support/platform/stacks_mac.cpp",
    "tests/support/platform/reference_other.cpp": "tests/support/platform/reference_mac.cpp",
    "tests/interface/gfx/platform/dock_linux_win.cpp": "tests/support/gfx/gfx_main.cpp",
    "tests/interface/gfx/platform/gfx_tensor_bridge_linux_win.cpp": "tests/support/gfx/gfx_main.cpp",
    "tests/interface/gfx/platform/test_buffer_path_win.cpp": "tests/support/gfx/gfx_main.cpp",
    "tests/interface/gfx/platform/test_import_linux_win.cpp": "tests/support/gfx/gfx_main.cpp",
    "tests/support/gfx/platform/cuda_block_win.cpp": "tests/support/gfx/gfx_main.cpp",
    "src/runtime/ui/platform/symbol_face_none.cpp": "src/runtime/ui/platform/symbol_face_mac.cpp",
    "src/core/platform/crash_guard_win.cpp": "src/core/platform/crash_guard_posix.cpp",
    "src/core/platform/signal_handler_win.cpp": "src/core/platform/signal_handler_posix.cpp",
    "src/core/platform/mouse_latency_unsupported.cpp": "src/runtime/instrument_host/instrument_loader.cpp",
    "src/core/platform/tests/test_device_cuda.cpp": "src/core/platform/tests/test_device_mac.cpp",
    "tests/commands/platform/test_guard_win.cpp": "tests/commands/platform/test_guard_posix.cpp",
    "src/core/stores/platform/query_files_win.cpp": "src/core/stores/platform/query_files_posix.cpp",
    "src/core/workspace/platform/files_win.cpp": "src/core/workspace/platform/files_posix.cpp",
    "src/compute/device/cuda/platform/host_pages_win.cpp": "src/compute/gfx/core.cpp",
    "src/compute/device/cuda/tests/platform/test_cuda_storage_win.cpp": "src/compute/producer/tests/test_producer.cpp",
    "src/protocol/net/platform/decimal_win.cpp": "src/protocol/net/platform/decimal_posix.cpp",
    "src/protocol/net/platform/discovery_win.cpp": "src/protocol/net/platform/discovery_posix.cpp",
    "src/compute/device/cuda/platform/driver_win.cpp": "src/protocol/platform/memory_mac.cpp",
    "src/protocol/platform/clock_standard.cpp": "src/protocol/platform/clock_mac.cpp",
    "src/protocol/platform/memory_win.cpp": "src/protocol/platform/memory_mac.cpp",
    "src/protocol/platform/paths_win.cpp": "src/protocol/platform/paths_mac.cpp",
    "src/protocol/platform/process_win.cpp": "src/protocol/platform/process_posix.cpp",
    "src/protocol/platform/random_win.cpp": "src/protocol/platform/random_mac.cpp",
    "src/core/platform/feed_provider_win.cpp": "src/runtime/instrument_host/instrument_loader.cpp",
    "src/runtime/instrument_host/platform/loader_win.cpp": "src/runtime/instrument_host/platform/loader_posix.cpp",
    "src/runtime/instrument_host/tests/platform/open_stamp_win.cpp": "src/runtime/instrument_host/tests/platform/open_stamp_posix.cpp",
    "src/compute/device/host/platform/segment_win.cpp": "src/compute/device/host/host.cpp",
    "src/compute/device/cuda/cuda.cpp": "src/compute/device/host/host.cpp",
    "src/compute/device/cuda/cuda_driver.cpp": "src/compute/device/host/host.cpp",
    "src/compute/device/cuda/cuda_storage.cpp": "src/compute/device/host/host.cpp",
    "src/compute/device/cuda/platform/interop_win.cpp": "src/compute/device/host/host.cpp",
    "src/compute/gfx/platform/vulkan_win32.cpp": "src/compute/gfx/core.cpp",
    "src/compute/device/cuda/tests/test_cuda_storage.cpp": "src/compute/producer/tests/test_producer.cpp",
    "src/runtime/live/live_unsupported.cpp": "src/runtime/live/live_controls.cpp",
    "src/runtime/renderer/platform/vulkan_renderer_win.cpp": "src/runtime/embed/core_lifecycle.cpp",
    "examples/embed_host/main_win32.cpp": "tests/interface/test_embed.cpp",
    # Both fixtures use doctest, the SDK fixture host and the full UI stack.
    "tests/install/sdk_install_probe/probe.cpp": "tests/interface/test_ui_recovery.cpp",
}
# tests/install/sdk_install_probe/no_embed/no_embed.cpp is left out: it is built to fail
# (an instrument that includes <caliper/embed.h> must not compile).
# An instrument gets the SDK, UI-stack and export definitions of examples/hello_world.
INSTRUMENT_DONORS = ["examples/hello_world/hello_world.cpp"]
# Standalone example instruments checked in addition to any already in compile_commands.json.
EXAMPLE_INSTRUMENTS = ("examples/hello_world", "examples/mnist")
EXTRA_DEFINES = ["WIN32", "_WINDOWS", "_MBCS", "VK_USE_PLATFORM_WIN32_KHR", "IMGUI_IMPL_VULKAN_USE_VOLK"]
# Definitions that the CMake files set only for macOS.
MACOS_DEFINES = {"CALIPER_HAVE_METAL", "CALIPER_CPP_LOCAL_MAPPING", "CALIPER_CPP_PRODUCER_DYLIB",
                 "CALIPER_CPP_ARC4RANDOM", "MA_NO_RUNTIME_LINKING"}

# ---- the stand-in headers -----------------------------------------------------------------
CXX_STD = """algorithm any array atomic barrier bit bitset charconv chrono codecvt compare complex
concepts condition_variable coroutine deque exception execution expected filesystem format
forward_list fstream functional future initializer_list iomanip ios iosfwd iostream istream
iterator latch limits list locale map memory memory_resource mutex new numbers numeric optional
ostream print queue random ranges ratio regex scoped_allocator semaphore set shared_mutex
source_location span spanstream sstream stack stacktrace stdexcept stop_token streambuf string
string_view strstream syncstream system_error thread tuple type_traits typeindex typeinfo
unordered_map unordered_set utility valarray variant vector version cassert cctype cerrno cfenv
cfloat cinttypes ciso646 climits clocale cmath csetjmp csignal cstdarg cstdbool cstddef cstdint
cstdio cstdlib cstring ctgmath ctime cuchar cwchar cwctype""".split()
# The C library and the CRT headers MSVC ships, POSIX-like ones included.
C_AND_CRT = """assert.h complex.h ctype.h errno.h fenv.h float.h inttypes.h iso646.h limits.h locale.h
math.h setjmp.h signal.h stdalign.h stdarg.h stdatomic.h stdbool.h stddef.h stdint.h stdio.h
stdlib.h stdnoreturn.h string.h tgmath.h threads.h time.h uchar.h wchar.h wctype.h
io.h direct.h process.h fcntl.h share.h malloc.h memory.h search.h conio.h crtdbg.h dos.h
excpt.h eh.h new.h tchar.h mbstring.h mbctype.h sys/stat.h sys/types.h sys/timeb.h sys/utime.h
sys/locking.h intrin.h immintrin.h xmmintrin.h emmintrin.h pmmintrin.h tmmintrin.h smmintrin.h
nmmintrin.h wmmintrin.h ammintrin.h mmintrin.h""".split()
# Windows SDK headers the code includes; add a name here when a Windows file needs one.
WINDOWS_SDK = """windows.h winsock2.h ws2tcpip.h mswsock.h afunix.h iphlpapi.h shlobj.h shlwapi.h
knownfolders.h objbase.h combaseapi.h psapi.h tlhelp32.h dbghelp.h powrprof.h winternl.h ntstatus.h
pdh.h pdhmsg.h wbemidl.h comdef.h comutil.h oleauto.h shellapi.h commdlg.h winreg.h synchapi.h
processthreadsapi.h sysinfoapi.h winbase.h windef.h winuser.h wingdi.h wincrypt.h bcrypt.h sddl.h
aclapi.h userenv.h intsafe.h mmsystem.h timeapi.h dwmapi.h shellscalingapi.h versionhelpers.h
winioctl.h setupapi.h devguid.h cfgmgr32.h initguid.h dxgi.h dxgi1_2.h dxgi1_4.h dxgi1_6.h
d3d11.h d3d12.h wrl.h wrl/client.h unknwn.h objidl.h propidl.h rpc.h rpcndr.h guiddef.h
specstrings.h sal.h winerror.h winnt.h minwindef.h basetsd.h errhandlingapi.h fileapi.h handleapi.h
heapapi.h libloaderapi.h memoryapi.h namedpipeapi.h profileapi.h securitybaseapi.h stringapiset.h
GL/gl.h GL/glu.h powerbase.h windowsx.h""".split()
# Headers the Windows build generates or fetches (FetchContent volk and Vulkan-Headers, glslang
# SPIR-V headers, the PTX header) and that the macOS build does not have.
WINDOWS_GENERATED = """volk.h vulkan/vulkan.h vulkan/vulkan_core.h vulkan/vulkan_win32.h
vulkan/vk_platform.h colormap_spv.h cmap_direct_ptx.h
zlib.h""".split()   # zlib.h: the core build provides zlib on Windows (ZLIB::ZLIB)
# The CPython headers that nanobind includes.
PYTHON = "Python.h frameobject.h pythread.h datetime.h".split()
# macOS-only or POSIX-only headers that MSVC lacks.
POISON = """unistd.h libproc.h pthread.h sched.h semaphore.h dlfcn.h spawn.h poll.h netdb.h dirent.h
libgen.h pwd.h grp.h termios.h execinfo.h xlocale.h crt_externs.h copyfile.h strings.h fnmatch.h
glob.h syslog.h ucontext.h ifaddrs.h iconv.h langinfo.h utime.h
sys/mman.h sys/socket.h sys/sysctl.h sys/time.h sys/wait.h sys/un.h sys/ioctl.h sys/select.h
sys/event.h sys/param.h sys/resource.h sys/uio.h sys/file.h sys/utsname.h sys/xattr.h sys/attr.h
sys/clonefile.h sys/sem.h sys/shm.h sys/ipc.h sys/statvfs.h sys/mount.h sys/times.h sys/ptrace.h
sys/sysctl.h sys/kern_control.h sys/proc_info.h netinet/in.h netinet/tcp.h arpa/inet.h net/if.h
mach/mach.h mach/mach_time.h mach/mach_init.h mach/mach_host.h mach/task.h mach/task_info.h
mach/vm_map.h mach/vm_statistics.h mach/thread_act.h mach/semaphore.h mach-o/dyld.h
os/log.h os/lock.h os/signpost.h os/proc.h os/object.h dispatch/dispatch.h objc/objc.h
objc/runtime.h objc/message.h CoreFoundation/CoreFoundation.h Foundation/Foundation.h
AppKit/AppKit.h Cocoa/Cocoa.h Metal/Metal.h MetalKit/MetalKit.h QuartzCore/QuartzCore.h
QuartzCore/CAMetalLayer.h IOSurface/IOSurface.h IOSurface/IOSurfaceRef.h IOKit/IOKitLib.h
IOKit/ps/IOPowerSources.h CoreVideo/CoreVideo.h CoreGraphics/CoreGraphics.h Accelerate/Accelerate.h
TargetConditionals.h Availability.h AvailabilityMacros.h malloc/malloc.h libkern/OSAtomic.h
simd/simd.h arm_neon.h""".split()

# Identifiers that MSVC's headers do not declare, or extensions it does not have.
SUSPECT = """sigaction sigemptyset sigaddset sigprocmask pthread_sigmask kill killpg SIGKILL SIGHUP
SIGPIPE SIGUSR1 SIGUSR2 SIGCHLD SIGALRM SIGQUIT SA_RESTART SA_SIGINFO O_CLOEXEC O_NONBLOCK
O_NOFOLLOW O_DIRECTORY O_SYNC F_GETFL F_SETFL F_SETFD F_GETFD FD_CLOEXEC fcntl S_IRUSR S_IWUSR
S_IXUSR S_IRWXU S_IRGRP S_IWGRP S_IROTH S_IWOTH S_ISREG S_ISDIR S_ISLNK lstat fchmod fstatat
mkfifo mknod fsync fdatasync ftruncate pread pwrite flock lockf symlink readlink realpath mkstemp
mkdtemp getpagesize sysconf nanosleep usleep sleep clock_gettime clock_gettime_nsec_np
CLOCK_MONOTONIC CLOCK_REALTIME CLOCK_UPTIME_RAW gettimeofday localtime_r gmtime_r timegm strptime
setenv unsetenv strerror_r strtok_r strcasecmp strncasecmp strsep strlcpy strlcat getline fork
waitpid posix_spawn posix_spawnp getppid getuid geteuid getpwuid mmap munmap mprotect madvise
shm_open shm_unlink sem_open dlopen dlsym dlclose dlerror socketpair poll MSG_NOSIGNAL
SO_NOSIGPIPE sockaddr_un mach_absolute_time os_unfair_lock proc_pidpath proc_pidinfo getprogname
_NSGetExecutablePath arc4random pipe environ __attribute__ __builtin_expect __builtin_clz
__builtin_clzll __builtin_ctz __builtin_ctzll __builtin_popcount __builtin_popcountll
__builtin_bswap16 __builtin_bswap32 __builtin_bswap64 __builtin_unreachable __builtin_trap
__builtin_assume __builtin_prefetch __builtin_memcpy __atomic_load_n __atomic_store_n
__atomic_fetch_add __atomic_fetch_sub __atomic_exchange_n __atomic_compare_exchange_n
__sync_synchronize __sync_fetch_and_add __thread __int128 typeof __typeof__ __PRETTY_FUNCTION__
M_E M_LOG2E M_LOG10E M_LN2 M_LN10 M_PI M_PI_2 M_PI_4 M_1_PI M_2_PI M_2_SQRTPI M_SQRT2 M_SQRT1_2""".split()
# (MSVC's math.h defines the M_ constants only with _USE_MATH_DEFINES, as the stand-in does.)


# What the preprocessor needs from the empty standard headers, as MSVC on x64 (LLP64) defines it,
# and from Python.h: the version that the Windows lane builds the modules for.
STD_MACROS = {
    "Python.h": "#define PY_VERSION_HEX 0x030C0000\n",
    "climits": "limits.h", "limits.h": """#pragma once
#define CHAR_BIT 8
#define SCHAR_MIN (-128)
#define SCHAR_MAX 127
#define UCHAR_MAX 0xff
#define CHAR_MIN SCHAR_MIN
#define CHAR_MAX SCHAR_MAX
#define SHRT_MIN (-32768)
#define SHRT_MAX 32767
#define USHRT_MAX 0xffff
#define INT_MIN (-2147483647 - 1)
#define INT_MAX 2147483647
#define UINT_MAX 0xffffffff
#define LONG_MIN (-2147483647L - 1)
#define LONG_MAX 2147483647L
#define ULONG_MAX 0xffffffffUL
#define LLONG_MAX 9223372036854775807i64
#define LLONG_MIN (-9223372036854775807i64 - 1)
#define ULLONG_MAX 0xffffffffffffffffui64
""",
    # As the UCRT's math.h: no include guard around the constants, so a later
    # #define _USE_MATH_DEFINES and #include <math.h> still defines them (libtorch does that).
    "cmath": "math.h", "math.h": """#if defined(_USE_MATH_DEFINES) && !defined(_MATH_DEFINES_DEFINED)
#define _MATH_DEFINES_DEFINED
#define M_E 2.71828182845904523536
#define M_LOG2E 1.44269504088896340736
#define M_LOG10E 0.434294481903251827651
#define M_LN2 0.693147180559945309417
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.785398163397448309616
#define M_1_PI 0.318309886183790671538
#define M_2_PI 0.636619772367581343076
#define M_2_SQRTPI 1.12837916709551257390
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.707106781186547524401
#endif
""",
    "cstdint": "stdint.h", "stdint.h": """#pragma once
#define INT8_MAX 127
#define INT16_MAX 32767
#define INT32_MAX 2147483647
#define INT64_MAX 9223372036854775807LL
#define UINT8_MAX 0xff
#define UINT16_MAX 0xffff
#define UINT32_MAX 0xffffffffU
#define UINT64_MAX 0xffffffffffffffffULL
#define SIZE_MAX UINT64_MAX
#define INTPTR_MAX INT64_MAX
#define UINTPTR_MAX UINT64_MAX
""",
}


def write_standins(base: str) -> list[str]:
    dirs = []
    for name, files, text in (("std", CXX_STD + C_AND_CRT + PYTHON, ""),
                              ("windows", WINDOWS_SDK + WINDOWS_GENERATED, ""),
                              ("poison", POISON, None)):
        d = os.path.join(base, name)
        for f in files:
            p = os.path.join(d, f)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            body = STD_MACROS.get(f, "")
            if body in STD_MACROS:   # a C++ header that includes its C header
                body = f"#include <{body}>\n"
            with open(p, "w") as fh:
                fh.write(body if text is not None and name == "std" else text if text is not None else
                         f'#error "MSVC has no <{f}>: an unguarded include on the Windows path"\n')
        dirs.append(d)
    # The Mac build directory contains the POSIX socket interface. Use the
    # Windows source selected by the sender target for the Windows probe.
    # The workspace library also uses private types from its selected header.
    with open(os.path.join(base, "feed_channels.h"), "w") as header:
        header.write('#include "core/platform/tests/feed_win.h"\n')
    with open(os.path.join(base, "workspace_handles.h"), "w") as header:
        header.write('#include "core/workspace/platform/handles_win.h"\n')
    with open(os.path.join(base, "caliper_net_sockets.h"), "w") as header:
        header.write('#include "protocol/net/platform/sockets_win.h"\n')
    # CMake copies these headers into the build tree. The Windows lane uses
    # Windows handles, direct views and the CPU LibTorch package.
    for name, source in {
        "settings_file.h": "src/app/shell/platform/settings_win.h",
        "caliper/detail/torch_device.hpp": "sdk/cpp/src/platform/torch_host.hpp",
        "caliper/adapters/detail/pool.hpp": "sdk/instrument/platform/pool_cpu.hpp",
        "caliper/adapters/detail/queue.hpp": "sdk/instrument/platform/queue_cpu.hpp",
        "mnist_environment.hpp": "examples/mnist/platform/environment_win.hpp",
        "mnist_device.hpp": "examples/mnist/platform/device_other.hpp",
        "mnist_presentation.hpp": "examples/mnist/platform/presentation_other.hpp",
        "mnist_viewer.hpp": "examples/mnist/platform/viewer_other.hpp",
    }.items():
        target = os.path.join(base, name)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copyfile(os.path.join(ROOT, source), target)
    return dirs


# ---- the commands -------------------------------------------------------------------------
def first_party(path: str) -> bool:
    rel = os.path.relpath(path, ROOT)
    # _deps holds what CMake downloads, and site-packages what a Python environment in the checkout holds.
    return not rel.startswith("..") and not {".venv", "third_party", "_deps", "site-packages"} & set(rel.split(os.sep))


def flags_of(entry: dict, build: str) -> tuple[list[str], str]:
    """The include paths and definitions of a compile command (system and toolchain ones dropped), and its language standard."""
    args = shlex.split(entry["command"]) if "command" in entry else entry["arguments"]
    out, std = [], "c++20"
    i = 0
    while i < len(args):
        a = args[i]
        if a in ("-I", "-isystem", "-iquote") and i + 1 < len(args):
            # The LibTorch headers can live in the shared dependency cache.
            # Keep both Torch include roots, but omit the macOS SDK headers.
            path = args[i + 1]
            if path.startswith((ROOT, build)) or os.path.isdir(os.path.join(path, "torch")):
                out += [a, args[i + 1]]
            i += 2
            continue
        if a.startswith("-I") and (a[2:].startswith(ROOT) or a[2:].startswith(build)):
            out.append(a)
        elif a.startswith("-D") and a[2:].split("=")[0] not in MACOS_DEFINES:
            out.append(a)
        elif a.startswith("-std="):
            std = a[5:].replace("gnu", "c").replace("c++2a", "c++20")
        i += 1
    return out, std


def translation_units(build: str) -> list[tuple[str, list[str], str]]:
    cc = json.load(open(os.path.join(build, "compile_commands.json")))
    by_rel = {}
    for e in cc:
        f = os.path.normpath(os.path.join(e["directory"], e["file"]))
        by_rel[os.path.relpath(f, ROOT)] = e
    units = []
    for rel, e in sorted(by_rel.items()):
        # CMake excludes these units on Windows. Keep them as flag donors.
        if "/platform/" in rel and rel.endswith(("_mac.cpp", "_posix.cpp")):
            continue
        if not first_party(os.path.join(ROOT, rel)) or rel in MACOS_ONLY or off_on_windows(rel):
            continue
        if not rel.endswith((".cpp", ".cc", ".c")):
            continue   # Objective-C++ is macOS-only
        fl, std = flags_of(e, build)
        units.append((rel, fl, std if not rel.endswith(".c") else "c11"))
    for rel, donor in WINDOWS_ONLY.items():
        if rel in by_rel:
            continue
        if donor not in by_rel:
            sys.exit(f"the donor {donor} of {rel} is not in compile_commands.json")
        fl, std = flags_of(by_rel[donor], build)
        units.append((rel, fl, std))
    afl, astd = [], "c++17"
    for donor in INSTRUMENT_DONORS:
        if donor not in by_rel:
            sys.exit(f"{donor} is not in compile_commands.json (a build with the tests is needed)")
        fl, astd = flags_of(by_rel[donor], build)
        k = 0
        while k < len(fl):   # merge, keeping "-isystem <dir>" pairs together
            item = fl[k:k + 2] if fl[k] in ("-I", "-isystem", "-iquote") else fl[k:k + 1]
            k += len(item)
            if not any(afl[m:m + len(item)] == item for m in range(len(afl))):
                afl += item
    for inst_rel in EXAMPLE_INSTRUMENTS:
        d = os.path.join(ROOT, inst_rel)
        if not os.path.exists(os.path.join(d, "CMakeLists.txt")):
            continue
        for dirpath, _, files in os.walk(d):
            if "/tests" in dirpath[len(d):]:
                continue
            for f in sorted(files):
                if f.endswith((".cpp", ".c")):
                    rel = os.path.relpath(os.path.join(dirpath, f), ROOT)
                    if rel not in by_rel:
                        units.append((rel, afl + ["-I" + d], astd))
    return units


INCLUDED_FROM = re.compile(r"^In file included from (.+?):(\d+):")
DIAG = re.compile(r"^(.+?):(\d+):\d+: (fatal error|error): (.*)$")
LINEMARK = re.compile(r'^# (\d+) "(.*)"')
TOKENS = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[A-Za-z_][A-Za-z_0-9]*|->|::|&&|\S')
SUSPECT_SET = set(SUSPECT)
# A function name counts only where it is called as a free function: not after
# '.', '->' or 'X::', and not where a type or a name precedes it (a declaration).
NOT_A_CALL_AFTER = {".", "->", ">", "*", "&", "~"}

def rel_of(path: str) -> str:
    return os.path.relpath(path, ROOT)


def arguments(tokens: list[str], k: int) -> int:
    """How many arguments, or parameters, stand between the parenthesis at tokens[k] and its end."""
    depth = commas = 0
    for i in range(k, len(tokens)):
        if tokens[i] in ("(", "[", "{"):
            depth += 1
        elif tokens[i] in (")", "]", "}"):
            depth -= 1
            if depth == 0:
                return commas + (i > k + 1)
        elif tokens[i] == "," and depth == 1:
            commas += 1
    return commas


def scan(tokens: list[str]) -> list[int]:
    """The indexes of the suspect identifiers in the first-party tokens of one unit."""
    hits, calls, declared = [], [], {}
    for k, t in enumerate(tokens):
        if t not in SUSPECT_SET:
            continue
        prev = tokens[k - 1] if k > 0 else ""
        prev2 = tokens[k - 2] if k > 1 else ""
        if prev in (".", "->"):
            continue
        if prev == "::" and (prev2[:1].isalnum() or prev2[:1] == "_" or prev2 == ">"):
            continue   # qualified: std::getline, Server::poll
        if not t[:1].islower() or t.startswith("__"):
            hits.append(k)
        elif tokens[k + 1:k + 2] == ["("]:
            count = arguments(tokens, k + 1)
            if prev in NOT_A_CALL_AFTER or (prev[:1].isalnum() or prev[:1] == "_") and prev not in (
                    "return", "else", "do", "case", "throw", "co_return", "co_await"):
                declared[t] = max(count, declared.get(t, 0))
            else:
                calls.append((k, count, prev == "::"))
    # An unqualified call that fits a first-party declaration calls that function.
    hits += [k for k, count, is_global in calls if is_global or count > declared.get(tokens[k], -1)]
    return sorted(hits)


def check(unit, standins, keep):
    rel, fl, std = unit
    lang = ["-x", "c"] if std.startswith("c1") else ["-x", "c++"]
    cmd = (["clang", "-E", "-target", "x86_64-pc-windows-msvc", "-fms-extensions", "-fms-compatibility",
            "-fms-compatibility-version=19.40", "-nostdinc", "-nostdinc++", "-U__clang__",
            "-Wno-builtin-macro-redefined", "-Wno-pragma-system-header-outside-header"]
           + lang + ["-I", os.path.dirname(standins[0]), "-std=" + std] + ["-D" + d for d in EXTRA_DEFINES] + fl
           + sum((["-isystem", d] for d in standins), []) + [os.path.join(ROOT, rel)])
    r = subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT)
    findings = []
    chain = []
    for line in r.stderr.splitlines():
        m = INCLUDED_FROM.match(line)
        if m:
            chain.append(f"{rel_of(m.group(1))}:{m.group(2)}")
            continue
        m = DIAG.match(line)
        if m:
            via = " -> ".join(chain + [f"{rel_of(m.group(1))}:{m.group(2)}"])
            findings.append(("include", f"{m.group(4)}; via {via}"))
        if not line.startswith(" "):
            chain = []
    # What first-party files contribute on the Windows path.
    current, lineno, seen, tokens, places = None, 0, set(), [], []
    for line in r.stdout.splitlines():
        m = LINEMARK.match(line)
        if m:
            current, lineno = m.group(2), int(m.group(1)) - 1
            continue
        lineno += 1
        if not current or not first_party(current) or not os.path.isabs(current):
            continue
        found = TOKENS.findall(line)
        tokens += found
        places += [f"{rel_of(current)}:{lineno}"] * len(found)
    for k in scan(tokens):
        if (tokens[k], places[k]) not in seen:
            seen.add((tokens[k], places[k]))
            findings.append(("identifier", f"{tokens[k]} at {places[k]}"))
    if keep:
        with open(os.path.join(keep, rel.replace("/", "__") + ".i"), "w") as fh:
            fh.write(r.stdout)
    return findings


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--build", default="cmake-build-release", help="a configured macOS build folder")
    ap.add_argument("--list", action="store_true", help="only list the translation units")
    ap.add_argument("--keep", help="write each preprocessed unit into this folder")
    ap.add_argument("only", nargs="*", help="check only the units whose path contains one of these")
    args = ap.parse_args()
    build = os.path.abspath(args.build)
    units = [u for u in translation_units(build) if not args.only or any(o in u[0] for o in args.only)]
    if args.list:
        for u in units:
            print(u[0])
        print(f"{len(units)} translation units")
        return 0
    if args.keep:
        os.makedirs(args.keep, exist_ok=True)
    base = tempfile.mkdtemp(prefix="caliper-wincheck-", dir=build)
    try:
        standins = write_standins(base)
        bad = 0
        for u in units:
            found = check(u, standins, args.keep)
            if found:
                bad += 1
                print(f"FAIL  {u[0]}")
                for kind, text in found:
                    print(f"      {kind}: {text}")
            else:
                print(f"ok    {u[0]}")
        print(f"{len(units)} translation units, {bad} with findings")
        return 1 if bad else 0
    finally:
        shutil.rmtree(base, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
