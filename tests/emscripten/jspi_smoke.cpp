// JSPI sync_wait smoke: a browser timer completes a minimal sender. The main
// runtime must park with JSPI, resume when the receiver completes, and finish
// sync_wait on the original thread.
//
// Build with Emscripten 6.0:
//   em++ -std=c++23 -sJSPI -DSTDEXEC_EMSCRIPTEN_JSPI=1 \
//     -sINVOKE_RUN=0 -sJSPI_EXPORTS='["_main"]' \
//     -sEXPORTED_RUNTIME_METHODS='["ccall"]' -sEXIT_RUNTIME=0 \
//     -I <stdexec>/include --pre-js jspi-pre.js --post-js jspi-entry.js \
//     jspi_smoke.cpp jspi_smoke_other_tu.cpp -o jspi_smoke.html
// The title ends in -PASS when driven through jspi-entry.js.

#define STDEXEC_EMSCRIPTEN_JSPI_IMPLEMENTATION
#include <stdexec/execution.hpp>

#include <emscripten.h>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>

void jspi_smoke_other_tu();

namespace {
void mark(const char* message) {
    emscripten_run_script(
        (std::string("document.title += '") + message + "';").c_str());
}

struct BrowserSender {
    using sender_concept = stdexec::sender_t;

    template <class Self, class Env>
    static consteval auto get_completion_signatures() {
        return stdexec::completion_signatures<stdexec::set_value_t()>{};
    }

    bool* completed;
    std::thread::id mainThread;

    template <class Receiver>
    struct Operation {
        bool* completed;
        std::thread::id mainThread;
        Receiver receiver;

        void start() noexcept {
            emscripten_async_call(&fire, this, 0);
        }

        static void fire(void* pointer) {
            auto* self = static_cast<Operation*>(pointer);
            *self->completed = std::this_thread::get_id() == self->mainThread;
            mark(" M4-resumed");
            self->receiver.set_value();
        }
    };

    template <class Receiver>
    auto connect(Receiver receiver) const {
        return Operation<Receiver>{completed, mainThread, std::move(receiver)};
    }
};
}

int main() {
    jspi_smoke_other_tu();
    mark(" M2-main");
    bool completed = false;
    const auto mainThread = std::this_thread::get_id();
    mark(" M3-parking");
    auto result = stdexec::sync_wait(BrowserSender{&completed, mainThread});
    const bool pass = result.has_value() && completed;
    std::printf("completed=%d\n", completed ? 1 : 0);
    if (pass) {
        std::printf("PASS: sync_wait parked under JSPI and resumed\n");
        emscripten_run_script(
            "document.body.textContent += 'PASS-JSPI'; "
            "document.title += '-PASS'");
        return 0;
    }
    emscripten_run_script("document.title += '-FAIL'");
    return 1;
}
