/*
 * Copyright (c) 2026 the stdexec.net contributors
 *
 * Licensed under the Apache License Version 2.0 with LLVM Exceptions
 * (the "License"); you may not use this file except in compliance with
 * the License. You may obtain a copy of the License at
 *
 *   https://llvm.org/LICENSE.txt
 */
#pragma once

// Event-loop-driven wait for blocking primitives (Emscripten, opt-in).
//
// The main browser runtime must not block its event loop. When the consumer
// opts in, waits park on a one-shot promise that the queue's push side resolves:
//
//   wait_for_item(): __jspi::park(handle)  -- EM_ASYNC_JS import; under
//     -sJSPI it is a Suspending import, under -sASYNCIFY it unwinds/rewinds.
//   push(): __jspi::resolve(handle)  -- settles the parked promise (no-op
//     when nothing is parked on that handle).
//
// Handles are the waitable object's address, so multiple run_loops coexist.
// With shared memory, each parked handle also records its waiting pthread.
// Producers route the resolve to that pthread's JS realm; they never assume
// that their own globalThis contains the promise. Main-runtime waits use JSPI,
// while worker run_loops wait on native atomics.
//
// Build requirement: link with `-sJSPI` (or `-sASYNCIFY`) and define
// `STDEXEC_EMSCRIPTEN_JSPI=1` on the compile line. Without the opt-in define
// this header is empty and the native blocking path is byte-identical.
// With shared memory, define STDEXEC_EMSCRIPTEN_JSPI_IMPLEMENTATION in exactly
// one translation unit of each final binary. EM_JS metadata otherwise has
// duplicate definitions when this header is used by multiple linked objects.

#if defined(__EMSCRIPTEN__) && defined(STDEXEC_EMSCRIPTEN_JSPI)

#include <cstdint>
#include <emscripten.h>
#include <emscripten/em_js.h>

#if defined(__EMSCRIPTEN_SHARED_MEMORY__)
#include <emscripten/threading.h>
#include <mutex>
#include <unordered_map>
#endif

namespace STDEXEC {
  namespace __jspi {

#if defined(STDEXEC_EMSCRIPTEN_JSPI_IMPLEMENTATION) || !defined(__EMSCRIPTEN_SHARED_MEMORY__)
    // Resolve side: settle the parked promise for `handle`, if any. Safe to
    // call when nothing is parked (the JS map lookup misses).
    EM_JS(void, __stdexec_jspi_resolve, (std::uintptr_t handle), {
      const pending = (globalThis.__stdexecPending ??= new Map());
      const wake = pending.get(handle);
      if (wake) {
        pending.delete(handle);
        wake();
      }
    });
#else
    extern "C" void __stdexec_jspi_resolve(std::uintptr_t handle);
#endif

#if defined(__EMSCRIPTEN_SHARED_MEMORY__)
    inline auto waiters() -> std::unordered_map<std::uintptr_t, pthread_t>& {
      static std::unordered_map<std::uintptr_t, pthread_t> value;
      return value;
    }

    inline auto waiters_mutex() -> std::mutex& {
      static std::mutex value;
      return value;
    }
#endif

    inline void resolve(std::uintptr_t handle) noexcept {
#if defined(__EMSCRIPTEN_SHARED_MEMORY__)
      // Each JS realm has its own pending map. Route the resolve to the
      // runtime that owns the parked promise rather than resolving locally.
      pthread_t target{};
      {
        auto& waits = waiters();
        std::lock_guard lock{waiters_mutex()};
        const auto it = waits.find(handle);
        if (it == waits.end()) return;
        target = it->second;
      }
      if (pthread_equal(target, pthread_self())) {
        __stdexec_jspi_resolve(handle);
      } else {
        constexpr EM_FUNC_SIGNATURE signature =
          EM_FUNC_SIG_WITH_N_PARAMETERS(1) |
          EM_FUNC_SIG_SET_PARAM(0, EM_FUNC_SIG_PARAM_P);
        emscripten_dispatch_to_thread_async(
          target, signature, __stdexec_jspi_resolve, nullptr,
          reinterpret_cast<void*>(handle));
      }
#else
      __stdexec_jspi_resolve(handle);
#endif
    }

    inline bool use_native_wait() noexcept {
#if defined(__EMSCRIPTEN_SHARED_MEMORY__)
      // Workers can block on native atomics. The main runtime instead needs
      // JSPI so that its browser event loop continues to run.
      return !emscripten_is_main_runtime_thread();
#else
      return false;
#endif
    }

    // Park side: one-shot promise, settled by resolve(handle). EM_ASYNC_JS
    // (file scope: the macro expands to an import declaration plus JS
    // metadata and cannot live inside a class). Under -sJSPI the import is
    // Suspending-wrapped automatically; under -sASYNCIFY it unwinds.
#if defined(STDEXEC_EMSCRIPTEN_JSPI_IMPLEMENTATION) || !defined(__EMSCRIPTEN_SHARED_MEMORY__)
    EM_ASYNC_JS(void, __stdexec_jspi_park, (std::uintptr_t handle), {
      const pending = (globalThis.__stdexecPending ??= new Map());
      return new Promise((wake) => pending.set(handle, wake));
    });
#else
    extern "C" void __stdexec_jspi_park(std::uintptr_t handle);
#endif

    inline void park(std::uintptr_t handle) noexcept {
#if defined(__EMSCRIPTEN_SHARED_MEMORY__)
      struct registration {
        std::uintptr_t handle;
        explicit registration(std::uintptr_t value) : handle(value) {
          std::lock_guard lock{waiters_mutex()};
          waiters()[handle] = pthread_self();
        }
        ~registration() {
          std::lock_guard lock{waiters_mutex()};
          waiters().erase(handle);
        }
      } wait{handle};
#endif
      __stdexec_jspi_park(handle);
    }

    template <class T>
    inline std::uintptr_t handle_of(T const *object) noexcept {
      return reinterpret_cast<std::uintptr_t>(object);
    }

  }  // namespace __jspi
}  // namespace STDEXEC

#endif  // defined(__EMSCRIPTEN__) && defined(STDEXEC_EMSCRIPTEN_JSPI)
