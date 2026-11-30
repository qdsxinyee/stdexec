# JSPI-capable sync_wait (Emscripten, opt-in)

`sync_wait` joins by driving a `run_loop` on its calling thread. Blocking the
main browser runtime would starve DOM, timer and rAF callbacks. This fork adds
an opt-in wait that parks on a one-shot JavaScript promise; the queue's push
side resolves that promise without polling.

- Under `-sJSPI`, `EM_ASYNC_JS` is a Suspending import. The whole Wasm stack is
  switched out until the promise resolves.
- Under `-sASYNCIFY`, the same source uses unwind/rewind.
- Without `STDEXEC_EMSCRIPTEN_JSPI`, the native blocking path is unchanged.

## Enabling

Consumer-side only (stdexec itself stays an INTERFACE library):

```cmake
target_compile_definitions(<you> PUBLIC STDEXEC_EMSCRIPTEN_JSPI=1)
target_link_options(<you>    PUBLIC -sJSPI)
```

The Emscripten runtime supplies the JSPI wrappers; consumers need no custom
promise glue for this wait mechanism.

## Entry wiring for INVOKE_RUN=0 apps

If you build with `-sINVOKE_RUN=0` and drive `main` yourself, list `main` in
`JSPI_EXPORTS`, export `ccall`, and await it after the runtime is ready:

```js
const ret = await Module.ccall('main', 'number', [], []);
```

See `tests/emscripten/jspi-entry.js`. A suspend attempt from an ordinary
callback without a promising entry throws `SuspendError`; this is an entry
requirement, not a different sender API.

## Shared-memory runtimes

With `-pthread`, a JavaScript `globalThis` belongs to one browser runtime or
Worker. It cannot be used as a cross-Worker wake-up registry. Therefore:

- Parking a queue records its waiting pthread in shared Wasm memory.
- Resolving routes the promise notification to that pthread through
  Emscripten's thread-dispatch mechanism. The target is the registered waiter,
  not a hard-coded browser or application thread.
- Main-runtime waits continue to use JSPI. Worker `run_loop`s use native atomic
  waits, so they do not require a JSPI entry point.
- The shared-memory wait checks whether work has already arrived before
  parking. The non-pthread path retains the previous single-runtime behavior.
- `sync_wait`, scheduler and sender APIs, and `static_thread_pool` are unchanged.

When an Emscripten binary links multiple translation units, define
`STDEXEC_EMSCRIPTEN_JSPI_IMPLEMENTATION` before including stdexec in exactly one
of them. This emits the `EM_JS` definitions; the other translation units see
declarations. Emscripten's generated JS metadata otherwise has duplicate
symbols, with or without `-pthread`. This is a source-level implementation
switch, not an extra library or link dependency. The rule also covers a
single runtime; using one translation unit does not remove the need for the
implementation definition in that unit.

The deployment must permit `SharedArrayBuffer`, normally with these headers:

```text
Cross-Origin-Opener-Policy: same-origin
Cross-Origin-Embedder-Policy: require-corp
```

## Verified (Chrome stable, 2026-11, Emscripten 6.0)

`tests/emscripten/jspi_smoke.cpp` completes a minimal sender from a browser
timer. The main runtime parks in `sync_wait` and resumes on its original thread.
It links `jspi_smoke_other_tu.cpp` to cover the non-pthread multi-TU import rule.

`tests/emscripten/jspi_pthread_smoke.cpp` drives two native-worker `run_loop`s,
including 128 consecutive main-runtime waits and two concurrent schedules
(130 completed tasks). The worker threads are created detached; the browser
main thread never joins or detaches them.

Build the pthread smoke with:

```sh
em++ -std=c++23 -pthread -sJSPI -sPTHREAD_POOL_SIZE=2 \
  -DSTDEXEC_EMSCRIPTEN_JSPI=1 -sEXIT_RUNTIME=0 \
  -I <stdexec>/include tests/emscripten/jspi_pthread_smoke.cpp \
  -o jspi_pthread_smoke.html
```

Serve the result with the cross-origin isolation headers above. The page title
ends in `PASS`.

## Files

- `include/stdexec/__detail/__jspi.hpp` — one-shot promise park and targeted
  cross-runtime resolve.
- `include/stdexec/__detail/__atomic_intrusive_queue.hpp` — selects the native
  or JSPI wait and handles work that arrived before the wait.
- `tests/emscripten/` — single-runtime and shared-memory smoke tests.
