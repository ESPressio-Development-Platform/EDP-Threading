#include <cassert>
#include <cstdio>
#include <cstdint>
#include <type_traits>
#include <tuple>

#include <ESPressio_Threading.hpp>

#include "../src/threading/detail/DedicatedThreadControl.hpp"
#include "../src/threading/detail/DedicatedThreadRuntime.hpp"
#include "../src/threading/detail/DedicatedThreadOwnedRuntime.hpp"
#include "../src/threading/detail/DedicatedWorkerLeaseRuntime.hpp"
#include "../src/threading/detail/DedicatedWorkerOwnedRuntime.hpp"
#include "../src/threading/detail/FacilityStorage.hpp"
#include "../src/threading/detail/ExecutionControl.hpp"
#include "../src/threading/detail/InfrastructureLifecycle.hpp"
#include "../src/threading/detail/ManagedContextRouter.hpp"
#include "../src/threading/detail/ShutdownWaitRuntime.hpp"
#include "../src/threading/detail/ShutdownCoordinator.hpp"
#include "../src/threading/detail/StaticTopologyPlan.hpp"
#include "../src/threading/detail/StaticTopologyResourceTypes.hpp"
#include "../src/threading/detail/StaticTopologyResourceStorage.hpp"
#include "../src/threading/detail/StaticTopologyOwner.hpp"
#include "../src/threading/detail/StructuralContextResolver.hpp"
#include "../src/threading/detail/TopologyResourceLookup.hpp"
#include "../src/threading/detail/ThreadingBootstrap.hpp"
#include "../src/threading/detail/TaskFacilityCore.hpp"
#include "../src/threading/detail/TaskFacilityRuntime.hpp"
#include "../src/threading/detail/TaskFacilityOwnedRuntime.hpp"
#include "../src/threading/detail/TaskPayloadAdapter.hpp"
#include "../src/threading/detail/TaskRecord.hpp"
#include "../src/threading/detail/TaskWorkerExecutionContext.hpp"
#include "../src/threading/detail/WaitRegistration.hpp"
#include "../src/threading/detail/WorkerLeaseScheduler.hpp"

namespace Test {

    namespace Framework = ESPressio::System::CompositionFramework;


    /// Deterministic test SpinLock provider used to validate lifecycle synchronization boundaries.
    class SpinLockProvider final : public Framework::Provider<
        ESPressio::Platform::Domain,
        Framework::Offers<
            Framework::Offer<
                ESPressio::Platform::Synchronization::SpinLock,
                Framework::PropertyValue<
                    ESPressio::Platform::Synchronization::SpinLockSupportsInterruptContext,
                    true
                >
            >
        >
    > {

        private:

            // Test lock state.

            /// Indicates whether the synthetic SpinLock is currently acquired.
            bool _acquired = false;

        public:

            // Construction and lifetime.

            /// Creates an initially released synthetic SpinLock.
            SpinLockProvider() noexcept = default;

            /// Prevents copying synthetic lock ownership state.
            SpinLockProvider(const SpinLockProvider&) = delete;

            /// Prevents copy assignment of synthetic lock ownership state.
            SpinLockProvider& operator =(const SpinLockProvider&) = delete;

            /// Prevents moving synthetic lock ownership state.
            SpinLockProvider(SpinLockProvider&&) = delete;

            /// Prevents move assignment of synthetic lock ownership state.
            SpinLockProvider& operator =(SpinLockProvider&&) = delete;


            // Lock operations.

            /// Acquires the synthetic SpinLock and asserts against recursive acquisition.
            void Acquire() noexcept {
                assert(
                    !_acquired
                );

                _acquired = true;
            }

            /// Releases the synthetic SpinLock and asserts that it was owned.
            ESPressio::Platform::Synchronization::SpinLockReleaseResult Release() noexcept {
                assert(
                    _acquired
                );

                _acquired = false;
                return ESPressio::Platform::Synchronization::SpinLockReleaseResult::Released;
            }


            // Interrupt-context lock operations.

            /// Acquires the synthetic SpinLock through the interrupt-context contract.
            ESPressio::Platform::Synchronization::SpinLockAcquireResult AcquireFromInterrupt() noexcept {
                Acquire();
                return ESPressio::Platform::Synchronization::SpinLockAcquireResult::Acquired;
            }

            /// Releases the synthetic SpinLock through the interrupt-context contract.
            ESPressio::Platform::Synchronization::SpinLockReleaseResult ReleaseFromInterrupt() noexcept {
                return Release();
            }

    };


    /// Reads one Boolean cancellation flag through the TaskContext type-erased predicate seam.
    inline bool CancellationFlag(
        const void* context
    ) noexcept {
        return *static_cast<const bool*>(
            context
        );
    }


    /// Caller-storage-backed execution provider used by host-only Threading ownership tests.
    class ExecutionContextProvider final : public Framework::Provider<
        ESPressio::Platform::Domain,
        Framework::Offers<
            Framework::Offer<
                ESPressio::Platform::Execution::ExecutionContext,
                Framework::PropertyValue<ESPressio::Platform::Execution::CallerSuppliedStorage, true>,
                Framework::PropertyValue<ESPressio::Platform::Execution::SupportsPriority, true>,
                Framework::PropertyValue<ESPressio::Platform::Execution::SupportsProcessorAffinity, true>,
                Framework::PropertyValue<ESPressio::Platform::Execution::SupportsStackTelemetry, false>,
                Framework::PropertyValue<ESPressio::Platform::Execution::ControlStorageBytes, 24U>,
                Framework::PropertyValue<ESPressio::Platform::Execution::ControlStorageAlignment, 8U>,
                Framework::PropertyValue<ESPressio::Platform::Execution::StackStorageAlignment, 16U>,
                Framework::PropertyValue<ESPressio::Platform::Execution::StackAllocationGranularityBytes, 32U>,
                Framework::PropertyValue<ESPressio::Platform::Execution::JoinWaitResolutionNanoseconds, 1U>
            >
        >
    > {

        private:

            // Synthetic native-context state.

            /// Indicates whether caller storage has been accepted successfully.
            bool _initialized = false;

        public:

            // Construction and lifetime.

            /// Creates an uninitialized synthetic execution provider.
            ExecutionContextProvider() noexcept = default;

            /// Prevents copying synthetic execution state.
            ExecutionContextProvider(const ExecutionContextProvider&) = delete;

            /// Prevents copy assignment of synthetic execution state.
            ExecutionContextProvider& operator =(const ExecutionContextProvider&) = delete;

            /// Prevents moving synthetic execution state.
            ExecutionContextProvider(ExecutionContextProvider&&) = delete;

            /// Prevents move assignment of synthetic execution state.
            ExecutionContextProvider& operator =(ExecutionContextProvider&&) = delete;


            // Execution lifecycle.

            /// Validates the expected caller-owned control and stack backing.
            ESPressio::Platform::Execution::ExecutionInitializationResult Initialize(
                const ESPressio::Platform::Execution::ExecutionStorage& storage,
                const ESPressio::Platform::Execution::ExecutionConfiguration&,
                ESPressio::Platform::Execution::ExecutionEntry,
                void*
            ) noexcept {
                if (
                    storage.ControlAddress == nullptr ||
                    storage.ControlBytes != 24U ||
                    storage.StackAddress == nullptr ||
                    storage.StackBytes != 128U
                ) {
                    return ESPressio::Platform::Execution::ExecutionInitializationResult::InvalidStorage;
                }

                _initialized = true;
                return ESPressio::Platform::Execution::ExecutionInitializationResult::Succeeded;
            }

            /// Starts execution only after successful initialization.
            ESPressio::Platform::Execution::ExecutionStartResult Start() noexcept {
                return _initialized
                    ? ESPressio::Platform::Execution::ExecutionStartResult::Succeeded
                    : ESPressio::Platform::Execution::ExecutionStartResult::InvalidState;
            }

            /// Joins the synthetic execution context only while it remains initialized.
            ESPressio::Platform::Execution::ExecutionJoinResult Join(
                ESPressio::Platform::Synchronization::WaitTimeout
            ) noexcept {
                return _initialized
                    ? ESPressio::Platform::Execution::ExecutionJoinResult::Succeeded
                    : ESPressio::Platform::Execution::ExecutionJoinResult::InvalidState;
            }

            /// Destroys the synthetic execution context and returns it to its initial state.
            ESPressio::Platform::Execution::ExecutionDestroyResult Destroy() noexcept {
                if (!_initialized) {
                    return ESPressio::Platform::Execution::ExecutionDestroyResult::InvalidState;
                }

                _initialized = false;
                return ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded;
            }


            // Execution inspection.

            /// Indicates that host test code is never executing inside this synthetic provider.
            bool IsCurrentContext() const noexcept {
                return false;
            }

            /// Returns unavailable stack telemetry for the synthetic provider.
            ESPressio::Platform::Execution::ExecutionStackTelemetry GetStackTelemetry() const noexcept {
                return {};
            }


            // Scheduling.

            /// Provides a no-op yield implementation for host-only ownership tests.
            static void Yield() noexcept {}

    };


    /// Minimal latched Signal provider used by deterministic host tests.
    class SignalProvider final {

        private:

            // Signal state.

            /// Indicates whether one synthetic wake notification is currently latched.
            bool _signaled = false;

        public:

            // Signal operations.

            /// Latches one wake notification.
            ESPressio::Platform::Synchronization::SignalNotifyResult Notify() noexcept {
                _signaled = true;
                return ESPressio::Platform::Synchronization::SignalNotifyResult::Signaled;
            }

            /// Consumes one latched wake notification or reports timeout when none exists.
            ESPressio::Platform::Synchronization::SignalWaitResult Wait(
                ESPressio::Platform::Synchronization::WaitTimeout
            ) noexcept {
                if (_signaled) {
                    _signaled = false;
                    return ESPressio::Platform::Synchronization::SignalWaitResult::Signaled;
                }

                return ESPressio::Platform::Synchronization::SignalWaitResult::TimedOut;
            }

    };


    /// Always-successful Mutex provider used to isolate Threading bookkeeping behavior in host tests.
    class MutexProvider final : public Framework::Provider<
        ESPressio::Platform::Domain,
        Framework::Offers<
            Framework::Offer<
                ESPressio::Platform::Synchronization::Mutex,
                Framework::PropertyValue<
                    ESPressio::Platform::Synchronization::MutexWaitResolutionNanoseconds,
                    1ULL
                >
            >
        >
    > {

        public:

            // Construction and lifetime.

            MutexProvider() noexcept = default;
            MutexProvider(const MutexProvider&) = delete;
            MutexProvider& operator =(const MutexProvider&) = delete;
            MutexProvider(MutexProvider&&) = delete;
            MutexProvider& operator =(MutexProvider&&) = delete;


            // Lock operations.

            /// Reports immediate acquisition of the synthetic Mutex.
            ESPressio::Platform::Synchronization::LockAcquireResult Acquire(
                ESPressio::Platform::Synchronization::WaitTimeout
            ) noexcept {
                return ESPressio::Platform::Synchronization::LockAcquireResult::Acquired;
            }

            /// Reports successful release of the synthetic Mutex.
            ESPressio::Platform::Synchronization::LockReleaseResult Release() noexcept {
                return ESPressio::Platform::Synchronization::LockReleaseResult::Released;
            }

    };


    /// Platform Mutex provider that deliberately fails acquisition/release for adapter-result tests.
    class FailingMutexProvider final : public Framework::Provider<
        ESPressio::Platform::Domain,
        Framework::Offers<
            Framework::Offer<
                ESPressio::Platform::Synchronization::Mutex,
                Framework::PropertyValue<
                    ESPressio::Platform::Synchronization::MutexWaitResolutionNanoseconds,
                    1ULL
                >
            >
        >
    > {

        public:

            FailingMutexProvider() noexcept = default;
            FailingMutexProvider(const FailingMutexProvider&) = delete;
            FailingMutexProvider& operator =(const FailingMutexProvider&) = delete;
            FailingMutexProvider(FailingMutexProvider&&) = delete;
            FailingMutexProvider& operator =(FailingMutexProvider&&) = delete;

            ESPressio::Platform::Synchronization::LockAcquireResult Acquire(
                ESPressio::Platform::Synchronization::WaitTimeout
            ) noexcept {
                return ESPressio::Platform::Synchronization::LockAcquireResult::ProviderFailure;
            }

            ESPressio::Platform::Synchronization::LockReleaseResult Release() noexcept {
                return ESPressio::Platform::Synchronization::LockReleaseResult::ProviderFailure;
            }

    };


    /// Fixed monotonic Clock returning the origin for deterministic wait-budget tests.
    class MonotonicClock final {

        public:

            // Clock reading.

            /// Returns the fixed monotonic origin.
            ESPressio::Clock::MonotonicTimestamp Now() const noexcept {
                return ESPressio::Clock::MonotonicTimestamp::FromNanoseconds(
                    0U
                );
            }

    };


    /// Synthetic managed-context router used by facility and waiter tests.
    class ManagedContextRouter final {

        private:

            // Wake accounting.

            /// Counts targeted wake requests routed through the synthetic context.
            std::size_t _wakeCount = 0U;

        public:

            // Context topology metadata.

            /// Number of managed contexts represented by this synthetic router.
            static constexpr std::size_t ContextCapacity = 3U;


            // Context inspection.

            /// Returns the first dense managed-context index as the active synthetic context.
            std::optional<std::uint8_t> CurrentContextIndex() const noexcept {
                return static_cast<std::uint8_t>(0U);
            }

            /// Indicates that the synthetic managed context has not been interrupted.
            bool IsInterrupted(
                std::uint8_t
            ) const noexcept {
                return false;
            }


            // Wake operations.

            /// Reports timeout for synthetic waits unless a higher-level test supplies another wake path.
            ESPressio::Platform::Synchronization::SignalWaitResult Wait(
                std::uint8_t,
                ESPressio::Platform::Synchronization::WaitTimeout
            ) noexcept {
                return ESPressio::Platform::Synchronization::SignalWaitResult::TimedOut;
            }

            /// Records one targeted wake for the supplied managed context.
            ESPressio::Platform::Synchronization::SignalNotifyResult Wake(
                std::uint8_t
            ) noexcept {
                ++_wakeCount;
                return ESPressio::Platform::Synchronization::SignalNotifyResult::Signaled;
            }


            // Wake inspection.

            /// Returns the number of targeted wakes routed so far.
            std::size_t WakeCount() const noexcept {
                return _wakeCount;
            }

    };


    /// Managed-context router that deliberately fails every targeted wake.
    class FailingManagedContextRouter final {

        public:

            // Context topology metadata.

            /// Number of managed contexts represented by this synthetic router.
            static constexpr std::size_t ContextCapacity = 3U;


            // Context inspection.

            /// Returns the first dense managed-context index as the active synthetic context.
            std::optional<std::uint8_t> CurrentContextIndex() const noexcept {
                return static_cast<std::uint8_t>(0U);
            }

            /// Indicates that the synthetic managed context has not been interrupted.
            bool IsInterrupted(
                std::uint8_t
            ) const noexcept {
                return false;
            }


            // Wake operations.

            /// Reports timeout for synthetic waits.
            ESPressio::Platform::Synchronization::SignalWaitResult Wait(
                std::uint8_t,
                ESPressio::Platform::Synchronization::WaitTimeout
            ) noexcept {
                return ESPressio::Platform::Synchronization::SignalWaitResult::TimedOut;
            }

            /// Deliberately reports targeted-wake provider failure.
            ESPressio::Platform::Synchronization::SignalNotifyResult Wake(
                std::uint8_t
            ) noexcept {
                return ESPressio::Platform::Synchronization::SignalNotifyResult::ProviderFailure;
            }

    };


    /// Move-only result object used to verify exact destruction behavior.
    struct LifetimeResult final {

        // Shared destruction accounting.

        /// Counts active LifetimeResult instances whose destructors performed semantic destruction.
        inline static std::size_t DestructionCount = 0U;


        // Instance lifetime state.

        /// Indicates whether this instance still owns one destruction-accounting interest.
        bool Active = true;


        // Construction and lifetime.

        /// Creates an active result instance.
        LifetimeResult() noexcept = default;

        /// Transfers destruction-accounting ownership from another result instance.
        LifetimeResult(
            LifetimeResult&& other
        ) noexcept :
            Active(other.Active) {
            other.Active = false;
        }

        /// Prevents duplicating destruction-accounting ownership.
        LifetimeResult(const LifetimeResult&) = delete;

        /// Prevents copy assignment of destruction-accounting ownership.
        LifetimeResult& operator =(const LifetimeResult&) = delete;

        /// Prevents move assignment because only construction transfer is required by this test value.
        LifetimeResult& operator =(LifetimeResult&&) = delete;

        /// Records destruction exactly once for the active ownership instance.
        ~LifetimeResult() {
            if (Active) {
                ++DestructionCount;
            }
        }

    };


    /// Move-only callable used to verify exact callable destruction and result publication.
    struct LifetimeCallable final {

        // Shared destruction accounting.

        /// Counts active callable instances whose destructors performed semantic destruction.
        inline static std::size_t DestructionCount = 0U;


        // Instance lifetime state.

        /// Indicates whether this callable still owns one destruction-accounting interest.
        bool Active = true;


        // Construction and lifetime.

        /// Creates an active callable instance.
        LifetimeCallable() noexcept = default;

        /// Transfers destruction-accounting ownership from another callable instance.
        LifetimeCallable(
            LifetimeCallable&& other
        ) noexcept :
            Active(other.Active) {
            other.Active = false;
        }

        /// Prevents duplicating callable destruction-accounting ownership.
        LifetimeCallable(const LifetimeCallable&) = delete;

        /// Prevents copy assignment of callable destruction-accounting ownership.
        LifetimeCallable& operator =(const LifetimeCallable&) = delete;

        /// Prevents move assignment because only construction transfer is required by this test callable.
        LifetimeCallable& operator =(LifetimeCallable&&) = delete;

        /// Records callable destruction exactly once for the active ownership instance.
        ~LifetimeCallable() {
            if (Active) {
                ++DestructionCount;
            }
        }


        // Invocation.

        /// Produces a fresh lifetime-tracked Task result.
        LifetimeResult operator ()() noexcept {
            return LifetimeResult{};
        }

    };


    /// Synthetic Task resource used to validate shutdown cancellation traversal.
    class ShutdownTaskResource final {

        public:

            // Shutdown test state.

            /// Indicates whether shutdown cancellation traversal reached this resource.
            bool CancellationStarted = false;

            /// Indicates whether the synthetic Task resource currently reports execution quiescence.
            bool Quiescent = true;


            // Shutdown operations.

            /// Records that shutdown cancellation has begun.
            ESPressio::Threading::Detail::TaskFacilityShutdownCancellationResult BeginShutdownCancellation() noexcept {
                CancellationStarted = true;
                return ESPressio::Threading::Detail::TaskFacilityShutdownCancellationResult::Applied;
            }

            /// Indicates whether this synthetic Task resource is execution-quiescent.
            bool IsExecutionQuiescent() noexcept {
                return Quiescent;
            }

    };


    /// Synthetic Dedicated Thread resource used to validate shutdown stop traversal.
    class ShutdownThreadResource final {

        public:

            // Shutdown test state.

            /// Indicates whether cooperative stop was requested.
            bool StopRequested = false;

            /// Indicates whether the synthetic Dedicated Thread currently reports execution quiescence.
            bool Quiescent = true;


            // Shutdown operations.

            /// Records a cooperative stop request.
            ESPressio::Threading::ThreadStopRequestResult RequestStop() noexcept {
                StopRequested = true;
                return ESPressio::Threading::ThreadStopRequestResult::Accepted;
            }

            /// Indicates whether this synthetic Dedicated Thread is execution-quiescent.
            bool IsExecutionQuiescent() noexcept {
                return Quiescent;
            }

    };


    /// Synthetic infrastructure resource used to validate transactional Start rollback.
    class LifecycleResource final {

        private:

            // Configured failure behavior.

            /// Indicates whether StartInfrastructure should simulate provider failure.
            bool _failStart;

        public:

            // Lifecycle call accounting.

            /// Counts infrastructure Start attempts.
            std::size_t StartCount = 0U;

            /// Counts infrastructure termination requests.
            std::size_t TerminationWakeCount = 0U;

            /// Counts infrastructure Join attempts.
            std::size_t JoinCount = 0U;

            /// Counts infrastructure Destroy attempts.
            std::size_t DestroyCount = 0U;


            // Construction.

            /// Creates one lifecycle resource with optional Start failure injection.
            explicit LifecycleResource(
                bool failStart = false
            ) noexcept :
                _failStart(failStart) {}


            // Infrastructure lifecycle.

            /// Starts synthetic infrastructure or returns the configured failure.
            ESPressio::Platform::Execution::ExecutionStartResult StartInfrastructure() noexcept {
                ++StartCount;

                return _failStart
                    ? ESPressio::Platform::Execution::ExecutionStartResult::ProviderFailure
                    : ESPressio::Platform::Execution::ExecutionStartResult::Succeeded;
            }

            /// Records one cooperative infrastructure termination request.
            ESPressio::Platform::Synchronization::SignalNotifyResult RequestInfrastructureTermination() noexcept {
                ++TerminationWakeCount;
                return ESPressio::Platform::Synchronization::SignalNotifyResult::Signaled;
            }

            /// Records one infrastructure Join and reports success.
            ESPressio::Platform::Execution::ExecutionJoinResult JoinInfrastructure(
                ESPressio::Platform::Synchronization::WaitTimeout
            ) noexcept {
                ++JoinCount;
                return ESPressio::Platform::Execution::ExecutionJoinResult::Succeeded;
            }

            /// Records one infrastructure Destroy and reports success.
            ESPressio::Platform::Execution::ExecutionDestroyResult DestroyInfrastructure() noexcept {
                ++DestroyCount;
                return ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded;
            }

    };


    /// Semantic identity used by Dedicated Thread handle tests.
    struct DedicatedThreadIdentity final {};


    /// Semantic identity used to validate keyed ordinary-context mutex composition.
    struct EventMutexIdentity final {};


    /// Semantic identity intentionally absent from the test topology.
    struct UndeclaredThreadIdentity final {};


    /// Unsupported execution-property marker used by compile-time validation tests.
    struct UnknownExecutionProperty final {};


    /// Application callable bound to the synthetic Dedicated Thread.
    struct DedicatedCallable final {

        // Invocation.

        /// Observes the current cooperative-stop predicate without retaining runtime state.
        void operator ()(
            ESPressio::Threading::ThreadContext& context
        ) noexcept {
            static_cast<void>(
                context.IsStopRequested()
            );
        }

    };


    /// Semantic identity of the ordinary Task facility used throughout foundation tests.
    struct OrdinaryPool final {};


    /// Semantic identity of the Dedicated Thread used for telemetry-oriented topology checks.
    struct TelemetryThread final {};


    /// Shared intrusive queue Type used by queue-behavior tests.
    using QueueTopology = ESPressio::Threading::Detail::TaskRecordQueue<3U>;

    /// Strong queue-link identity used by the shared intrusive queue.
    using QueueTopologyIndex = typename QueueTopology::Index;


    /// Minimal record providing intrusive queue linkage for queue-behavior tests.
    struct QueueRecord final {

        // Queue linkage.

        /// Compact intrusive queue-link storage.
        QueueTopologyIndex QueueLink = QueueTopologyIndex::Invalid();


        // Queue-link operations.

        /// Stores the next queued record index.
        void SetQueueNext(
            QueueTopologyIndex recordIndex
        ) noexcept {
            QueueLink = recordIndex;
        }

        /// Returns the next queued record index.
        QueueTopologyIndex QueueNext() const noexcept {
            return QueueLink;
        }

    };


    /// Stateless callable returning a deterministic integer result.
    struct ReturningCallable final {

        // Invocation.

        /// Produces one deterministic test result.
        int operator ()() const noexcept {
            return 42;
        }

    };


    /// Callable that acknowledges cooperative Task cancellation through TaskCompletion.
    struct CancellationAwareCallable final {

        // Invocation.

        /// Acknowledges cooperative cancellation when requested.
        ESPressio::Threading::TaskCompletion<int> operator ()(
            ESPressio::Threading::TaskContext& context
        ) const {
            if (context.IsCancellationRequested()) {
                return ESPressio::Threading::TaskCompletion<int>::Cancelled();
            }

            return ESPressio::Threading::TaskCompletion<int>::Completed(
                7
            );
        }

    };


    using Topology = ESPressio::Threading::ThreadingTopology<
        ESPressio::Threading::TaskExecutionFacility<
            OrdinaryPool,
            ESPressio::Threading::TaskRecordCapacity<8U>,
            ESPressio::Threading::CallableCapacity<64U>,
            ESPressio::Threading::ResultCapacity<32U>,
            ESPressio::Threading::Workers<
                ESPressio::Threading::Worker<
                    ESPressio::Threading::StackCapacity<4096U>,
                    ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::Normal>,
                    ESPressio::Threading::AnyAffinity
                >
            >
        >,
        ESPressio::Threading::DedicatedWorkerLease<
            ReturningCallable,
            ESPressio::Threading::TaskRecordCapacity<3U>,
            ESPressio::Threading::CallableCapacity<32U>,
            ESPressio::Threading::ResultCapacity<16U>,
            ESPressio::Threading::StackCapacity<2048U>,
            ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::Critical>,
            ESPressio::Threading::AnyAffinity
        >,
        ESPressio::Threading::DedicatedThread<
            TelemetryThread,
            ESPressio::Threading::StackCapacity<4096U>,
            ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::High>,
            ESPressio::Threading::AnyAffinity
        >
    >;


    using HeterogeneousPool = ESPressio::Threading::ThreadingTopology<
        ESPressio::Threading::TaskExecutionFacility<
            OrdinaryPool,
            ESPressio::Threading::TaskRecordCapacity<4U>,
            ESPressio::Threading::CallableCapacity<32U>,
            ESPressio::Threading::ResultCapacity<16U>,
            ESPressio::Threading::Workers<
                ESPressio::Threading::Worker<
                    ESPressio::Threading::StackCapacity<2048U>,
                    ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::Low>,
                    ESPressio::Threading::Affinity<0U>
                >,
                ESPressio::Threading::Worker<
                    ESPressio::Threading::StackCapacity<4096U>,
                    ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::High>,
                    ESPressio::Threading::Affinity<1U>
                >
            >
        >
    >;

    using HeterogeneousFacilityDeclaration = std::tuple_element_t<
        0U,
        typename HeterogeneousPool::Resources
    >;

    using HeterogeneousOwnedRuntime =
        ESPressio::Threading::Detail::TaskFacilityOwnedRuntime<
            HeterogeneousFacilityDeclaration,
            ManagedContextRouter,
            ExecutionContextProvider,
            MutexProvider,
            0U,
            ManagedContextRouter::ContextCapacity
        >;

    using HeterogeneousResolver =
        ESPressio::Threading::Detail::StructuralContextResolver<
            ManagedContextRouter::ContextCapacity,
            HeterogeneousOwnedRuntime
        >;

    static_assert(
        sizeof(HeterogeneousResolver) == sizeof(HeterogeneousOwnedRuntime*),
        "Structural context resolution must retain only static resource references, not a context pointer registry"
    );


    static_assert(
        HeterogeneousOwnedRuntime::WorkerCount == 2U,
        "Owned Task facility runtime must materialize every heterogeneous Worker declaration"
    );


    using FirstHeterogeneousWorker =
        ESPressio::Threading::Detail::FacilityWorkerDescriptor<
            HeterogeneousPool,
            0U,
            0U
        >;

    using SecondHeterogeneousWorker =
        ESPressio::Threading::Detail::FacilityWorkerDescriptor<
            HeterogeneousPool,
            0U,
            1U
        >;

    static_assert(
        FirstHeterogeneousWorker::ContextIndex == 0U &&
        FirstHeterogeneousWorker::Properties::StackCapacity == 2048U &&
        FirstHeterogeneousWorker::Properties::Priority == ESPressio::Threading::ThreadPriority::Low,
        "First heterogeneous Worker must preserve its own topology properties and dense index"
    );

    static_assert(
        SecondHeterogeneousWorker::ContextIndex == 1U &&
        SecondHeterogeneousWorker::Properties::StackCapacity == 4096U &&
        SecondHeterogeneousWorker::Properties::Priority == ESPressio::Threading::ThreadPriority::High,
        "Second heterogeneous Worker must preserve its own topology properties and dense index"
    );


    using TestTaskRecord = ESPressio::Threading::Detail::TaskRecord<
        32U,
        16U,
        8U,
        4U
    >;

    /// Test policy retains the full Trace identity and an acceptance coordinate by value.
    struct QueueProbe final {
        static constexpr bool Enabled = true;
        struct Metadata final {
            std::uint64_t Origin;
            std::uint64_t Admission;
            std::uint64_t Queue;
            std::uint64_t AcceptedAt;
        };

        inline static std::uint64_t Attempts = 0;
        inline static std::uint64_t Accepted = 0;
        inline static std::uint64_t Rejected = 0;
        inline static std::uint64_t Abandoned = 0;
        inline static std::uint64_t Dispatches = 0;
        inline static std::uint64_t Ended = 0;
        inline static std::uint64_t Cancelled = 0;

        static std::uint64_t BeginAdmission() noexcept { return ++Attempts; }
        static Metadata AcceptAdmission(std::uint64_t attempt) noexcept {
            ++Accepted;
            return {17U, attempt, 21U, attempt + 100U};
        }
        static void RejectAdmission(std::uint64_t, ESPressio::Threading::TaskQueueRejection reason) noexcept {
            assert(reason == ESPressio::Threading::TaskQueueRejection::Capacity);
            ++Rejected;
        }
        static void Abandon(const Metadata& metadata) noexcept {
            assert(metadata.Origin == 17U && metadata.Queue == 21U);
            ++Abandoned;
        }
        static std::uint64_t BeginDispatch(const Metadata& metadata) noexcept {
            assert(metadata.Origin == 17U && metadata.Queue == 21U);
            assert(metadata.AcceptedAt == metadata.Admission + 100U);
            ++Dispatches;
            return metadata.Admission;
        }
        static void EndDispatch(std::uint64_t dispatch, ESPressio::Threading::TaskQueueInvocationEnd outcome) noexcept {
            assert(dispatch != 0U);
            ++Ended;
            if (outcome == ESPressio::Threading::TaskQueueInvocationEnd::Cancelled) { ++Cancelled; }
        }
    };


    using ObservedCore = ESPressio::Threading::Detail::TaskFacilityCore<1U, 32U, 16U, 4U, QueueProbe>;
    using DefaultCore = ESPressio::Threading::Detail::TaskFacilityCore<1U, 32U, 16U, 4U>;
    static_assert(sizeof(ObservedCore::Record) >= sizeof(DefaultCore::Record) + sizeof(QueueProbe::Metadata));

    using TestFacilityCore = ESPressio::Threading::Detail::TaskFacilityCore<
        3U,
        32U,
        16U,
        4U
    >;


    using ResolvedWorkerProperties = ESPressio::Threading::ResourceProperties<
        ESPressio::Threading::StackCapacity<4096U>,
        ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::High>,
        ESPressio::Threading::Affinity<1U>
    >;

    static_assert(
        ResolvedWorkerProperties::StackCapacity == 4096U &&
        ResolvedWorkerProperties::Priority == ESPressio::Threading::ThreadPriority::High,
        "Execution resource properties must resolve directly into concrete Platform configuration"
    );


    static_assert(
        ESPressio::Threading::Detail::ValidExecutionResourceProperties<
            ESPressio::Threading::StackCapacity<4096U>,
            ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::Normal>,
            ESPressio::Threading::AnyAffinity
        >::Value,
        "One declaration per execution-resource property category must remain valid"
    );

    static_assert(
        !ESPressio::Threading::Detail::ValidExecutionResourceProperties<
            ESPressio::Threading::StackCapacity<2048U>,
            ESPressio::Threading::StackCapacity<4096U>
        >::Value,
        "Duplicate StackCapacity declarations must be rejected"
    );

    static_assert(
        !ESPressio::Threading::Detail::ValidExecutionResourceProperties<
            ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::Low>,
            ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::High>
        >::Value,
        "Duplicate Priority declarations must be rejected"
    );

    static_assert(
        !ESPressio::Threading::Detail::ValidExecutionResourceProperties<
            ESPressio::Threading::AnyAffinity,
            ESPressio::Threading::Affinity<0U>
        >::Value,
        "Conflicting affinity declarations must be rejected"
    );


    using TopologyPlan = ESPressio::Threading::Detail::StaticTopologyPlan<Topology>;

    static_assert(
        TopologyPlan::Resource<0U>::FirstContextIndex == 0U &&
        TopologyPlan::Resource<0U>::ContextCount == 1U,
        "First Task facility must own the first dense managed-context range"
    );

    static_assert(
        TopologyPlan::Resource<1U>::FirstContextIndex == 1U &&
        TopologyPlan::Resource<1U>::ContextCount == 1U,
        "Dedicated Worker must follow the preceding facility range without a runtime registry"
    );

    static_assert(
        TopologyPlan::Resource<2U>::FirstContextIndex == 2U &&
        TopologyPlan::Resource<2U>::ContextCount == 1U,
        "Dedicated Thread must follow the Dedicated Worker range without a runtime registry"
    );

    static_assert(
        TopologyPlan::ManagedExecutionContextCount == 3U,
        "Static topology plan must preserve the topology-wide managed-context count"
    );


    static_assert(
        Topology::HasTaskExecution,
        "Topology containing a Task facility must advertise Task execution"
    );

    static_assert(
        Topology::HasDedicatedThreadExecution,
        "Topology containing a Dedicated Thread must advertise Dedicated Thread execution"
    );

    static_assert(
        Topology::HasDedicatedWorkerLease &&
        Topology::TaskFacilityCount == 1U &&
        Topology::DedicatedWorkerLeaseCount == 1U &&
        Topology::DedicatedThreadCount == 1U &&
        Topology::ManagedExecutionContextCount == 3U,
        "Topology must expose compile-time execution-resource counts without runtime registry state"
    );

    static_assert(
        ESPressio::Threading::SatisfiesThreadingRequirement<
            Topology,
            ESPressio::Threading::TaskPoolRequirement<OrdinaryPool>
        >,
        "Topology must satisfy requirements for its configured Task Pool identity"
    );

    static_assert(
        ESPressio::Threading::SatisfiesThreadingRequirement<
            Topology,
            ESPressio::Threading::DedicatedWorkerRequirement<ReturningCallable>
        >,
        "Topology must satisfy requirements for its configured DedicatedWorkerLease identity"
    );

    static_assert(
        ESPressio::Threading::SatisfiesThreadingRequirement<
            Topology,
            ESPressio::Threading::DedicatedThreadRequirement<TelemetryThread>
        >,
        "Topology must satisfy requirements for its configured Dedicated Thread identity"
    );

    static_assert(
        ESPressio::Threading::SatisfiesThreadingRequirement<
            Topology,
            ESPressio::Threading::TaskPoolRequirement<
                OrdinaryPool,
                ESPressio::Threading::MinimumStackCapacity<4096U>,
                ESPressio::Threading::MinimumWorkerConcurrency<1U>,
                ESPressio::Threading::MinimumPriority<ESPressio::Threading::ThreadPriority::Normal>,
                ESPressio::Threading::RequiredAffinity<ESPressio::Threading::AnyAffinity>
            >
        >,
        "Task Pool requirements must validate Worker stack/concurrency/priority/affinity"
    );

    static_assert(
        !ESPressio::Threading::SatisfiesThreadingRequirement<
            Topology,
            ESPressio::Threading::TaskPoolRequirement<
                OrdinaryPool,
                ESPressio::Threading::MinimumWorkerConcurrency<2U>
            >
        >,
        "Task Pool requirement must reject insufficient Worker concurrency"
    );

    static_assert(
        ESPressio::Threading::SatisfiesThreadingRequirement<
            Topology,
            ESPressio::Threading::DedicatedWorkerRequirement<
                ReturningCallable,
                ESPressio::Threading::MinimumStackCapacity<2048U>,
                ESPressio::Threading::MinimumWorkerConcurrency<1U>,
                ESPressio::Threading::MinimumPriority<ESPressio::Threading::ThreadPriority::Critical>,
                ESPressio::Threading::RequiredAffinity<ESPressio::Threading::AnyAffinity>
            >
        >,
        "DedicatedWorkerLease requirements must validate its fixed one-Worker entitlement"
    );

    static_assert(
        !ESPressio::Threading::SatisfiesThreadingRequirement<
            Topology,
            ESPressio::Threading::DedicatedWorkerRequirement<
                ReturningCallable,
                ESPressio::Threading::MinimumWorkerConcurrency<2U>
            >
        >,
        "DedicatedWorkerLease must reject requirements above its fixed cardinality of one"
    );

    static_assert(
        ESPressio::Threading::SatisfiesThreadingRequirement<
            Topology,
            ESPressio::Threading::DedicatedThreadRequirement<
                TelemetryThread,
                ESPressio::Threading::MinimumStackCapacity<4096U>,
                ESPressio::Threading::MinimumPriority<ESPressio::Threading::ThreadPriority::High>,
                ESPressio::Threading::RequiredAffinity<ESPressio::Threading::AnyAffinity>
            >
        >,
        "Dedicated Thread requirements must validate stack/priority/affinity"
    );


    static_assert(
        sizeof(ESPressio::Threading::Detail::TaskControl) == 1U,
        "Task intrinsic control must remain one byte"
    );

    static_assert(
        sizeof(ESPressio::Threading::Detail::DedicatedThreadControl) == 1U,
        "Dedicated Thread intrinsic control must remain one byte"
    );

    static_assert(
        sizeof(ESPressio::Threading::ThreadContext) == 2U * sizeof(void*),
        "ThreadContext wake/wait support must retain only resource + static operations pointers"
    );

    static_assert(
        sizeof(ESPressio::Threading::Detail::TaskRecordAvailabilitySet<10U>) == 2U,
        "Ten Task availability bits must occupy exactly two bytes"
    );

    static_assert(
        sizeof(ESPressio::Threading::Detail::TaskRecordQueue<3U>) == 2U,
        "Three-record Task queue endpoints must occupy two one-byte indices"
    );

    static_assert(
        TestTaskRecord::PayloadCapacity == 32U,
        "Task record payload must use the larger callable/result capacity"
    );

    using ContextIndex = ESPressio::Threading::Detail::ExecutionContextIndexTraits<4U>::Type;

    using TaskRegistration = ESPressio::Threading::Detail::TaskWaitRegistration<
        ESPressio::Threading::Detail::TopologyIndexTraits<
            ESPressio::Threading::Detail::TaskRecordIndexSpace,
            8U
        >::Storage,
        ContextIndex
    >;

    static_assert(
        sizeof(ContextIndex) == 1U,
        "Four managed execution contexts must use a one-byte wake-routing index"
    );

    static_assert(
        sizeof(ESPressio::Threading::Detail::RegistrationSet<TaskRegistration, 4U>) ==
        sizeof(TaskRegistration) * 4U,
        "RegistrationSet must contain only target-owned registration records"
    );

    using TestFacilityRuntime = ESPressio::Threading::Detail::TaskFacilityRuntime<
        3U,
        32U,
        16U,
        1U,
        1U,
        ManagedContextRouter::ContextCapacity,
        MutexProvider,
        ManagedContextRouter
    >;


    using FailingWakeFacilityRuntime = ESPressio::Threading::Detail::TaskFacilityRuntime<
        3U,
        32U,
        16U,
        1U,
        1U,
        FailingManagedContextRouter::ContextCapacity,
        MutexProvider,
        FailingManagedContextRouter
    >;


    using CurrentWorkerFailingWakeFacilityRuntime = ESPressio::Threading::Detail::TaskFacilityRuntime<
        3U,
        32U,
        16U,
        1U,
        0U,
        FailingManagedContextRouter::ContextCapacity,
        MutexProvider,
        FailingManagedContextRouter
    >;


    using TestWorkerExecutionContext = ESPressio::Threading::Detail::TaskWorkerExecutionContext<
        ExecutionContextProvider,
        100U,
        TestFacilityRuntime,
        ManagedContextRouter
    >;


    static_assert(
        TestWorkerExecutionContext::ControlBackingBytes() == 24U,
        "Worker control backing must follow provider-declared physical storage"
    );

    static_assert(
        TestWorkerExecutionContext::StackBackingBytes() == 128U,
        "Worker stack backing must round semantic capacity to provider granularity"
    );


    using TestDedicatedWorkerLeaseRuntime = ESPressio::Threading::Detail::DedicatedWorkerLeaseRuntime<
        ReturningCallable,
        3U,
        32U,
        16U,
        100U,
        1U,
        ManagedContextRouter::ContextCapacity,
        MutexProvider,
        ExecutionContextProvider,
        ManagedContextRouter
    >;


    static_assert(
        TestDedicatedWorkerLeaseRuntime::WorkerCount == 1U,
        "DedicatedWorkerLease cardinality must remain exactly one Worker"
    );

    static_assert(
        TestDedicatedWorkerLeaseRuntime::RecordCapacity() == 3U,
        "DedicatedWorkerLease must retain its explicitly bounded isolated FIFO population"
    );


    using TestDedicatedThreadRuntime = ESPressio::Threading::Detail::DedicatedThreadRuntime<
        DedicatedThreadIdentity,
        DedicatedCallable,
        100U,
        ManagedContextRouter::ContextCapacity,
        MutexProvider,
        ExecutionContextProvider,
        ManagedContextRouter
    >;


    using FailingWakeDedicatedThreadRuntime = ESPressio::Threading::Detail::DedicatedThreadRuntime<
        DedicatedThreadIdentity,
        DedicatedCallable,
        100U,
        FailingManagedContextRouter::ContextCapacity,
        MutexProvider,
        ExecutionContextProvider,
        FailingManagedContextRouter
    >;


    using PublicWakeSet = ESPressio::Threading::Detail::ManagedContextWakeSet<
        1U,
        SignalProvider
    >;

    using PublicWakeRouter = ESPressio::Threading::Detail::ManagedContextRouter<
        1U,
        SignalProvider
    >;

    using PublicWakeDedicatedThreadRuntime = ESPressio::Threading::Detail::DedicatedThreadRuntime<
        DedicatedThreadIdentity,
        DedicatedCallable,
        100U,
        PublicWakeRouter::ContextCapacity,
        MutexProvider,
        ExecutionContextProvider,
        PublicWakeRouter
    >;

    using TestOrdinaryMutex = ESPressio::Threading::OrdinaryMutexProvider<
        EventMutexIdentity,
        MutexProvider
    >;

    using FailingOrdinaryMutex = ESPressio::Threading::OrdinaryMutexProvider<
        EventMutexIdentity,
        FailingMutexProvider
    >;

    static_assert(
        TestOrdinaryMutex::CompositionOffers::template Contains<
            ESPressio::Threading::OrdinaryMutex<EventMutexIdentity>
        >,
        "OrdinaryMutexProvider must publish its keyed Threading capability"
    );


    using DedicatedWorkerDeclaration = ESPressio::Threading::DedicatedWorkerLease<
        ReturningCallable,
        ESPressio::Threading::TaskRecordCapacity<3U>,
        ESPressio::Threading::CallableCapacity<32U>,
        ESPressio::Threading::ResultCapacity<16U>,
        ESPressio::Threading::StackCapacity<100U>,
        ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::Critical>,
        ESPressio::Threading::AnyAffinity
    >;

    static_assert(
        DedicatedWorkerDeclaration::RecordCapacity == 3U &&
        DedicatedWorkerDeclaration::CallableStorageCapacity == 32U &&
        DedicatedWorkerDeclaration::ResultStorageCapacity == 16U,
        "Dedicated Worker declaration must resolve bounded facility storage"
    );

    using TestDedicatedWorkerOwnedRuntime =
        ESPressio::Threading::Detail::DedicatedWorkerOwnedRuntime<
            DedicatedWorkerDeclaration,
            ManagedContextRouter,
            ExecutionContextProvider,
            MutexProvider,
            1U,
            ManagedContextRouter::ContextCapacity
        >;

    using DedicatedThreadDeclaration = ESPressio::Threading::DedicatedThread<
        DedicatedThreadIdentity,
        ESPressio::Threading::StackCapacity<100U>,
        ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::High>,
        ESPressio::Threading::AnyAffinity
    >;

    using DedicatedThreadBindingType = decltype(
        ESPressio::Threading::BindDedicatedThread<DedicatedThreadIdentity>(
            DedicatedCallable{}
        )
    );

    static_assert(
        ESPressio::Threading::Detail::DedicatedThreadBindingCount<
            DedicatedThreadIdentity,
            DedicatedThreadBindingType
        >::Value == 1U,
        "Dedicated Thread callable binding must resolve by semantic Thread identity"
    );


    using TestDedicatedThreadOwnedRuntime =
        ESPressio::Threading::Detail::DedicatedThreadOwnedRuntime<
            DedicatedThreadDeclaration,
            DedicatedCallable,
            ManagedContextRouter,
            ExecutionContextProvider,
            MutexProvider,
            2U,
            ManagedContextRouter::ContextCapacity
        >;


    using EmptyTopology = ESPressio::Threading::ThreadingTopology<>;

    static_assert(
        EmptyTopology::ResourceCount == 0U &&
        EmptyTopology::ManagedExecutionContextCount == 0U,
        "The optional empty Threading topology must remain valid"
    );

    using EmptyBindings = std::tuple<>;

    using EmptyWakeSet =
        ESPressio::Threading::Detail::ManagedContextWakeSet<
            0U,
            SignalProvider
        >;

    using EmptyRouter =
        ESPressio::Threading::Detail::ManagedContextRouter<
            0U,
            SignalProvider
        >;

    using EmptyResolver =
        ESPressio::Threading::Detail::StructuralContextResolver<
            0U
        >;

    static_assert(
        sizeof(EmptyWakeSet) == 1U &&
        sizeof(EmptyRouter) == 1U &&
        sizeof(EmptyResolver) == 1U,
        "Empty Threading topology support must compile away wake/router/resolver storage"
    );


    using EmptyShutdownWait =
        ESPressio::Threading::Detail::ShutdownWaitRuntime<
            ESPressio::Threading::Detail::InfrastructureLifecycle<SpinLockProvider>,
            0U,
            MutexProvider,
            EmptyRouter
        >;

    static_assert(
        sizeof(EmptyShutdownWait) == sizeof(void*),
        "Empty Threading topology must not reserve waiter or mutex provider storage"
    );

    static_assert(
        std::is_same_v<
            decltype(
                std::declval<EmptyShutdownWait&>().WakeCompleted()
            ),
            ESPressio::Threading::Detail::ShutdownWaitWakeResult
        >,
        "Empty-topology shutdown completion wake must expose its typed outcome"
    );


    using ManagedShutdownWait =
        ESPressio::Threading::Detail::ShutdownWaitRuntime<
            ESPressio::Threading::Detail::InfrastructureLifecycle<SpinLockProvider>,
            ManagedContextRouter::ContextCapacity,
            MutexProvider,
            ManagedContextRouter
        >;

    static_assert(
        std::is_same_v<
            decltype(
                std::declval<ManagedShutdownWait&>().WakeCompleted()
            ),
            ESPressio::Threading::Detail::ShutdownWaitWakeResult
        >,
        "Managed shutdown completion wake must expose its typed provider outcome"
    );


    using EmptyOwner =
        ESPressio::Threading::Detail::StaticTopologyOwner<
            EmptyTopology,
            EmptyBindings,
            SignalProvider,
            ExecutionContextProvider,
            SpinLockProvider,
            MutexProvider
        >;


    using MixedOwnedTopology = ESPressio::Threading::ThreadingTopology<
        std::tuple_element_t<
            0U,
            typename HeterogeneousPool::Resources
        >,
        DedicatedWorkerDeclaration,
        DedicatedThreadDeclaration
    >;

    using MixedOwnedBindings = std::tuple<
        DedicatedThreadBindingType
    >;

    using PublicMixedRuntime =
        ESPressio::Threading::StaticThreadingRuntime<
            MixedOwnedTopology,
            MixedOwnedBindings,
            SignalProvider,
            ExecutionContextProvider,
            SpinLockProvider,
            MutexProvider
        >;

    static_assert(
        !std::is_copy_constructible_v<PublicMixedRuntime> &&
        !std::is_move_constructible_v<PublicMixedRuntime>,
        "Static Threading runtime ownership must remain address-stable"
    );


    using MixedOwnedResources =
        ESPressio::Threading::Detail::OwnedResourceTuple<
            MixedOwnedTopology,
            MixedOwnedBindings,
            ManagedContextRouter,
            ExecutionContextProvider,
            MutexProvider
        >;

    static_assert(
        !ESPressio::Threading::Detail::ValidDedicatedThreadBindings<
            MixedOwnedTopology,
            std::tuple<UnknownExecutionProperty>
        >::Value,
        "Dedicated Thread binding tuples must reject arbitrary non-binding Types"
    );

    static_assert(
        ESPressio::Threading::Detail::ValidDedicatedThreadBindings<
            MixedOwnedTopology,
            MixedOwnedBindings
        >::Value,
        "Every Dedicated Thread must have exactly one declared callable binding"
    );

    static_assert(
        !ESPressio::Threading::Detail::ValidExecutionResourceProperties<
            UnknownExecutionProperty
        >::Value,
        "Unknown execution resource properties must be rejected"
    );

    static_assert(
        ESPressio::Threading::Detail::ValidExecutionResourceProperties<
            ESPressio::Threading::StackCapacity<2048U>,
            ESPressio::Threading::Priority<ESPressio::Threading::ThreadPriority::High>,
            ESPressio::Threading::Affinity<1U>
        >::Value,
        "Known execution resource properties must remain valid"
    );


    static_assert(
        !ESPressio::Threading::Detail::ValidDedicatedThreadBindings<
            MixedOwnedTopology,
            std::tuple<
                DedicatedThreadBindingType,
                ESPressio::Threading::DedicatedThreadBinding<
                    UndeclaredThreadIdentity,
                    DedicatedCallable
                >
            >
        >::Value,
        "Callable bindings for undeclared Dedicated Threads must be rejected"
    );


    static_assert(
        ESPressio::Threading::Detail::TaskFacilityResourceIndex<
            MixedOwnedTopology,
            OrdinaryPool
        > == 0U,
        "Task facilities must be addressable by semantic Pool identity"
    );

    static_assert(
        ESPressio::Threading::Detail::DedicatedWorkerResourceIndex<
            MixedOwnedTopology,
            ReturningCallable
        > == 1U,
        "Dedicated Worker leases must be addressable by semantic Task identity"
    );

    static_assert(
        ESPressio::Threading::Detail::DedicatedThreadResourceIndex<
            MixedOwnedTopology,
            DedicatedThreadIdentity
        > == 2U,
        "Dedicated Threads must be addressable by semantic Thread identity"
    );


    using MixedActualRouter =
        ESPressio::Threading::Detail::ManagedContextRouter<
            MixedOwnedTopology::ManagedExecutionContextCount,
            SignalProvider
        >;

    using MixedOwnedStorage =
        ESPressio::Threading::Detail::StaticTopologyResourceStorage<
            MixedOwnedTopology,
            MixedOwnedBindings,
            MixedActualRouter,
            ExecutionContextProvider,
            SpinLockProvider,
            MutexProvider,
            0U
        >;


    static_assert(
        std::tuple_size_v<MixedOwnedResources> == 3U,
        "Every heterogeneous topology declaration must map to exactly one owned runtime resource"
    );

    static_assert(
        std::is_same_v<
            std::tuple_element_t<1U, MixedOwnedResources>,
            ESPressio::Threading::Detail::DedicatedWorkerOwnedRuntime<
                DedicatedWorkerDeclaration,
                ManagedContextRouter,
                ExecutionContextProvider,
                MutexProvider,
                2U,
                MixedOwnedTopology::ManagedExecutionContextCount
            >
        >,
        "Dedicated Worker ownership must use its topology-derived dense context offset"
    );

    static_assert(
        std::is_same_v<
            std::tuple_element_t<2U, MixedOwnedResources>,
            ESPressio::Threading::Detail::DedicatedThreadOwnedRuntime<
                DedicatedThreadDeclaration,
                DedicatedCallable,
                ManagedContextRouter,
                ExecutionContextProvider,
                MutexProvider,
                3U,
                MixedOwnedTopology::ManagedExecutionContextCount
            >
        >,
        "Dedicated Thread ownership must use its semantic callable binding and dense context offset"
    );


    static_assert(
        TestDedicatedThreadRuntime::ControlBackingBytes() == 24U,
        "Dedicated Thread control backing must follow provider-declared physical storage"
    );

    static_assert(
        TestDedicatedThreadRuntime::StackBackingBytes() == 128U,
        "Dedicated Thread stack backing must round semantic capacity to provider granularity"
    );


    using TestWorkerScheduler = ESPressio::Threading::Detail::WorkerLeaseScheduler<
        3U,
        2U,
        8U
    >;

    static_assert(
        sizeof(TestWorkerScheduler) == 1U,
        "Three Worker availability bits must occupy one byte"
    );

} // Test


/// Emits one host-validation progress marker so hangs/crashes identify their containing tranche.
static void HostValidationStage(
    const char* stage
) noexcept {
    std::fprintf(
        stderr,
        "[EDP-Threading host] %s\n",
        stage
    );
    std::fflush(
        stderr
    );
}


/// Exercises compact Threading foundation primitives.
int main() {
    HostValidationStage(
        "process entry"
    );

    Test::MonotonicClock monotonicClock;

    HostValidationStage(
        "binding monotonic clock"
    );

    assert(
        ESPressio::Clock::BindMonotonicClock(
            monotonicClock
        )
    );

    assert(
        ESPressio::Clock::IsMonotonicClockBound()
    );

    HostValidationStage(
        "monotonic clock bound"
    );

    HostValidationStage(
        "empty topology lifecycle"
    );
    Test::EmptyOwner emptyOwner(
        Test::EmptyBindings{}
    );

    assert(
        emptyOwner.Initialize() ==
        ESPressio::Threading::ThreadingInitializationResult::Succeeded
    );

    assert(
        emptyOwner.Start() ==
        ESPressio::Threading::ThreadingStartResult::Succeeded
    );

    assert(
        emptyOwner.BeginShutdown() ==
        ESPressio::Threading::ThreadingShutdownResult::Accepted
    );

    assert(
        emptyOwner.IsExecutionQuiescent()
    );

    assert(
        emptyOwner.FinalizeShutdown() ==
        ESPressio::Threading::ThreadingFinalizationResult::Completed
    );

    assert(
        emptyOwner.WaitForShutdown() ==
        ESPressio::Threading::ShutdownWaitResult::Completed
    );

    HostValidationStage(
        "mixed static topology ownership"
    );

    ESPressio::Threading::Detail::ManagedContextWakeSet<
        Test::MixedOwnedTopology::ManagedExecutionContextCount,
        Test::SignalProvider
    > mixedWakeSet;

    Test::MixedActualRouter mixedRouter(
        mixedWakeSet
    );

    ESPressio::Threading::Detail::InfrastructureLifecycle<
        Test::SpinLockProvider
    > mixedLifecycle;

    Test::MixedOwnedBindings mixedBindings(
        ESPressio::Threading::BindDedicatedThread<Test::DedicatedThreadIdentity>(
            Test::DedicatedCallable{}
        )
    );

    Test::MixedOwnedStorage mixedStorage(
        mixedBindings,
        mixedRouter,
        mixedLifecycle
    );

    static_cast<void>(
        mixedStorage.template Get<0U>()
    );
    static_cast<void>(
        mixedStorage.template Get<1U>()
    );
    static_cast<void>(
        mixedStorage.template Get<2U>()
    );

    ESPressio::Threading::Detail::StaticTopologyOwner<
        Test::MixedOwnedTopology,
        Test::MixedOwnedBindings,
        Test::SignalProvider,
        Test::ExecutionContextProvider,
        Test::SpinLockProvider,
        Test::MutexProvider
    > mixedOwner(
        Test::MixedOwnedBindings(
            ESPressio::Threading::BindDedicatedThread<Test::DedicatedThreadIdentity>(
                Test::DedicatedCallable{}
            )
        )
    );

    const auto gatedMixedDispatch = mixedOwner.template Dispatch<Test::OrdinaryPool>(
        []() {},
        ESPressio::Threading::TaskDispatchPolicy::AbandonImmediately
    );

    assert(
        gatedMixedDispatch.Status() ==
        ESPressio::Threading::TaskDispatchStatus::ShuttingDown
    );

    assert(
        mixedOwner.template StartThread<Test::DedicatedThreadIdentity>() ==
        ESPressio::Threading::ThreadStartResult::ShuttingDown
    );

    assert(
        mixedOwner.BeginShutdown() ==
        ESPressio::Threading::ThreadingShutdownResult::NotStarted
    );

    auto movedThreadHandle =
        mixedOwner.template ThreadHandle<Test::DedicatedThreadIdentity>();

    auto validThreadHandle = std::move(
        movedThreadHandle
    );

    assert(
        !movedThreadHandle.IsValid()
    );

    assert(
        movedThreadHandle.State() ==
        ESPressio::Threading::ThreadState::NeverStarted
    );

    assert(
        movedThreadHandle.RequestStop() ==
        ESPressio::Threading::ThreadStopRequestResult::NotRunning
    );

    assert(
        movedThreadHandle.Join() ==
        ESPressio::Threading::ThreadJoinResult::NeverStarted
    );

    assert(
        validThreadHandle.IsValid()
    );

    HostValidationStage(
        "compact control and queue primitives"
    );

    ESPressio::Threading::Detail::TaskControl control;

    control.InitializeQueued();

    assert(
        control.State() ==
        ESPressio::Threading::Detail::TaskOperationalState::Queued
    );

    assert(
        control.HasOwner()
    );

    const auto firstPhase = control.Phase();

    control.SetState(
        ESPressio::Threading::Detail::TaskOperationalState::RunningCancelRequested
    );

    assert(
        control.IsCancellationRequested()
    );

    control.ReleaseOwner();

    assert(
        !control.HasOwner()
    );

    control.InitializeQueued();

    assert(
        control.Phase() != firstPhase
    );


    using AvailabilitySet = ESPressio::Threading::Detail::TaskRecordAvailabilitySet<10U>;
    using AvailabilityIndex = typename AvailabilitySet::Index;

    AvailabilitySet availability;
    availability.SetAll();

    for (std::size_t expectedIndex = 0U; expectedIndex < 10U; ++expectedIndex) {
        const auto claimedIndex = availability.FindFirstSet();

        assert(
            claimedIndex.IsValid()
        );

        assert(
            static_cast<std::size_t>(
                claimedIndex.Value()
            ) == expectedIndex
        );

        assert(
            availability.Clear(
                claimedIndex
            ) == ESPressio::BoundedTopology::BoundedIndexSetMutationResult::Succeeded
        );
    }

    assert(
        !availability.FindFirstSet().IsValid()
    );

    const auto fourthIndex = AvailabilityIndex::FromUnchecked(
        4U
    );

    assert(
        availability.Set(
            fourthIndex
        ) == ESPressio::BoundedTopology::BoundedIndexSetMutationResult::Succeeded
    );

    assert(
        availability.IsSet(
            fourthIndex
        )
    );

    assert(
        availability.FindFirstSet() == fourthIndex
    );

    assert(
        availability.Clear(
            fourthIndex
        ) == ESPressio::BoundedTopology::BoundedIndexSetMutationResult::Succeeded
    );

    const auto seventhIndex = AvailabilityIndex::FromUnchecked(
        7U
    );

    assert(
        availability.Set(
            seventhIndex
        ) == ESPressio::BoundedTopology::BoundedIndexSetMutationResult::Succeeded
    );

    assert(
        availability.IsSet(
            seventhIndex
        )
    );

    assert(
        availability.Clear(
            seventhIndex
        ) == ESPressio::BoundedTopology::BoundedIndexSetMutationResult::Succeeded
    );

    assert(
        !availability.IsSet(
            seventhIndex
        )
    );


    Test::QueueRecord records[3U];
    Test::QueueTopology queue;

    assert(
        queue.Push(
            records,
            Test::QueueTopologyIndex::FromUnchecked(
                0U
            )
        ) == ESPressio::BoundedTopology::IntrusiveQueuePushResult::Succeeded
    );

    assert(
        queue.Push(
            records,
            Test::QueueTopologyIndex::FromUnchecked(
                1U
            )
        ) == ESPressio::BoundedTopology::IntrusiveQueuePushResult::Succeeded
    );

    assert(
        queue.Push(
            records,
            Test::QueueTopologyIndex::FromUnchecked(
                2U
            )
        ) == ESPressio::BoundedTopology::IntrusiveQueuePushResult::Succeeded
    );

    assert(
        queue.Head().Value() == 0U
    );

    assert(
        queue.Remove(
            records,
            Test::QueueTopologyIndex::FromUnchecked(
                1U
            )
        ) == ESPressio::BoundedTopology::IntrusiveQueueRemoveResult::Removed
    );

    Test::QueueTopologyIndex poppedIndex;

    assert(
        queue.Pop(
            records,
            poppedIndex
        ) == ESPressio::BoundedTopology::IntrusiveQueuePopResult::Succeeded
    );

    assert(
        poppedIndex.Value() == 0U
    );

    assert(
        queue.Pop(
            records,
            poppedIndex
        ) == ESPressio::BoundedTopology::IntrusiveQueuePopResult::Succeeded
    );

    assert(
        poppedIndex.Value() == 2U
    );

    assert(
        queue.Pop(
            records,
            poppedIndex
        ) == ESPressio::BoundedTopology::IntrusiveQueuePopResult::Empty
    );


    ESPressio::Threading::Detail::DedicatedThreadControl threadControl;
    bool activationPhase = false;

    assert(
        threadControl.TryStart(
            activationPhase
        ) ==
        ESPressio::Threading::Detail::DedicatedThreadControlStartResult::Started
    );

    assert(
        threadControl.State() ==
        ESPressio::Threading::Detail::DedicatedThreadOperationalState::Running
    );

    assert(
        threadControl.TryRequestStop() ==
        ESPressio::Threading::Detail::DedicatedThreadControlStopRequestResult::Accepted
    );

    assert(
        threadControl.IsStopRequested()
    );

    assert(
        threadControl.TryPublishStopped(
            activationPhase
        ) ==
        ESPressio::Threading::Detail::DedicatedThreadControlPublicationResult::Published
    );

    assert(
        threadControl.State() ==
        ESPressio::Threading::Detail::DedicatedThreadOperationalState::Stopped
    );

    const auto firstActivationPhase = activationPhase;

    assert(
        threadControl.TryStart(
            activationPhase
        ) ==
        ESPressio::Threading::Detail::DedicatedThreadControlStartResult::Started
    );

    assert(
        activationPhase != firstActivationPhase
    );


    bool cancellationNotRequested = false;
    bool cancellationRequested = true;

    ESPressio::Threading::TaskContext nonCancelledContext(
        &cancellationNotRequested,
        &Test::CancellationFlag
    );

    ESPressio::Threading::TaskContext cancelledContext(
        &cancellationRequested,
        &Test::CancellationFlag
    );


    Test::TestTaskRecord completedRecord;
    completedRecord.Control.InitializeQueued();
    completedRecord.Control.SetState(
        ESPressio::Threading::Detail::TaskOperationalState::Running
    );

    using ReturningAdapter = ESPressio::Threading::Detail::TaskPayloadAdapter<
        Test::TestTaskRecord,
        Test::ReturningCallable,
        int
    >;

    new (completedRecord.Payload) Test::ReturningCallable();
    completedRecord.PayloadOperations = &ReturningAdapter::Operations;

    assert(
        completedRecord.PayloadOperations->Invoke(
            completedRecord,
            nonCancelledContext
        ) == ESPressio::Threading::Detail::TaskInvocationOutcome::Completed
    );

    assert(
        completedRecord.Control.State() ==
        ESPressio::Threading::Detail::TaskOperationalState::Running
    );

    completedRecord.Control.SetState(
        ESPressio::Threading::Detail::TaskOperationalState::Completed
    );

    alignas(int) std::byte resultStorage[sizeof(int)];

    completedRecord.PayloadOperations->MoveResult(
        completedRecord,
        resultStorage
    );

    assert(
        *reinterpret_cast<int*>(resultStorage) == 42
    );


    Test::TestTaskRecord cancelledRecord;
    cancelledRecord.Control.InitializeQueued();
    cancelledRecord.Control.SetState(
        ESPressio::Threading::Detail::TaskOperationalState::RunningCancelRequested
    );

    using CancellationAdapter = ESPressio::Threading::Detail::TaskPayloadAdapter<
        Test::TestTaskRecord,
        Test::CancellationAwareCallable,
        int
    >;

    new (cancelledRecord.Payload) Test::CancellationAwareCallable();
    cancelledRecord.PayloadOperations = &CancellationAdapter::Operations;

    assert(
        cancelledRecord.PayloadOperations->Invoke(
            cancelledRecord,
            cancelledContext
        ) == ESPressio::Threading::Detail::TaskInvocationOutcome::Cancelled
    );

    assert(
        cancelledRecord.Control.State() ==
        ESPressio::Threading::Detail::TaskOperationalState::RunningCancelRequested
    );

    cancelledRecord.Control.SetState(
        ESPressio::Threading::Detail::TaskOperationalState::Cancelled
    );


    HostValidationStage(
        "task facility core semantics"
    );

    {
        using namespace ESPressio::Threading;
        using namespace ESPressio::Threading::Detail;
        Test::ObservedCore observed;
        const auto first = observed.Admit(Test::ReturningCallable{}).Binding().value();
        assert(Test::QueueProbe::Accepted == 1U);
        assert(!observed.Admit(Test::ReturningCallable{}).IsAdmitted());
        assert(Test::QueueProbe::Rejected == 1U);
        assert(observed.ClaimNextForWorker(0U).IsClaimed());
        assert(Test::QueueProbe::Dispatches == 0U);
        const auto outcome = observed.Invoke(first.RecordIndex, nonCancelledContext);
        assert(Test::QueueProbe::Dispatches == 1U && Test::QueueProbe::Ended == 1U);
        observed.PublishInvocationOutcome(first.RecordIndex, first.Phase, outcome);
        observed.ReleaseOwner(first.RecordIndex, first.Phase);
        assert(observed.Reclaim(first.RecordIndex, first.Phase) == TaskReclaimResult::Reclaimed);

        const auto second = observed.Admit(Test::ReturningCallable{}).Binding().value();
        assert(second.RecordIndex == first.RecordIndex && second.Phase != first.Phase);
        assert(observed.Cancel(second.RecordIndex, second.Phase).IsTerminalPublished());
        assert(Test::QueueProbe::Abandoned == 1U);
        observed.ReleaseOwner(second.RecordIndex, second.Phase);
        assert(observed.Reclaim(second.RecordIndex, second.Phase) == TaskReclaimResult::Reclaimed);

        const auto third = observed.Admit(Test::ReturningCallable{}).Binding().value();
        assert(observed.ReleaseOwner(third.RecordIndex, third.Phase) == TaskReleaseEffect::TerminalPublished);
        assert(Test::QueueProbe::Abandoned == 2U);
        assert(observed.Reclaim(third.RecordIndex, third.Phase) == TaskReclaimResult::Reclaimed);
        assert(!observed.ClaimNextForWorker(0U).IsClaimed());

        const auto fourth = observed.Admit(Test::CancellationAwareCallable{}).Binding().value();
        assert(observed.ClaimNextForWorker(0U).IsClaimed());
        assert(observed.Invoke(fourth.RecordIndex, cancelledContext) == TaskInvocationOutcome::Cancelled);
        observed.PublishInvocationOutcome(fourth.RecordIndex, fourth.Phase, TaskInvocationOutcome::Cancelled);
        observed.ReleaseOwner(fourth.RecordIndex, fourth.Phase);
        assert(observed.Reclaim(fourth.RecordIndex, fourth.Phase) == TaskReclaimResult::Reclaimed);
        assert(Test::QueueProbe::Attempts == 5U && Test::QueueProbe::Accepted == 4U);
        assert(Test::QueueProbe::Dispatches == 2U && Test::QueueProbe::Ended == 2U);
        assert(Test::QueueProbe::Cancelled == 1U && Test::QueueProbe::Abandoned == 2U);
    }

    Test::TestFacilityCore facility;

    auto completedAdmission = facility.Admit(
        Test::ReturningCallable{}
    );

    assert(
        completedAdmission.IsAdmitted()
    );

    assert(
        facility.RecordsInUse() == 1U
    );

    assert(
        facility.QueuedTasks() == 1U
    );

    assert(
        facility.PublicState(
            completedAdmission.Binding()->RecordIndex,
            completedAdmission.Binding()->Phase
        ) == ESPressio::Threading::TaskState::Queued
    );

    const auto completedClaim = facility.ClaimNextForWorker(
        0U
    );

    assert(
        completedClaim.IsClaimed()
    );

    assert(
        completedClaim.Binding()->RecordIndex == completedAdmission.Binding()->RecordIndex
    );

    assert(
        facility.PublicState(
            completedClaim.Binding()->RecordIndex,
            completedClaim.Binding()->Phase
        ) == ESPressio::Threading::TaskState::Running
    );

    const auto completedOutcome = facility.Invoke(
        completedClaim.Binding()->RecordIndex,
        nonCancelledContext
    );

    assert(
        completedOutcome == ESPressio::Threading::Detail::TaskInvocationOutcome::Completed
    );

    facility.PublishInvocationOutcome(
        completedClaim.Binding()->RecordIndex,
        completedClaim.Binding()->Phase,
        completedOutcome
    );

    assert(
        facility.PublicState(
            completedClaim.Binding()->RecordIndex,
            completedClaim.Binding()->Phase
        ) == ESPressio::Threading::TaskState::Completed
    );

    alignas(int) std::byte facilityResultStorage[sizeof(int)];

    assert(
        facility.TakeResult(
            completedClaim.Binding()->RecordIndex,
            completedClaim.Binding()->Phase,
            facilityResultStorage
        ) == ESPressio::Threading::TaskTakeStatus::Succeeded
    );

    assert(
        *reinterpret_cast<int*>(facilityResultStorage) == 42
    );

    assert(
        facility.Reclaim(
            completedClaim.Binding()->RecordIndex,
            completedClaim.Binding()->Phase
        ) == ESPressio::Threading::Detail::TaskReclaimResult::Reclaimed
    );

    assert(
        facility.RecordsInUse() == 0U
    );


    auto queuedCancellationAdmission = facility.Admit(
        Test::ReturningCallable{}
    );

    const auto queuedCancellation = facility.Cancel(
        queuedCancellationAdmission.Binding()->RecordIndex,
        queuedCancellationAdmission.Binding()->Phase
    );

    assert(
        queuedCancellation.Result() == ESPressio::Threading::TaskCancelResult::Accepted
    );

    assert(
        queuedCancellation.IsTerminalPublished()
    );

    assert(
        facility.QueuedTasks() == 0U
    );

    assert(
        facility.Reclaim(
            queuedCancellationAdmission.Binding()->RecordIndex,
            queuedCancellationAdmission.Binding()->Phase
        ) == ESPressio::Threading::Detail::TaskReclaimResult::NotEligible
    );

    assert(
        facility.ReleaseOwner(
            queuedCancellationAdmission.Binding()->RecordIndex,
            queuedCancellationAdmission.Binding()->Phase
        ) == ESPressio::Threading::Detail::TaskReleaseEffect::OwnershipReleased
    );

    assert(
        facility.Reclaim(
            queuedCancellationAdmission.Binding()->RecordIndex,
            queuedCancellationAdmission.Binding()->Phase
        ) == ESPressio::Threading::Detail::TaskReclaimResult::Reclaimed
    );


    auto cooperativeAdmission = facility.Admit(
        Test::CancellationAwareCallable{}
    );

    const auto cooperativeClaim = facility.ClaimNextForWorker(
        1U
    );

    assert(
        cooperativeClaim.IsClaimed()
    );

    assert(
        cooperativeClaim.Binding()->RecordIndex ==
            cooperativeAdmission.Binding()->RecordIndex &&
        cooperativeClaim.Binding()->Phase ==
            cooperativeAdmission.Binding()->Phase
    );

    const auto runningCancellation = facility.Cancel(
        cooperativeClaim.Binding()->RecordIndex,
        cooperativeClaim.Binding()->Phase
    );

    assert(
        runningCancellation.Result() == ESPressio::Threading::TaskCancelResult::Accepted
    );

    assert(
        !runningCancellation.IsTerminalPublished()
    );

    const auto cooperativeOutcome = facility.Invoke(
        cooperativeClaim.Binding()->RecordIndex,
        cancelledContext
    );

    assert(
        cooperativeOutcome == ESPressio::Threading::Detail::TaskInvocationOutcome::Cancelled
    );

    facility.PublishInvocationOutcome(
        cooperativeClaim.Binding()->RecordIndex,
        cooperativeClaim.Binding()->Phase,
        cooperativeOutcome
    );

    assert(
        facility.PublicState(
            cooperativeClaim.Binding()->RecordIndex,
            cooperativeClaim.Binding()->Phase
        ) == ESPressio::Threading::TaskState::Cancelled
    );

    facility.ReleaseOwner(
        cooperativeClaim.Binding()->RecordIndex,
        cooperativeClaim.Binding()->Phase
    );

    assert(
        facility.Reclaim(
            cooperativeClaim.Binding()->RecordIndex,
            cooperativeClaim.Binding()->Phase
        ) == ESPressio::Threading::Detail::TaskReclaimResult::Reclaimed
    );


    auto abandonedRunningAdmission = facility.Admit(
        Test::ReturningCallable{}
    );

    const auto abandonedRunningClaim = facility.ClaimNextForWorker(
        2U
    );

    assert(
        abandonedRunningClaim.IsClaimed()
    );

    assert(
        abandonedRunningClaim.Binding()->RecordIndex ==
            abandonedRunningAdmission.Binding()->RecordIndex &&
        abandonedRunningClaim.Binding()->Phase ==
            abandonedRunningAdmission.Binding()->Phase
    );

    assert(
        facility.ReleaseOwner(
            abandonedRunningClaim.Binding()->RecordIndex,
            abandonedRunningClaim.Binding()->Phase
        ) == ESPressio::Threading::Detail::TaskReleaseEffect::OwnershipReleased
    );

    const auto abandonedRunningOutcome = facility.Invoke(
        abandonedRunningClaim.Binding()->RecordIndex,
        nonCancelledContext
    );

    facility.PublishInvocationOutcome(
        abandonedRunningClaim.Binding()->RecordIndex,
        abandonedRunningClaim.Binding()->Phase,
        abandonedRunningOutcome
    );

    assert(
        facility.Reclaim(
            abandonedRunningClaim.Binding()->RecordIndex,
            abandonedRunningClaim.Binding()->Phase
        ) == ESPressio::Threading::Detail::TaskReclaimResult::Reclaimed
    );


    HostValidationStage(
        "task Worker wake failure"
    );

    Test::FailingManagedContextRouter failingTaskWakeRouter;
    Test::FailingWakeFacilityRuntime failingWakeFacility(
        failingTaskWakeRouter
    );

    assert(
        failingWakeFacility.ValidateSynchronization() ==
        ESPressio::Threading::Detail::TaskFacilitySynchronizationResult::Ready
    );

    assert(
        failingWakeFacility.WorkerBecameAvailable(
            1U
        ) == ESPressio::Threading::Detail::WorkerAvailabilityResult::Available
    );

    const auto failedWorkerWakeDispatch = failingWakeFacility.Dispatch(
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::Queue
    );

    assert(
        failedWorkerWakeDispatch.Status() ==
        ESPressio::Threading::TaskDispatchStatus::Interrupted
    );

    assert(
        failingWakeFacility.RecordsInUse() == 0U &&
        failingWakeFacility.QueuedTasks() == 0U &&
        failingWakeFacility.WorkersInUse() == 0U
    );


    Test::CurrentWorkerFailingWakeFacilityRuntime currentWorkerFacility(
        failingTaskWakeRouter
    );

    assert(
        currentWorkerFacility.ValidateSynchronization() ==
        ESPressio::Threading::Detail::TaskFacilitySynchronizationResult::Ready
    );

    assert(
        currentWorkerFacility.WorkerBecameAvailable(
            0U
        ) == ESPressio::Threading::Detail::WorkerAvailabilityResult::Available
    );

    auto currentWorkerDispatch = currentWorkerFacility.Dispatch(
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::AbandonImmediately
    );

    assert(
        currentWorkerDispatch.IsSucceeded()
    );

    auto currentWorkerTask = currentWorkerDispatch.TakeTask();
    const auto currentWorkerBinding = currentWorkerFacility.AssignedTaskForContext(
        0U
    );

    assert(
        currentWorkerTask.State() == ESPressio::Threading::TaskState::Running &&
        currentWorkerBinding.has_value()
    );

    const auto currentWorkerOutcome = currentWorkerFacility.Invoke(
        currentWorkerBinding->RecordIndex,
        currentWorkerBinding->Phase
    );

    assert(
        currentWorkerFacility.CompleteWorkerTask(
            0U,
            currentWorkerBinding->RecordIndex,
            currentWorkerBinding->Phase,
            currentWorkerOutcome
        ) == ESPressio::Threading::Detail::TaskFacilityCompletionResult::Completed
    );

    assert(
        currentWorkerTask.State() == ESPressio::Threading::TaskState::Completed
    );

    {
        auto result = currentWorkerTask.TakeResult();

        assert(
            result.IsSucceeded()
        );
    }


    HostValidationStage(
        "worker scheduler and waiter registrations"
    );

    Test::TestWorkerScheduler workerScheduler;

    assert(
        workerScheduler.AvailableCount() == 0U
    );

    assert(
        workerScheduler.MarkAvailable(
            2U
        ) == ESPressio::Threading::Detail::WorkerAvailabilityResult::Available
    );

    assert(
        workerScheduler.MarkAvailable(
            4U
        ) == ESPressio::Threading::Detail::WorkerAvailabilityResult::Available
    );

    assert(
        workerScheduler.MarkAvailable(
            1U
        ) == ESPressio::Threading::Detail::WorkerAvailabilityResult::OutsideFacilityRange
    );

    assert(
        workerScheduler.AvailableCount() == 2U
    );

    const auto specificWorkerLease = workerScheduler.TryClaimSpecific(
        4U
    );

    assert(
        specificWorkerLease.has_value()
    );

    assert(
        specificWorkerLease.value() == 4U
    );

    assert(
        !workerScheduler.TryClaimSpecific(
            4U
        ).has_value()
    );

    assert(
        !workerScheduler.TryClaimSpecific(
            1U
        ).has_value()
    );

    const auto firstWorkerLease = workerScheduler.TryClaimAvailable();

    assert(
        firstWorkerLease.has_value()
    );

    assert(
        firstWorkerLease.value() == 2U
    );

    assert(
        !workerScheduler.TryClaimAvailable().has_value()
    );


    using RegistrationSet = ESPressio::Threading::Detail::RegistrationSet<
        Test::TaskRegistration,
        2U
    >;

    RegistrationSet registrations;
    std::size_t registrationIndex = 0U;

    Test::TaskRegistration firstRegistration;
    firstRegistration.RecordIndex = 3U;
    firstRegistration.Phase = true;
    firstRegistration.WaitingContextIndex = 1U;

    assert(
        registrations.Register(
            firstRegistration,
            registrationIndex
        ) == ESPressio::Threading::Detail::WaitRegistrationStatus::Registered
    );

    assert(
        registrationIndex == 0U
    );

    Test::TaskRegistration secondRegistration;
    secondRegistration.RecordIndex = 3U;
    secondRegistration.Phase = true;
    secondRegistration.WaitingContextIndex = 2U;

    assert(
        registrations.Register(
            secondRegistration,
            registrationIndex
        ) == ESPressio::Threading::Detail::WaitRegistrationStatus::Registered
    );

    assert(
        registrationIndex == 1U
    );

    assert(
        registrations.ActiveCount() == 2U
    );

    Test::TaskRegistration thirdRegistration;
    thirdRegistration.RecordIndex = 4U;
    thirdRegistration.WaitingContextIndex = 3U;

    assert(
        registrations.Register(
            thirdRegistration,
            registrationIndex
        ) == ESPressio::Threading::Detail::WaitRegistrationStatus::CapacityUnavailable
    );

    std::size_t matchingRegistrationCount = 0U;

    registrations.VisitActive(
        [&matchingRegistrationCount](
            const Test::TaskRegistration& registration
        ) {
            if (
                registration.RecordIndex == 3U &&
                registration.Phase
            ) {
                ++matchingRegistrationCount;
            }
        }
    );

    assert(
        matchingRegistrationCount == 2U
    );

    registrations.Unregister(
        0U
    );

    assert(
        registrations.ActiveCount() == 1U
    );

    assert(
        registrations.Register(
            thirdRegistration,
            registrationIndex
        ) == ESPressio::Threading::Detail::WaitRegistrationStatus::Registered
    );

    assert(
        registrationIndex == 0U
    );



    HostValidationStage(
        "structural context routing"
    );

    ESPressio::Threading::Detail::ManagedContextWakeSet<
        3U,
        Test::SignalProvider
    > structuralWakeSet;

    const auto currentContextResolver = [](
        const void*
    ) noexcept -> std::optional<std::uint8_t> {
        return static_cast<std::uint8_t>(0U);
    };

    const auto interruptionResolver = [](
        const void*,
        std::uint8_t
    ) noexcept {
        return false;
    };

    ESPressio::Threading::Detail::ManagedContextRouter<
        3U,
        Test::SignalProvider
    > unboundStructuralRouter(
        structuralWakeSet
    );

    assert(
        !unboundStructuralRouter.IsTopologyBound()
    );

    assert(
        !unboundStructuralRouter.CurrentContextIndex().has_value()
    );

    assert(
        unboundStructuralRouter.IsInterrupted(
            0U
        )
    );

    unboundStructuralRouter.BindTopology(
        nullptr,
        currentContextResolver,
        interruptionResolver
    );

    assert(
        !unboundStructuralRouter.IsTopologyBound()
    );


    const auto* structuralTopologyContext =
        static_cast<const void*>(&structuralWakeSet);

    ESPressio::Threading::Detail::ManagedContextRouter<
        3U,
        Test::SignalProvider
    > structuralRouter(
        structuralWakeSet,
        structuralTopologyContext,
        currentContextResolver,
        interruptionResolver
    );

    assert(
        structuralRouter.IsTopologyBound()
    );

    const auto structuralContextIndex =
        structuralRouter.CurrentContextIndex();

    assert(
        structuralContextIndex.has_value()
    );

    assert(
        structuralContextIndex.value() == 0U
    );

    assert(
        structuralRouter.Wake(
            2U
        ) == ESPressio::Platform::Synchronization::SignalNotifyResult::Signaled
    );

    assert(
        structuralRouter.Wait(
            2U,
            ESPressio::Platform::Synchronization::WaitTimeout::NoWait()
        ) == ESPressio::Platform::Synchronization::SignalWaitResult::Signaled
    );


    Test::ManagedContextRouter runtimeRouter;
    assert((
        ESPressio::Threading::Detail::ExecutionControl<
            Test::ExecutionContextProvider,
            Test::ManagedContextRouter
        >::SleepFor(
            runtimeRouter,
            ESPressio::Clock::Duration::FromNanoseconds(
                0
            )
        ) == ESPressio::Threading::SleepResult::Completed
    ));

    ESPressio::Threading::Detail::ExecutionControl<
        Test::ExecutionContextProvider,
        Test::ManagedContextRouter
    >::Yield();


    HostValidationStage(
        "task facility runtime"
    );

    Test::TestFacilityRuntime runtime(
        runtimeRouter
    );

    assert(
        runtime.ValidateSynchronization() ==
        ESPressio::Threading::Detail::TaskFacilitySynchronizationResult::Ready
    );

    const auto unavailableDispatch = runtime.Dispatch(
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::AbandonImmediately
    );

    assert(
        unavailableDispatch.Status() ==
        ESPressio::Threading::TaskDispatchStatus::Unavailable
    );

    assert(
        runtime.WorkerBecameAvailable(
            1U
        ) == ESPressio::Threading::Detail::WorkerAvailabilityResult::Available
    );

    auto immediateDispatch = runtime.Dispatch(
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::AbandonImmediately
    );

    assert(
        immediateDispatch.IsSucceeded()
    );

    auto immediateTask = immediateDispatch.TakeTask();

    assert(
        immediateTask.State() == ESPressio::Threading::TaskState::Running
    );

    const auto immediateBinding = runtime.AssignedTaskForContext(
        1U
    );

    assert(
        immediateBinding.has_value()
    );

    const auto immediateOutcome = runtime.Invoke(
        immediateBinding->RecordIndex,
        immediateBinding->Phase
    );

    assert(
        runtime.CompleteWorkerTask(
            1U,
            immediateBinding->RecordIndex,
            immediateBinding->Phase,
            immediateOutcome
        ) == ESPressio::Threading::Detail::TaskFacilityCompletionResult::Completed
    );

    assert(
        immediateTask.State() == ESPressio::Threading::TaskState::Completed
    );

    {
        auto result = immediateTask.TakeResult();

        assert(
            result.IsSucceeded()
        );
    }

    assert(
        runtime.WorkerBecameAvailable(
            1U
        ) == ESPressio::Threading::Detail::WorkerAvailabilityResult::Available
    );

    auto firstQueuedDispatch = runtime.Dispatch(
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::Queue
    );

    auto secondQueuedDispatch = runtime.Dispatch(
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::Queue
    );

    assert(
        firstQueuedDispatch.IsSucceeded() &&
        secondQueuedDispatch.IsSucceeded()
    );

    auto firstQueuedTask = firstQueuedDispatch.TakeTask();
    auto secondQueuedTask = secondQueuedDispatch.TakeTask();

    assert(
        firstQueuedTask.State() == ESPressio::Threading::TaskState::Running
    );

    assert(
        secondQueuedTask.State() == ESPressio::Threading::TaskState::Queued
    );

    const auto firstQueuedBinding = runtime.AssignedTaskForContext(
        1U
    );

    assert(
        firstQueuedBinding.has_value()
    );

    const auto firstQueuedOutcome = runtime.Invoke(
        firstQueuedBinding->RecordIndex,
        firstQueuedBinding->Phase
    );

    assert(
        runtime.CompleteWorkerTask(
            1U,
            firstQueuedBinding->RecordIndex,
            firstQueuedBinding->Phase,
            firstQueuedOutcome
        ) == ESPressio::Threading::Detail::TaskFacilityCompletionResult::Completed
    );

    assert(
        secondQueuedTask.State() == ESPressio::Threading::TaskState::Running
    );

    const auto secondQueuedBinding = runtime.AssignedTaskForContext(
        1U
    );

    assert(
        secondQueuedBinding.has_value()
    );

    const auto secondQueuedOutcome = runtime.Invoke(
        secondQueuedBinding->RecordIndex,
        secondQueuedBinding->Phase
    );

    assert(
        runtime.CompleteWorkerTask(
            1U,
            secondQueuedBinding->RecordIndex,
            secondQueuedBinding->Phase,
            secondQueuedOutcome
        ) == ESPressio::Threading::Detail::TaskFacilityCompletionResult::Completed
    );

    {
        auto result = firstQueuedTask.TakeResult();

        assert(
            result.IsSucceeded()
        );
    }

    {
        auto result = secondQueuedTask.TakeResult();

        assert(
            result.IsSucceeded()
        );
    }

    Test::LifetimeCallable::DestructionCount = 0U;
    Test::LifetimeResult::DestructionCount = 0U;

    {
        auto lifetimeDispatch = runtime.Dispatch(
            Test::LifetimeCallable{},
            ESPressio::Threading::TaskDispatchPolicy::AbandonImmediately
        );

        assert(
            lifetimeDispatch.IsSucceeded()
        );

        auto lifetimeTask = lifetimeDispatch.TakeTask();
        const auto lifetimeBinding = runtime.AssignedTaskForContext(
            1U
        );

        assert(
            lifetimeBinding.has_value()
        );

        const auto lifetimeOutcome = runtime.Invoke(
            lifetimeBinding->RecordIndex,
            lifetimeBinding->Phase
        );

        assert(
            Test::LifetimeCallable::DestructionCount == 1U
        );

        assert(
            runtime.CompleteWorkerTask(
                1U,
                lifetimeBinding->RecordIndex,
                lifetimeBinding->Phase,
                lifetimeOutcome
            ) == ESPressio::Threading::Detail::TaskFacilityCompletionResult::Completed
        );

        assert(
            Test::LifetimeResult::DestructionCount == 0U
        );
    }

    assert(
        Test::LifetimeResult::DestructionCount == 1U
    );



    auto occupyingDispatch = runtime.Dispatch(
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::AbandonImmediately
    );

    assert(
        occupyingDispatch.IsSucceeded()
    );

    auto occupyingTask = occupyingDispatch.TakeTask();

    Test::LifetimeCallable::DestructionCount = 0U;

    auto cancelledQueuedDispatch = runtime.Dispatch(
        Test::LifetimeCallable{},
        ESPressio::Threading::TaskDispatchPolicy::Queue
    );

    assert(
        cancelledQueuedDispatch.IsSucceeded()
    );

    auto cancelledQueuedTask = cancelledQueuedDispatch.TakeTask();

    assert(
        cancelledQueuedTask.State() == ESPressio::Threading::TaskState::Queued
    );

    assert(
        cancelledQueuedTask.Cancel() ==
        ESPressio::Threading::TaskCancelResult::Accepted
    );

    assert(
        cancelledQueuedTask.State() == ESPressio::Threading::TaskState::Cancelled
    );

    assert(
        Test::LifetimeCallable::DestructionCount == 1U
    );

    const auto occupyingBinding = runtime.AssignedTaskForContext(
        1U
    );

    assert(
        occupyingBinding.has_value()
    );

    const auto occupyingOutcome = runtime.Invoke(
        occupyingBinding->RecordIndex,
        occupyingBinding->Phase
    );

    assert(
        runtime.CompleteWorkerTask(
            1U,
            occupyingBinding->RecordIndex,
            occupyingBinding->Phase,
            occupyingOutcome
        ) == ESPressio::Threading::Detail::TaskFacilityCompletionResult::Completed
    );

    {
        auto result = occupyingTask.TakeResult();

        assert(
            result.IsSucceeded()
        );
    }

    HostValidationStage(
        "infrastructure lifecycle and bootstrap"
    );

    ESPressio::Threading::Detail::InfrastructureLifecycle<
        Test::SpinLockProvider
    > lifecycle;

    assert(
        lifecycle.CommitInitialization() ==
        ESPressio::Threading::ThreadingInitializationResult::Succeeded
    );

    Test::LifecycleResource firstLifecycleResource;
    Test::LifecycleResource failingLifecycleResource(true);
    Test::LifecycleResource laterLifecycleResource;

    assert(
        lifecycle.Start(
            firstLifecycleResource,
            failingLifecycleResource,
            laterLifecycleResource
        ) == ESPressio::Threading::ThreadingStartResult::ProviderFailure
    );

    assert(
        firstLifecycleResource.StartCount == 1U &&
        firstLifecycleResource.TerminationWakeCount == 1U &&
        firstLifecycleResource.JoinCount == 1U &&
        firstLifecycleResource.DestroyCount == 1U
    );

    assert(
        failingLifecycleResource.StartCount == 1U &&
        failingLifecycleResource.DestroyCount == 1U
    );

    assert(
        laterLifecycleResource.StartCount == 0U &&
        laterLifecycleResource.DestroyCount == 1U
    );

    assert(
        lifecycle.ShouldTerminate()
    );

    ESPressio::Threading::Detail::InfrastructureLifecycle<
        Test::SpinLockProvider
    > successfulLifecycle;

    assert(
        successfulLifecycle.CommitInitialization() ==
        ESPressio::Threading::ThreadingInitializationResult::Succeeded
    );

    Test::LifecycleResource successfulResource;

    assert(
        successfulLifecycle.Start(
            successfulResource
        ) == ESPressio::Threading::ThreadingStartResult::Succeeded
    );

    assert(
        successfulLifecycle.CanActivate()
    );

    assert(
        successfulLifecycle.BeginShutdown() ==
        ESPressio::Threading::ThreadingShutdownResult::Accepted
    );

    assert(
        successfulLifecycle.ShouldTerminate()
    );

    static_cast<void>(
        successfulResource.RequestInfrastructureTermination()
    );

    assert(
        successfulResource.JoinInfrastructure(
            ESPressio::Platform::Synchronization::WaitTimeout::Forever()
        ) == ESPressio::Platform::Execution::ExecutionJoinResult::Succeeded
    );

    assert(
        successfulResource.DestroyInfrastructure() ==
        ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded
    );

    successfulLifecycle.PublishShutdownComplete();

    assert(
        successfulLifecycle.BeginShutdown() ==
        ESPressio::Threading::ThreadingShutdownResult::AlreadyCompleted
    );


    ESPressio::Threading::Detail::ThreadingBootstrap<
        Test::SpinLockProvider
    > bootstrap;

    auto gatedBeforeStart = bootstrap.Dispatch(
        runtime,
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::AbandonImmediately
    );

    assert(
        gatedBeforeStart.Status() ==
        ESPressio::Threading::TaskDispatchStatus::ShuttingDown
    );

    assert(
        bootstrap.CommitInitialization() ==
        ESPressio::Threading::ThreadingInitializationResult::Succeeded
    );

    Test::LifecycleResource bootstrapInfrastructure;

    assert(
        bootstrap.Start(
            bootstrapInfrastructure
        ) == ESPressio::Threading::ThreadingStartResult::Succeeded
    );

    auto gatedOperationalDispatch = bootstrap.Dispatch(
        runtime,
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::AbandonImmediately
    );

    assert(
        gatedOperationalDispatch.Status() !=
        ESPressio::Threading::TaskDispatchStatus::ShuttingDown
    );


    HostValidationStage(
        "shutdown coordination"
    );

    ESPressio::Threading::Detail::InfrastructureLifecycle<
        Test::SpinLockProvider
    > coordinatedLifecycle;

    assert(
        coordinatedLifecycle.CommitInitialization() ==
        ESPressio::Threading::ThreadingInitializationResult::Succeeded
    );

    Test::LifecycleResource coordinatedInfrastructureResource;

    assert(
        coordinatedLifecycle.Start(
            coordinatedInfrastructureResource
        ) == ESPressio::Threading::ThreadingStartResult::Succeeded
    );

    Test::ShutdownTaskResource shutdownTaskResource;
    Test::ShutdownThreadResource shutdownThreadResource;

    auto shutdownTaskResources = std::tie(
        shutdownTaskResource
    );

    auto shutdownThreadResources = std::tie(
        shutdownThreadResource
    );

    assert(
        ESPressio::Threading::Detail::ShutdownCoordinator::Begin(
            coordinatedLifecycle,
            shutdownTaskResources,
            shutdownThreadResources
        ) == ESPressio::Threading::ThreadingShutdownResult::Accepted
    );

    assert(
        shutdownTaskResource.CancellationStarted &&
        shutdownThreadResource.StopRequested
    );

    assert(
        ESPressio::Threading::Detail::ShutdownCoordinator::IsExecutionQuiescent(
            shutdownTaskResources,
            shutdownThreadResources
        )
    );


    HostValidationStage(
        "dedicated worker runtime"
    );

    bool dedicatedWorkerShutdown = false;

    const auto dedicatedWorkerShutdownPredicate = [](
        const void* context
    ) noexcept {
        return *static_cast<const bool*>(
            context
        );
    };

    Test::TestDedicatedWorkerLeaseRuntime dedicatedWorkerRuntime(
        runtimeRouter,
        &dedicatedWorkerShutdown,
        dedicatedWorkerShutdownPredicate
    );

    assert(
        dedicatedWorkerRuntime.Initialize(
            ESPressio::Platform::Execution::ExecutionPriority::Critical,
            ESPressio::Platform::Execution::ProcessorAffinity::Any(),
            "test-critical-worker"
        ) == ESPressio::Threading::Detail::WorkerExecutionInitializationResult::Succeeded
    );

    const auto dedicatedUnavailable = dedicatedWorkerRuntime.Dispatch(
        Test::ReturningCallable{},
        ESPressio::Threading::TaskDispatchPolicy::AbandonImmediately
    );

    assert(
        dedicatedUnavailable.Status() ==
        ESPressio::Threading::TaskDispatchStatus::Unavailable
    );

    assert(
        dedicatedWorkerRuntime.DestroyInfrastructure() ==
        ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded
    );


    HostValidationStage(
        "dedicated thread runtime"
    );

    bool dedicatedCanActivate = false;
    bool dedicatedShouldTerminate = false;

    const auto canActivatePredicate = [](
        const void* context
    ) noexcept {
        return *static_cast<const bool*>(
            context
        );
    };

    const auto shouldTerminatePredicate = [](
        const void* context
    ) noexcept {
        return *static_cast<const bool*>(
            context
        );
    };

    Test::TestDedicatedThreadRuntime dedicatedThreadRuntime(
        Test::DedicatedCallable{},
        runtimeRouter,
        2U,
        &dedicatedCanActivate,
        canActivatePredicate,
        shouldTerminatePredicate
    );

    // The test predicates share one context pointer in production. For this compile/lifecycle
    // surface test both are false, so semantic activation remains unavailable and destruction safe.
    static_cast<void>(
        dedicatedShouldTerminate
    );

    assert(
        dedicatedThreadRuntime.Initialize(
            ESPressio::Platform::Execution::ExecutionPriority::High,
            ESPressio::Platform::Execution::ProcessorAffinity::Any(),
            "test-dedicated"
        ) == ESPressio::Threading::Detail::WorkerExecutionInitializationResult::Succeeded
    );

    auto dedicatedThreadHandle = dedicatedThreadRuntime.Handle();

    assert(
        dedicatedThreadHandle.State() ==
        ESPressio::Threading::ThreadState::NeverStarted
    );

    assert(
        dedicatedThreadHandle.Start() ==
        ESPressio::Threading::ThreadStartResult::ShuttingDown
    );

    assert(
        dedicatedThreadHandle.RequestStop() ==
        ESPressio::Threading::ThreadStopRequestResult::NotRunning
    );

    assert(
        dedicatedThreadHandle.Join() ==
        ESPressio::Threading::ThreadJoinResult::NeverStarted
    );

    assert(
        dedicatedThreadRuntime.DestroyInfrastructure() ==
        ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded
    );


    HostValidationStage(
        "dedicated thread activation wake failure"
    );

    Test::FailingManagedContextRouter failingWakeRouter;
    bool failingWakeLifecycleActive = true;

    Test::FailingWakeDedicatedThreadRuntime failingWakeDedicatedThreadRuntime(
        Test::DedicatedCallable{},
        failingWakeRouter,
        2U,
        &failingWakeLifecycleActive,
        canActivatePredicate,
        shouldTerminatePredicate
    );

    assert(
        failingWakeDedicatedThreadRuntime.Initialize(
            ESPressio::Platform::Execution::ExecutionPriority::High,
            ESPressio::Platform::Execution::ProcessorAffinity::Any(),
            "test-dedicated-wake-failure"
        ) == ESPressio::Threading::Detail::WorkerExecutionInitializationResult::Succeeded
    );

    auto failingWakeThreadHandle = failingWakeDedicatedThreadRuntime.Handle();

    assert(
        failingWakeThreadHandle.State() ==
        ESPressio::Threading::ThreadState::NeverStarted
    );

    assert(
        failingWakeThreadHandle.Start() ==
        ESPressio::Threading::ThreadStartResult::ActivationFailed
    );

    assert(
        failingWakeThreadHandle.State() ==
        ESPressio::Threading::ThreadState::NeverStarted
    );

    assert(
        failingWakeDedicatedThreadRuntime.DestroyInfrastructure() ==
        ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded
    );


    HostValidationStage(
        "dedicated thread public wake and wait"
    );

    Test::PublicWakeSet publicWakeSet;
    assert(
        publicWakeSet.Validate() ==
        ESPressio::Threading::Detail::ManagedContextWakeValidationResult::Ready
    );
    Test::PublicWakeRouter publicWakeRouter(
        publicWakeSet
    );
    bool publicWakeLifecycleActive = true;
    Test::PublicWakeDedicatedThreadRuntime publicWakeRuntime(
        Test::DedicatedCallable{},
        publicWakeRouter,
        0U,
        &publicWakeLifecycleActive,
        canActivatePredicate,
        shouldTerminatePredicate
    );
    auto publicWakeHandle = publicWakeRuntime.Handle();

    assert(
        publicWakeHandle.Wake() ==
        ESPressio::Threading::ThreadWakeResult::Woken
    );
    assert(
        publicWakeRuntime.Wait() ==
        ESPressio::Threading::ThreadWaitResult::Woken
    );
    assert(
        publicWakeRuntime.WaitFor(
            ESPressio::Clock::Duration::FromNanoseconds(
                0
            )
        ) == ESPressio::Threading::ThreadWaitResult::TimedOut
    );
    assert(
        publicWakeHandle.Wake() ==
        ESPressio::Threading::ThreadWakeResult::Woken
    );
    assert(
        publicWakeRuntime.WaitUntil(
            ESPressio::Clock::MonotonicTimestamp::FromNanoseconds(
                1U
            )
        ) == ESPressio::Threading::ThreadWaitResult::Woken
    );

    auto movedWakeHandle = std::move(
        publicWakeHandle
    );
    assert(
        publicWakeHandle.Wake() ==
        ESPressio::Threading::ThreadWakeResult::ProviderFailure
    );
    assert(
        movedWakeHandle.Wake() ==
        ESPressio::Threading::ThreadWakeResult::Woken
    );
    assert(
        publicWakeRuntime.Wait() ==
        ESPressio::Threading::ThreadWaitResult::Woken
    );

    struct ThreadContextProbe final {
        bool StopRequested = false;
        std::size_t WaitCount = 0U;
        ESPressio::Threading::Duration LastDuration{};
        ESPressio::Threading::MonotonicTimestamp LastDeadline{};
    };

    ThreadContextProbe threadContextProbe;
    const ESPressio::Threading::Detail::ThreadContextOperations threadContextOperations{
        [](const void* context) noexcept {
            return static_cast<const ThreadContextProbe*>(context)->StopRequested;
        },
        [](void* context) noexcept {
            ++static_cast<ThreadContextProbe*>(context)->WaitCount;
            return ESPressio::Threading::ThreadWaitResult::Woken;
        },
        [](void* context, ESPressio::Threading::Duration duration) noexcept {
            auto* probe = static_cast<ThreadContextProbe*>(context);
            ++probe->WaitCount;
            probe->LastDuration = duration;
            return ESPressio::Threading::ThreadWaitResult::TimedOut;
        },
        [](void* context, ESPressio::Threading::MonotonicTimestamp deadline) noexcept {
            auto* probe = static_cast<ThreadContextProbe*>(context);
            ++probe->WaitCount;
            probe->LastDeadline = deadline;
            return ESPressio::Threading::ThreadWaitResult::ProviderFailure;
        }
    };
    ESPressio::Threading::ThreadContext threadContext(
        &threadContextProbe,
        threadContextOperations
    );

    assert(!threadContext.IsStopRequested());
    assert(threadContext.Wait() == ESPressio::Threading::ThreadWaitResult::Woken);
    assert(
        threadContext.WaitFor(
            ESPressio::Clock::Duration::FromNanoseconds(7)
        ) == ESPressio::Threading::ThreadWaitResult::TimedOut
    );
    assert(
        threadContext.WaitUntil(
            ESPressio::Clock::MonotonicTimestamp::FromNanoseconds(9U)
        ) == ESPressio::Threading::ThreadWaitResult::ProviderFailure
    );
    assert(threadContextProbe.WaitCount == 3U);


    HostValidationStage(
        "ordinary mutex provider"
    );

    Test::TestOrdinaryMutex ordinaryMutex;
    assert(
        ordinaryMutex.Acquire() ==
        ESPressio::Threading::OrdinaryMutexAcquireResult::Acquired
    );
    assert(
        ordinaryMutex.Release() ==
        ESPressio::Threading::OrdinaryMutexReleaseResult::Released
    );

    Test::FailingOrdinaryMutex failingOrdinaryMutex;
    assert(
        failingOrdinaryMutex.Acquire() ==
        ESPressio::Threading::OrdinaryMutexAcquireResult::ProviderFailure
    );
    assert(
        failingOrdinaryMutex.Release() ==
        ESPressio::Threading::OrdinaryMutexReleaseResult::ProviderFailure
    );


    HostValidationStage(
        "worker execution context"
    );

    bool shutdownRequested = false;

    const auto shutdownPredicate = [](
        const void* context
    ) noexcept {
        return *static_cast<const bool*>(
            context
        );
    };

    Test::TestWorkerExecutionContext workerExecutionContext(
        runtime,
        runtimeRouter,
        1U,
        &shutdownRequested,
        shutdownPredicate
    );

    assert(
        workerExecutionContext.Initialize(
            ESPressio::Platform::Execution::ExecutionPriority::Normal,
            ESPressio::Platform::Execution::ProcessorAffinity::Any(),
            "test-worker"
        ) == ESPressio::Threading::Detail::WorkerExecutionInitializationResult::Succeeded
    );

    assert(
        workerExecutionContext.Start() ==
        ESPressio::Platform::Execution::ExecutionStartResult::Succeeded
    );

    assert(
        workerExecutionContext.Join(
            ESPressio::Platform::Synchronization::WaitTimeout::NoWait()
        ) == ESPressio::Platform::Execution::ExecutionJoinResult::Succeeded
    );

    assert(
        workerExecutionContext.Destroy() ==
        ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded
    );

    HostValidationStage(
        "complete"
    );

    return 0;
}
