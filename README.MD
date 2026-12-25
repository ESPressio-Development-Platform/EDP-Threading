# ESPressio Threading

`EDP-Threading` provides the ESPressio Development Platform's deterministic execution-domain semantics for finite Tasks and persistent Dedicated Threads.

The v1 architecture is static and Composition-driven. Platform owns native execution/synchronization mechanisms; Threading owns Task/Thread lifecycle, cooperative cancellation/stop, waiting, scheduling policy and shutdown; EDP-BoundedTopology supplies the dependency-minimal compact index, membership-set and intrusive-FIFO mechanics used by those Threading semantics. EDP-Memory supplies the authoritative typed object-lifetime and ownership-transfer boundary for Task payloads. There is no runtime dependency injection, service locator, hidden heap fallback or unbounded EDP-controlled runtime growth.

## Public surface

Include:

```cpp
#include <ESPressio_Threading.hpp>
```

The public vocabulary includes:

- `TaskExecutionFacility<...>` — a finite Task record/callable/result facility backed by one or more declared `Worker<...>` contexts.
- `DedicatedWorkerLease<TaskIdentity,...>` — one isolated persistent Worker and bounded Task facility reserved for one critical Task identity.
- `DedicatedThread<ThreadIdentity,...>` — one persistent execution context whose semantic activation may be started, stopped and restarted.
- `ThreadingTopology<...>` — the complete statically declared Threading resource topology.
- `DedicatedThreadBinding<...>` / `BindDedicatedThread<ThreadIdentity>()` — binds application behaviour to a declared Dedicated Thread without moving behaviour into architectural entitlement.
- `StaticThreadingRuntime<...>` — the concrete statically owned Bootstrap/runtime façade.
- `BoundedWaitWakeProvider<...>` — fixed-capacity ordinary-context finite wait/wake slots for higher domains such as EDP-Command.
- `Thread<TIdentity>::Wake()` plus `ThreadContext::Wait()/WaitFor()/WaitUntil()` — exposes the existing topology-owned Dedicated-Thread wake mechanism without a second signal allocation.
- `OrdinaryMutexProvider<TIdentity,TMutexProvider>` — keyed ordinary-context non-recursive mutual exclusion backed by the selected Platform Mutex provider, now with immediate `TryAcquire()` and finite native `Acquire(WaitTimeout)` alongside legacy indefinite `Acquire()`.
- `FailClosedOrdinaryMutexProvider<TIdentity,TMutexProvider,TFailureSpinLockProvider>` — keyed ordinary-context non-recursive mutual exclusion with an independently synchronized sticky terminal-failure latch for higher domains which must fail closed if the native mutex provider loses integrity.

## Bootstrap lifecycle

`StaticThreadingRuntime` deliberately separates initialization from execution start:

1. Construction owns the targeted wake topology, structural router, resource backing, Platform provider objects, bounded shutdown-wait surface and Dedicated Thread callable bindings.
2. `Initialize()` validates wake providers and initializes every Platform execution provider in declaration order. It starts no managed execution context.
3. `Start()` starts every declared infrastructure context transactionally in declaration order. Applications that need an absolute cross-resource order may use `InitializeInOrder<...>()` and `StartInOrder<...>()`, naming every topology resource exactly once. Semantic Task dispatch and Dedicated Thread activation remain unavailable until the complete Start succeeds.
4. Task dispatch is addressed by Pool identity. Dedicated Worker dispatch is addressed by its Task identity. Dedicated Threads are addressed by Thread identity.
5. `BeginShutdown()` is terminal. New Task admission/Thread activation is rejected; queued Tasks are cancelled, running Tasks receive cooperative cancellation, and Dedicated Threads receive stop requests.
6. Once `IsExecutionQuiescent()` is true, `FinalizeShutdown()` tears down every infrastructure context and publishes terminal completion. Applications can use `WaitForShutdown()`, `WaitForShutdownFor()` or `WaitForShutdownUntil()`.

The empty `ThreadingTopology<>` is valid. It owns no managed execution contexts, and context wake/router/resolver plus shutdown-registration storage compile away.

## Determinism

Capacities and topology are compile-time properties. Task records use EDP-BoundedTopology capacity-derived index storage, one-bit structural availability sets, shared intrusive FIFO topology and bounded callable/result storage. Managed contexts use dense topology-derived indices and structural resolution rather than a RAM pointer registry. Blocking operations are predicate-driven and use one reusable targeted wake mechanism per managed sequential context. A Dedicated Thread may wait indefinitely after exhausting all of its work because every Threading lifecycle/control path that can require attention, including cooperative stop and infrastructure termination, wakes that same context. External higher domains publish advisory work wakes through `Thread<TIdentity>::Wake()`; the Thread must recheck all work sources and stop state after waking.

Threading consumes EDP-System, EDP-Platform, EDP-Clock, EDP-BoundedTopology and EDP-Memory. The existing mandatory package closure is unchanged. Explicit context binding additionally selects the CurrentContextBinding capability from Platform feature/profiling-v1 and a downstream concrete provider; see the optional binding contract below.

## Current implementation status

The v1 source implementation includes compile-time topology/requirements, bounded Task facilities, FIFO Worker-Lease scheduling, isolated single-Worker `DedicatedWorkerLease` resources, persistent restart-safe Dedicated Threads, dense targeted wake routing, canonical monotonic waits/sleep, transactional infrastructure Start/rollback, terminal cooperative shutdown and static runtime ownership.

The separately qualified existing `main` foundation and `feature/logging-v1` bounded ordinary-mutex extension are validated on the authorised RPI400 appliance. The feature is promoted to `main` only after per-repository downstream acceptance. The warnings-as-errors host suite, focused GCC/Clang fail-closed mutex tests, UBSan host suite, and coherent local-source PlatformIO Arduino/ESP-IDF demo builds cover the Dedicated-Thread wake/wait, keyed ordinary-mutex, and fail-closed ordinary-mutex surfaces. AddressSanitizer is unavailable on this appliance because its primary allocator aborts during initialization before any Threading test reaches `main()`; that is recorded as an appliance/toolchain limitation rather than Threading PASS or failure. The retained-resource matrix and physical ESP32 runtime evidence were completed as part of the Event V1 integration validation.

The bounded-topology migration is now integrated into `main`. Its validation is complete: warnings-as-errors host execution, the separate Host foundation workflow, UBSan, and all fourteen coherent Arduino/ESP-IDF resource-measurement environments are green. Every validated `total` and `intrinsic` retained-RAM figure is byte-for-byte identical to the 23 September baseline; see [Deterministic resources](./docs/RESOURCES.MD). No version mutation is performed during this development; the version remains `0.1.0`. Direct finite/Forever blocked-waiter fault recovery in EDP-Memory remains a separately tracked unsafe public path (Memory #16), not an implicit guarantee conferred by Threading's NoWait/Clock deadline composition.

## Local validation

Run the warnings-as-errors host suite with `bash tests/run-host-tests.sh` when EDP-System, EDP-Platform, EDP-Clock, EDP-BoundedTopology and EDP-Memory are cloned beside this repository. Run UBSan with `EDP_THREADING_SANITIZER_MODE=undefined bash tests/run-host-tests.sh`.

Target resource measurements are built without flashing hardware from `tests/resource-measurements` using `bash ./run-resource-measurements.sh`.

For cross-repository feature validation, set `EDP_THREADING_RESOURCE_LOCAL_ROOT` to the directory containing the sibling EDP repositories. All participating production libraries are header-only, so this mode bypasses PlatformIO Library Manager and injects the required sibling `src` directories directly into every measurement environment. That prevents transitive package manifests from mixing `main` with the branch under validation. In coherent-local mode the harness includes only the exact ESP-IDF ExecutionContext and SpinLock provider headers it consumes, avoiding unrelated provider-domain dependencies:

```bash
EDP_THREADING_RESOURCE_LOCAL_ROOT=~/DevProjects/ESPressio_Repositories \
    bash tests/resource-measurements/run-resource-measurements.sh
```

Without that variable, the committed `platformio.ini` retains the normal remote `main` dependency baseline.

A concrete ESP32 integration demo is provided in `demos/basic-threading` for Arduino IDE, PlatformIO Arduino and PlatformIO ESP-IDF. It exercises initialization, transactional infrastructure Start, bounded Task execution/result extraction, an indefinitely waiting multi-purpose Dedicated Thread, external advisory wake delivery, keyed ordinary mutex acquisition/release, fail-closed ordinary-mutex acquisition/release, cooperative stop wake and terminal shutdown. Successful execution prints `EDP-Threading demo: PASS`.

## Dependencies

```text
EDP-Threading
├── EDP-System [mandatory, direct]
├── EDP-Platform [mandatory, direct]
│   └── EDP-System [mandatory, transitive]
├── EDP-Clock [mandatory, direct]
│   ├── EDP-System [mandatory, transitive]
│   └── EDP-Platform [mandatory, transitive]
│       └── EDP-System [mandatory, transitive]
├── EDP-BoundedTopology [mandatory, direct]
└── EDP-Memory [mandatory, direct]
    ├── EDP-System [mandatory, transitive]
    ├── EDP-Platform [mandatory, transitive]
    │   └── EDP-System [mandatory, transitive]
    └── EDP-BoundedTopology [mandatory, transitive]
```

- `EDP-System` — supplies the compile-time Composition Framework.
- `EDP-Platform` — supplies substitutable execution-context and synchronization abstractions.
- `EDP-Clock` — supplies the canonical monotonic timeline used for deadlines, waits and sleeping.
- `EDP-BoundedTopology` — supplies compact capacity-derived bounded identity, one-bit membership sets and non-owning intrusive FIFO topology without owning Threading semantics or payload lifetime.
- `EDP-Memory` — supplies authoritative typed construction, move-construction/ownership transfer and destruction for Task payloads so Threading does not bypass the Memory domain with direct C++ lifetime primitives.
- Optional ESPressio dependencies: none.

See the [dependency graph](./DEPENDENCY_GRAPH.MD) for the authoritative dependency-direction description.

## Documentation

- [Architecture and execution model](./docs/ARCHITECTURE.MD)
- [Lifecycle, ownership and cancellation](./docs/LIFECYCLE.MD)
- [Deterministic resources](./docs/RESOURCES.MD)
- [Dedicated Thread wake and mutex contracts](./docs/DEDICATED-THREAD-WAKE-AND-MUTEX.MD)
- [Bounded wait point](./docs/BOUNDED-WAIT-POINT.MD)
- [Task queue observation](./docs/TaskQueueObservation.MD)
  Describes the non-owning, finite Platform Signal-backed wait capability for ordinary, non-ISR callers.
- [Dependency graph](./DEPENDENCY_GRAPH.MD)

## C++ Language Baseline

ESPressio requires C++20. Threading host tests, CI workflows, resource-measurement builds, and ESP32 integration demos all compile against that baseline. PlatformIO-compatible ESP32 development should use PIOArduino; repository-specific validated pins are retained where required for known toolchain compatibility.



## Optional context binding

Applications that require a typed current-context record can explicitly select a binding policy. Worker and Dedicated entry register before successful startup, preserve the binding across ordinary work/activation, and retire after their complete persistent body returns. Selected registration failure refuses startup and retains ownership for bounded shutdown continuation. Existing runtime configurations remain unselected. See [current-context binding](./docs/CONTEXT-BINDING.MD) for the complete setup, identity, lifetime and failure contract. This provides Threading integration only; a Profiling capture runtime is a separate consumer.

### Build the complete optional binding integration

The [current-context binding example](./demos/current-context-binding/README.MD) is a complete source-led project for PIOArduino/Arduino, PIOArduino/ESP-IDF and Arduino IDE. It supplies the complete record, mapping, topology, concrete providers, canonical Clock, dispatch/activation code and bounded lifecycle; no source-generation script is required.

1. Open the selected [Arduino](./demos/current-context-binding/PlatformIO_Arduino/platformio.ini) or [ESP-IDF](./demos/current-context-binding/PlatformIO_ESP-IDF/platformio.ini) project. Every dependency is an explicit GitHub URL. Threading and Platform use the profiling feature branch; their native concrete providers use main.
2. Read [Example.hpp](./demos/current-context-binding/PlatformIO_Arduino/src/Example.hpp) from its record definition through its `Run()` function. The three native contexts receive three different fixed records, and the seventh runtime template argument explicitly selects `Policy`.
3. Build and upload for `esp32dev` or `esp32s3`; monitor at 115200 baud. `Run()` binds one Clock, initializes, requires all registrations within its explicit two-second startup budget, dispatches ordinary/isolated work and runs three Dedicated activations. It then cooperatively stops and finalizes with a separately supplied budget.
4. Check the `THREADING_BINDING_DEMO_PASS` marker. On a real startup/finalization failure, retain the complete owner and inspect the policy's exact fixed-slot facts; the [failure contract](./docs/CONTEXT-BINDING.MD) explains continuation.

The Arduino sketch is complete once the supplied `Example.hpp` is beside it:

```cpp
#include <Arduino.h>
#include "Example.hpp"

void setup() { Example::Run(); }
void loop() { delay(1000); }
```
