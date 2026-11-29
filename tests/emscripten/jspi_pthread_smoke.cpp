// Cross-runtime JSPI wake-up smoke. Native worker run_loops use atomic waits;
// the main runtime's sync_wait must still suspend with JSPI and be resumed by
// a producer on another runtime. The detached workers are reclaimed on return,
// so the browser main thread never joins or detaches a pthread.
//
// Build with Emscripten 6.0:
//   em++ -std=c++23 -pthread -sJSPI -sPTHREAD_POOL_SIZE=2 \
//     -DSTDEXEC_EMSCRIPTEN_JSPI=1 -sEXIT_RUNTIME=0 \
//     -I <stdexec>/include jspi_pthread_smoke.cpp -o jspi_pthread_smoke.html
// Serve with COOP=same-origin and COEP=require-corp. The title ends in PASS.
// STDEXEC_EMSCRIPTEN_JSPI_IMPLEMENTATION below emits the EM_JS definitions
// exactly once; multi-TU consumers should do the same in one source file.

#define STDEXEC_EMSCRIPTEN_JSPI_IMPLEMENTATION
#include <stdexec/execution.hpp>

#include <emscripten.h>
#include <pthread.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace {
struct LoopThread {
    stdexec::run_loop loop;
    std::atomic<bool> done{false};
    pthread_t thread{};

    LoopThread() {
        pthread_attr_t attr{};
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        const int result = pthread_create(&thread, &attr, &entry, this);
        pthread_attr_destroy(&attr);
        if (result != 0) {
            std::fprintf(stderr, "pthread_create failed: %d\n", result);
            std::abort();
        }
    }

    ~LoopThread() {
        loop.finish();
        while (!done.load(std::memory_order_acquire)) emscripten_sleep(1);
    }

    static void* entry(void* self) {
        auto* loop = static_cast<LoopThread*>(self);
        loop->loop.run();
        loop->done.store(true, std::memory_order_release);
        return nullptr;
    }
};
}

int main() {
    emscripten_run_script("document.title = 'STARTED';"
                          "setTimeout(() => { document.title = 'TIMEOUT'; }, 15000);");
    LoopThread first;
    LoopThread second;
    const auto mainThread = std::this_thread::get_id();
    std::atomic<int> completed{0};
    bool wrongThread = false;

    for (int i = 0; i < 128; ++i) {
        auto result = stdexec::sync_wait(
            stdexec::schedule(first.loop.get_scheduler()) |
            stdexec::then([&] {
                wrongThread = wrongThread || std::this_thread::get_id() == mainThread;
                completed.fetch_add(1, std::memory_order_relaxed);
            }));
        if (!result) {
            emscripten_run_script("document.title = 'FAIL';");
            return 1;
        }
    }

    auto both = stdexec::sync_wait(
        stdexec::when_all(
            stdexec::schedule(first.loop.get_scheduler()) |
                stdexec::then([&] { completed.fetch_add(1, std::memory_order_relaxed); }),
            stdexec::schedule(second.loop.get_scheduler()) |
                stdexec::then([&] { completed.fetch_add(1, std::memory_order_relaxed); })) |
        stdexec::then([&] {
            wrongThread = wrongThread || std::this_thread::get_id() == mainThread;
        }));

    const bool pass = both.has_value() && completed.load() == 130 && !wrongThread;
    std::printf("completed=%d wrongThread=%d\n", completed.load(), wrongThread ? 1 : 0);
    emscripten_run_script(pass ? "document.title = 'PASS';" : "document.title = 'FAIL';");
    return pass ? 0 : 1;
}
