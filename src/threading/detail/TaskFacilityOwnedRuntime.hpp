#pragma once

#include <cstddef>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

#include "../ThreadingComposition.hpp"
#include "StaticTopologyPlan.hpp"
#include "TaskFacilityRuntime.hpp"
#include "TaskWorkerExecutionContext.hpp"

namespace ESPressio::Threading::Detail {

    /// Defines the compile-time contract for `TaskFacilityOwnedRuntime`.
    /// @tparam TFacility Task facility declaration Type being realized.
    /// @tparam TManagedContextRouter Managed-context router Type used for identity, interruption, and targeted wakes.
    /// @tparam TExecutionContextProvider Concrete Platform execution-context provider Type used for managed execution.
    /// @tparam TMutexProvider Concrete Platform Mutex provider Type protecting resource-local state.
    /// @tparam TFirstContextIndex First dense topology execution-context index assigned to the resource.
    /// @tparam TExecutionContextCapacity Total managed execution-context capacity of the topology.
    template<class TFacility, class TManagedContextRouter, class TExecutionContextProvider, class TMutexProvider, std::size_t TFirstContextIndex, std::size_t TExecutionContextCapacity>
    class TaskFacilityOwnedRuntime;


    /// Defines the compile-time contract for `TaskFacilityOwnedRuntime`.
    /// @tparam TPoolIdentity Semantic identity Type of the Task pool.
    /// @tparam TRecordCapacity Task-record capacity declaration Type or bounded capacity.
    /// @tparam TCallableCapacity Callable-storage capacity declaration Type or byte capacity.
    /// @tparam TResultCapacity Result-storage capacity declaration Type or byte capacity.
    /// @tparam TManagedContextRouter Managed-context router Type used for identity, interruption, and targeted wakes.
    /// @tparam TExecutionContextProvider Concrete Platform execution-context provider Type used for managed execution.
    /// @tparam TMutexProvider Concrete Platform Mutex provider Type protecting resource-local state.
    /// @tparam TFirstContextIndex First dense topology execution-context index assigned to the resource.
    /// @tparam TExecutionContextCapacity Total managed execution-context capacity of the topology.
    /// @tparam TWorkers Worker declaration Types owned by this Task facility.
    /// @tparam TQueueObservation Application-selected compile-time queue observation policy.
    template<class TPoolIdentity, class TRecordCapacity, class TCallableCapacity, class TResultCapacity, class... TWorkers, class TQueueObservation, class TManagedContextRouter, class TExecutionContextProvider, class TMutexProvider, std::size_t TFirstContextIndex, std::size_t TExecutionContextCapacity>
    class TaskFacilityOwnedRuntime<
        TaskExecutionFacility<
            TPoolIdentity,
            TRecordCapacity,
            TCallableCapacity,
            TResultCapacity,
            Workers<TWorkers...>,
            TQueueObservation
        >,
        TManagedContextRouter,
        TExecutionContextProvider,
        TMutexProvider,
        TFirstContextIndex,
        TExecutionContextCapacity
    > final {

        private:

            /// Concrete Task facility Type represented by this owned resource.
            using Facility = TaskFacilityRuntime<
                TRecordCapacity::Value,
                TCallableCapacity::Value,
                TResultCapacity::Value,
                sizeof...(TWorkers),
                TFirstContextIndex,
                TExecutionContextCapacity,
                TMutexProvider,
                TManagedContextRouter,
                TQueueObservation
            >;

            /// Defines the compile-time contract for `WorkerDeclaration`.
            /// @tparam TWorkerIndex Compile-time index of a Worker within its facility.
            template<std::size_t TWorkerIndex>
            /// Static Worker declaration Type selected at a compile-time index.
            using WorkerDeclaration = std::tuple_element_t<
                TWorkerIndex,
                std::tuple<TWorkers...>
            >;

            /// Defines the compile-time contract for `WorkerContext`.
            /// @tparam TWorkerIndex Compile-time index of a Worker within its facility.
            template<std::size_t TWorkerIndex>
            /// Persistent execution-context Type used to realize one Worker declaration.
            using WorkerContext = TaskWorkerExecutionContext<
                TExecutionContextProvider,
                WorkerDeclaration<TWorkerIndex>::Properties::StackCapacity,
                Facility,
                TManagedContextRouter
            >;

            /// Tuple Type containing persistent Worker execution contexts selected by compile-time index.
            /// @tparam TIndices Worker indices expanded into the tuple Type.
            template<std::size_t... TIndices>
            using WorkerTuple = std::tuple<
                WorkerContext<TIndices>...
            >;

            /// Defines the compile-time contract for `WorkerArguments`.
            /// @tparam TWorkerIndex Compile-time index of a Worker within its facility.
            template<std::size_t TWorkerIndex>
            static typename WorkerContext<TWorkerIndex>::ConstructionArguments WorkerArguments(
                Facility& facility,
                TManagedContextRouter& router,
                const void* shutdownContext,
                bool (*isShutdownRequested)(const void*) noexcept
            ) noexcept {
                return typename WorkerContext<TWorkerIndex>::ConstructionArguments {
                    &facility,
                    &router,
                    static_cast<typename Facility::ManagedContextIndex>(
                        TFirstContextIndex + TWorkerIndex
                    ),
                    shutdownContext,
                    isShutdownRequested
                };
            }

            /// Direct-constructs the heterogeneous Worker tuple in final storage order.
            /// @tparam TIndices Worker indices expanded into direct Worker construction.
            template<std::size_t... TIndices>
            static WorkerTuple<TIndices...> MakeWorkers(
                Facility& facility,
                TManagedContextRouter& router,
                const void* shutdownContext,
                bool (*isShutdownRequested)(const void*) noexcept,
                std::index_sequence<TIndices...>
            ) noexcept {
                return WorkerTuple<TIndices...>(
                    WorkerArguments<TIndices>(
                        facility,
                        router,
                        shutdownContext,
                        isShutdownRequested
                    )...
                );
            }

            /// Concrete tuple Type returned by Worker construction.
            using WorkersTuple = decltype(
                MakeWorkers(
                    std::declval<Facility&>(),
                    std::declval<TManagedContextRouter&>(),
                    nullptr,
                    nullptr,
                    std::make_index_sequence<sizeof...(TWorkers)>{}
                )
            );

            // Owned facility and Worker topology.

            /// Deterministic Task facility state owned directly by this topology resource.
            Facility _facility;

            /// Persistent Worker execution contexts owned directly by this topology resource.
            WorkersTuple _workers;


            // Infrastructure lifecycle helpers.

            /// Defines the compile-time contract for `DestroyInitializedPrefix`.
            /// @tparam TIndex Compile-time resource or tuple index used by recursive traversal.
            template<std::size_t TIndex>
            ESPressio::Platform::Execution::ExecutionDestroyResult DestroyInitializedPrefix() noexcept {
                if constexpr (
                    TIndex == 0U
                ) {
                    return ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded;
                } else {
                    const auto result = std::get<TIndex - 1U>(
                        _workers
                    ).Destroy();

                    const auto tailResult = DestroyInitializedPrefix<TIndex - 1U>();

                    return result != ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded
                        ? result
                        : tailResult;
                }
            }


            /// Defines the compile-time contract for `InitializeNext`.
            /// @tparam TIndex Compile-time resource or tuple index used by recursive traversal.
            template<std::size_t TIndex>
            WorkerExecutionInitializationResult InitializeNext() noexcept {
                if constexpr (
                    TIndex == sizeof...(TWorkers)
                ) {
                    return WorkerExecutionInitializationResult::Succeeded;
                } else {
                    /// Static Worker/resource declaration Type represented by this specialization.
                    using Declaration = WorkerDeclaration<TIndex>;

                    const auto result = std::get<TIndex>(
                        _workers
                    ).Initialize(
                        Declaration::Properties::Priority,
                        Declaration::Properties::Affinity
                    );

                    if (result != WorkerExecutionInitializationResult::Succeeded) {
                        static_cast<void>(
                            DestroyInitializedPrefix<TIndex>()
                        );

                        return result;
                    }

                    return InitializeNext<TIndex + 1U>();
                }
            }

            /// Defines the compile-time contract for `RequestTerminationPrefix`.
            /// @tparam TIndex Compile-time resource or tuple index used by recursive traversal.
            template<std::size_t TIndex>
            ESPressio::Platform::Synchronization::SignalNotifyResult RequestTerminationPrefix(
                std::size_t startedCount
            ) noexcept {
                if constexpr (
                    TIndex == sizeof...(TWorkers)
                ) {
                    return ESPressio::Platform::Synchronization::SignalNotifyResult::Signaled;
                } else {
                    ESPressio::Platform::Synchronization::SignalNotifyResult result =
                        ESPressio::Platform::Synchronization::SignalNotifyResult::Signaled;

                    if (TIndex < startedCount) {
                        result = std::get<TIndex>(
                            _workers
                        ).RequestInfrastructureTermination();
                    }

                    const auto tailResult = RequestTerminationPrefix<TIndex + 1U>(
                        startedCount
                    );

                    return result != ESPressio::Platform::Synchronization::SignalNotifyResult::Signaled
                        ? result
                        : tailResult;
                }
            }

            /// Defines the compile-time contract for `JoinPrefix`.
            /// @tparam TIndex Compile-time resource or tuple index used by recursive traversal.
            template<std::size_t TIndex>
            ESPressio::Platform::Execution::ExecutionJoinResult JoinPrefix(
                std::size_t startedCount
            ) noexcept {
                if constexpr (
                    TIndex == sizeof...(TWorkers)
                ) {
                    return ESPressio::Platform::Execution::ExecutionJoinResult::Succeeded;
                } else {
                    ESPressio::Platform::Execution::ExecutionJoinResult result =
                        ESPressio::Platform::Execution::ExecutionJoinResult::Succeeded;

                    if (TIndex < startedCount) {
                        result = std::get<TIndex>(
                            _workers
                        ).Join(
                            ESPressio::Platform::Synchronization::WaitTimeout::Forever()
                        );
                    }

                    const auto tailResult = JoinPrefix<TIndex + 1U>(
                        startedCount
                    );

                    return result != ESPressio::Platform::Execution::ExecutionJoinResult::Succeeded
                        ? result
                        : tailResult;
                }
            }

            /// Defines the compile-time contract for `StartNext`.
            /// @tparam TIndex Compile-time resource or tuple index used by recursive traversal.
            template<std::size_t TIndex>
            ESPressio::Platform::Execution::ExecutionStartResult StartNext(
                std::size_t& startedCount
            ) noexcept {
                if constexpr (
                    TIndex == sizeof...(TWorkers)
                ) {
                    return ESPressio::Platform::Execution::ExecutionStartResult::Succeeded;
                } else {
                    const auto result = std::get<TIndex>(
                        _workers
                    ).StartInfrastructure();

                    if (
                        result !=
                        ESPressio::Platform::Execution::ExecutionStartResult::Succeeded
                    ) {
                        if constexpr (!HasContextBinding<TManagedContextRouter>) {
                        static_cast<void>(
                            RequestTerminationPrefix<0U>(
                                startedCount
                            )
                        );

                        static_cast<void>(
                            JoinPrefix<0U>(
                                startedCount
                            )
                        );
                        }
                        // Selected startup delegates stop publication and bounded cleanup to the topology owner.

                        return result;
                    }

                    ++startedCount;

                    return StartNext<TIndex + 1U>(
                        startedCount
                    );
                }
            }

            /// Defines the compile-time contract for `RequestTerminationNext`.
            /// @tparam TIndex Compile-time resource or tuple index used by recursive traversal.
            template<std::size_t TIndex>
            ESPressio::Platform::Synchronization::SignalNotifyResult RequestTerminationNext() noexcept {
                if constexpr (
                    TIndex == sizeof...(TWorkers)
                ) {
                    return ESPressio::Platform::Synchronization::SignalNotifyResult::Signaled;
                } else {
                    const auto result = std::get<TIndex>(
                        _workers
                    ).RequestInfrastructureTermination();

                    const auto tailResult = RequestTerminationNext<TIndex + 1U>();

                    return result != ESPressio::Platform::Synchronization::SignalNotifyResult::Signaled
                        ? result
                        : tailResult;
                }
            }

            /// Defines the compile-time contract for `JoinNext`.
            /// @tparam TIndex Compile-time resource or tuple index used by recursive traversal.
            template<std::size_t TIndex>
            ESPressio::Platform::Execution::ExecutionJoinResult JoinNext(
                ESPressio::Platform::Synchronization::WaitTimeout timeout
            ) noexcept {
                if constexpr (
                    TIndex == sizeof...(TWorkers)
                ) {
                    return ESPressio::Platform::Execution::ExecutionJoinResult::Succeeded;
                } else {
                    const auto result = std::get<TIndex>(
                        _workers
                    ).Join(
                        timeout
                    );

                    if (
                        result !=
                        ESPressio::Platform::Execution::ExecutionJoinResult::Succeeded
                    ) {
                        return result;
                    }

                    return JoinNext<TIndex + 1U>(
                        timeout
                    );
                }
            }

            /// Defines the compile-time contract for `DestroyNext`.
            /// @tparam TIndex Compile-time resource or tuple index used by recursive traversal.
            template<std::size_t TIndex>
            ESPressio::Platform::Execution::ExecutionDestroyResult DestroyNext() noexcept {
                if constexpr (
                    TIndex == sizeof...(TWorkers)
                ) {
                    return ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded;
                } else {
                    const auto result = std::get<TIndex>(
                        _workers
                    ).Destroy();

                    if (
                        result !=
                        ESPressio::Platform::Execution::ExecutionDestroyResult::Succeeded
                    ) {
                        return result;
                    }

                    return DestroyNext<TIndex + 1U>();
                }
            }

            /// Returns the current Worker's dense context index when one Worker in this facility owns the current Platform context.
            /// @tparam TIndex Compile-time Worker index currently inspected by the recursive lookup.
            template<std::size_t TIndex>
            std::optional<typename Facility::ManagedContextIndex> CurrentContextIndexNext() const noexcept {
                if constexpr (
                    TIndex == sizeof...(TWorkers)
                ) {
                    return std::nullopt;
                } else {
                    if (
                        std::get<TIndex>(
                            _workers
                        ).IsCurrentContext()
                    ) {
                        return static_cast<typename Facility::ManagedContextIndex>(
                            TFirstContextIndex + TIndex
                        );
                    }

                    return CurrentContextIndexNext<TIndex + 1U>();
                }
            }

        public:

            /// Semantic identity Type of this Task pool.
            using PoolIdentity = TPoolIdentity;
            /// Concrete Task-facility runtime Type owned by this resource.
            using FacilityRuntime = Facility;

            /// Defines the compile-time contract for `TaskForCallable`.
            /// @tparam TCallable Callable Type being dispatched or adapted.
            template<class TCallable>
            /// Task handle Type produced for the supplied callable.
            using TaskForCallable = typename Facility::template TaskForCallable<TCallable>;

            /// Defines the compile-time contract for `DispatchResultFor`.
            /// @tparam TCallable Callable Type being dispatched or adapted.
            template<class TCallable>
            /// Typed dispatch result produced for the supplied callable.
            using DispatchResultFor = typename Facility::template DispatchResultFor<TCallable>;

            /// Number of Workers owned by this facility.
            static constexpr std::size_t WorkerCount = sizeof...(TWorkers);


            // Construction.

            /// Constructs the facility and every persistent Worker against the stable topology router.
            TaskFacilityOwnedRuntime(
                TManagedContextRouter& router,
                const void* shutdownContext,
                bool (*isShutdownRequested)(const void*) noexcept
            ) noexcept :
                _facility(router),
                _workers(
                    MakeWorkers(
                        _facility,
                        router,
                        shutdownContext,
                        isShutdownRequested,
                        std::make_index_sequence<sizeof...(TWorkers)>{}
                    )
                ) {}


            // Infrastructure lifecycle.

            /// Validates facility synchronization and initializes every persistent Worker context.
            WorkerExecutionInitializationResult Initialize() noexcept {
                if (
                    _facility.ValidateSynchronization() !=
                    TaskFacilitySynchronizationResult::Ready
                ) {
                    return WorkerExecutionInitializationResult::ProviderFailure;
                }

                return InitializeNext<0U>();
            }

            /// Starts every initialized Worker transactionally in declaration order.
            ESPressio::Platform::Execution::ExecutionStartResult StartInfrastructure() noexcept {
                std::size_t startedCount = 0U;

                return StartNext<0U>(
                    startedCount
                );
            }

            /// Wakes every Worker so rollback or terminal infrastructure termination can be observed.
            ESPressio::Platform::Synchronization::SignalNotifyResult RequestInfrastructureTermination() noexcept {
                return RequestTerminationNext<0U>();
            }

            /// Joins every persistent Worker using the supplied Platform wait budget.
            ESPressio::Platform::Execution::ExecutionJoinResult JoinInfrastructure(
                ESPressio::Platform::Synchronization::WaitTimeout timeout
            ) noexcept {
                return JoinNext<0U>(
                    timeout
                );
            }

            /// Continues selected Worker teardown with one shared budget across the complete facility.
            ThreadingFinalizationResult FinalizeBounded(
                MonotonicWaitBudget& budget
            ) noexcept requires (HasContextBinding<TManagedContextRouter>) {
                auto result = ThreadingFinalizationResult::Completed;
                std::apply(
                    [&budget, &result](auto&... workers) noexcept {
                        const auto visit = [&budget, &result](auto& worker) noexcept {
                            const auto next = worker.FinalizeBounded(budget);
                            if (next != ThreadingFinalizationResult::Completed) { result = next; }
                        };
                        (visit(workers), ...);
                    },
                    _workers
                );
                return result;
            }

            /// Destroys every initialized Worker execution context after successful join.
            ESPressio::Platform::Execution::ExecutionDestroyResult DestroyInfrastructure() noexcept {
                return DestroyNext<0U>();
            }


            // Lifecycle-gated owner dispatch target.

            /// Defines the compile-time contract for `Dispatch`.
            /// @tparam TCallable Callable Type being dispatched or adapted.
            template<class TCallable>
            auto Dispatch(
                TCallable&& callable,
                TaskDispatchPolicy policy,
                Duration timeout = Duration{}
            ) {
                return _facility.Dispatch(
                    std::forward<TCallable>(
                        callable
                    ),
                    policy,
                    timeout
                );
            }


            // Facility access.

            /// Returns mutable access to the owned Task facility runtime for topology coordination.
            Facility& FacilityState() noexcept {
                return _facility;
            }

            /// Returns read-only access to the owned Task facility runtime.
            const Facility& FacilityState() const noexcept {
                return _facility;
            }


            // Structural context resolution.

            /// Returns the dense Worker context index owned by this facility when one is currently executing.
            std::optional<typename Facility::ManagedContextIndex> CurrentContextIndex() const noexcept {
                return CurrentContextIndexNext<0U>();
            }

            /// Indicates whether the supplied dense Worker context currently observes Task cancellation.
            bool IsContextInterrupted(
                typename Facility::ManagedContextIndex contextIndex
            ) noexcept {
                if (
                    contextIndex < static_cast<typename Facility::ManagedContextIndex>(
                        TFirstContextIndex
                    ) ||
                    contextIndex >= static_cast<typename Facility::ManagedContextIndex>(
                        TFirstContextIndex + WorkerCount
                    )
                ) {
                    return false;
                }

                return _facility.IsCancellationRequestedForContext(
                    contextIndex
                );
            }


            // Shutdown cooperation.

            /// Applies terminal-shutdown cancellation semantics to queued and running Tasks in this facility.
            TaskFacilityShutdownCancellationResult BeginShutdownCancellation() noexcept {
                return _facility.BeginShutdownCancellation();
            }

            /// Indicates whether this facility has no queued or actively executing Task work.
            bool IsExecutionQuiescent() noexcept {
                return _facility.IsExecutionQuiescent();
            }

    };

} // ESPressio::Threading::Detail
