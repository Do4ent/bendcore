// Threads of a bendcore WebAssembly module: src/wasm/wasm_threads.hpp.
#include "wasm_threads.hpp"

#include <OSD_ThreadPool.hxx>

#include <algorithm>
#include <atomic>

#if defined(__EMSCRIPTEN_PTHREADS__)
#include <emscripten.h>
#endif

#if defined(BENDCORE_WASM_MIMALLOC)
#include <malloc.h>
#include <mimalloc.h>

// mallinfo() for the modules linked with -sMALLOC=mimalloc (cmake/wasm_kernel.cmake), which has
// none: kernel info() and OCCT's OSD_MemInfo call it. uordblks and arena are the bytes mimalloc
// has committed from the module's memory (mi_process_info current_commit): mimalloc keeps freed
// pages of a thread for reuse, so this is what the allocator holds, not the live objects alone;
// the other fields are 0.
extern "C" struct mallinfo mallinfo(void) {
    std::size_t elapsed = 0, user = 0, system = 0, rss = 0, peakRss = 0, commit = 0, peakCommit = 0, faults = 0;
    mi_process_info(&elapsed, &user, &system, &rss, &peakRss, &commit, &peakCommit, &faults);
    struct mallinfo info {};
    info.arena = static_cast<decltype(info.arena)>(commit);
    info.uordblks = static_cast<decltype(info.uordblks)>(commit);
    return info;
}

// mimalloc takes memory from the module in arenas that it never gives back, and every 8th arena
// doubles in size. Without virtual memory (WebAssembly) an arena is real memory, so the default
// size (32 MiB here) left large reads with arenas far beyond what they used: a 122 MiB STEP
// reached the 2 GiB limit with 0.5 GiB allocated. The smallest arena (8 MiB) keeps the reserve
// close to the use; set before the first arena of the module (static initialisation, priority 101).
__attribute__((constructor(101))) static void bendcoreMimallocOptions() {
    mi_option_set(mi_option_arena_reserve, 32 * 1024);  // KiB; mimalloc takes 1/4 without virtual reserve
}
#endif

#if defined(__EMSCRIPTEN_PTHREADS__)

// Module.bendcoreThreads, set and clamped by wasm_threads_pre.js before the runtime starts.
EM_JS(int, bendcore_js_thread_count, (), { return (Module['bendcoreThreads'] | 0); });
#endif

namespace bendcore::wasm {
namespace {

#if defined(__EMSCRIPTEN_PTHREADS__)
// Starts every thread of OCCT's default pool once, while the Emscripten worker pool is still
// complete. OSD_ThreadPool starts a thread on its first job; a pthread_create that failed later
// (pool taken by ViewCache workers, PTHREAD_POOL_SIZE_STRICT=2) would leave OSD waiting for a
// thread that never runs.
struct ModuleThreads {
    unsigned threads = 1;
    ModuleThreads() {
        threads = static_cast<unsigned>(std::clamp(bendcore_js_thread_count(), 1, 16));
        const occ::handle<OSD_ThreadPool>& pool = OSD_ThreadPool::DefaultPool(static_cast<int>(threads));
        if (pool.IsNull() || pool->NbThreads() < 2) return;
        std::atomic<int> jobs{0};
        OSD_ThreadPool::Launcher launcher(*pool, pool->NbThreads());
        launcher.Perform(0, pool->NbThreads(), [&jobs](int, int) { jobs.fetch_add(1); });
    }
};

const ModuleThreads& moduleThreads() {
    static const ModuleThreads t;
    return t;
}

// At module start (static initialisation runs on the main thread after the worker pool loaded).
[[maybe_unused]] const ModuleThreads& kStartedAtLoad = moduleThreads();
#endif

}  // namespace

unsigned threadCount() {
#if defined(__EMSCRIPTEN_PTHREADS__)
    return moduleThreads().threads;
#else
    return 1;
#endif
}

bool threaded() { return threadCount() > 1; }

unsigned viewCacheThreads() {
#if defined(__EMSCRIPTEN_PTHREADS__)
    return threadCount();
#else
    return 0;
#endif
}

}  // namespace bendcore::wasm
