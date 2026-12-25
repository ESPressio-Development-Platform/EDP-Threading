#include <ESPressio_Threading.hpp>
#include <ESPressio_Platform_ESP_IDF_ExecutionContext.hpp>
#include <ESPressio_Platform_ESP_IDF_SpinLock.hpp>
#include <ESPressio_Platform_FreeRTOS.hpp>
#include <timing/EspTimerMonotonicTimebaseProvider.hpp>
#include <clock/MonotonicClockProvider.hpp>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <source_location>

namespace Qualification {

    namespace T = ESPressio::Threading;
    namespace C = ESPressio::Clock;
    namespace P = ESPressio::Platform;

    void Require(bool condition, std::source_location location = std::source_location::current()) noexcept {
        if (!condition) {
            std::printf("QUEUE_OBSERVATION_FAIL line=%u\n", unsigned(location.line()));
            std::fflush(stdout);
            std::abort();
        }
    }

    /// The fixtures exercise owner hooks using bounded, synthetic session identities.
    template<std::uint64_t TQueue, bool TCrossCore = true>
    struct Probe final {

        static constexpr bool Enabled = true;
        struct Metadata final {
            std::uint64_t Origin;
            std::uint64_t Admission;
            std::uint64_t Queue;
            std::uint64_t AcceptedAt;
        };

        // Single publisher and single receiving Worker own disjoint counters.
        inline static std::uint64_t Attempts = 0;
        inline static unsigned Accepted = 0;
        inline static unsigned Rejected = 0;
        inline static unsigned Abandoned = 0;
        inline static unsigned Started = 0;
        inline static unsigned Finished = 0;
        inline static std::uint64_t LastAdmission = 0;
        inline static std::uint64_t SumDelay = 0;
        inline static std::uint64_t MaxDelay = 0;
        inline static int PublisherCore = -1;

        static std::uint64_t BeginAdmission() noexcept {
            PublisherCore = xPortGetCoreID();
            return ++Attempts;
        }

        static Metadata AcceptAdmission(std::uint64_t attempt) noexcept {
            ++Accepted;
            return {1U, attempt, TQueue, C::MonotonicNow().Nanoseconds()};
        }

        static void RejectAdmission(std::uint64_t, T::TaskQueueRejection reason) noexcept {
            Require(reason == T::TaskQueueRejection::Capacity);
            ++Rejected;
        }

        static void Abandon(const Metadata& metadata) noexcept {
            Require(metadata.Origin == 1U && metadata.Queue == TQueue);
            ++Abandoned;
        }

        static std::uint64_t BeginDispatch(const Metadata& metadata) noexcept {
            Require(metadata.Origin == 1U && metadata.Queue == TQueue);
            Require(metadata.Admission > LastAdmission);
            if constexpr (TCrossCore) { Require(xPortGetCoreID() != PublisherCore); }
            LastAdmission = metadata.Admission;
            const auto now = C::MonotonicNow().Nanoseconds();
            Require(now >= metadata.AcceptedAt);
            const auto delay = now - metadata.AcceptedAt;
            SumDelay += delay;
            if (delay > MaxDelay) { MaxDelay = delay; }
            return ++Started;
        }

        static void EndDispatch(std::uint64_t dispatch, T::TaskQueueInvocationEnd outcome) noexcept {
            Require(dispatch == Finished + 1U);
            Require(outcome == T::TaskQueueInvocationEnd::Completed);
            ++Finished;
        }
    };

    struct ObservedPool {};
    struct PlainPool {};
    struct Dedicated { void operator()() const noexcept {} };
    using Observed = Probe<11U>;
    using Isolated = Probe<12U>;
    using Worker = T::Workers<T::Worker<T::StackCapacity<4096U>, T::Affinity<1U>>>;
    using Topology = T::ThreadingTopology<
        T::TaskExecutionFacility<ObservedPool, T::TaskRecordCapacity<2U>, T::CallableCapacity<32U>,
            T::ResultCapacity<0U>, Worker, Observed>,
        T::TaskExecutionFacility<PlainPool, T::TaskRecordCapacity<2U>, T::CallableCapacity<32U>,
            T::ResultCapacity<0U>, Worker>,
        T::DedicatedWorkerLease<Dedicated, T::TaskRecordCapacity<1U>, T::CallableCapacity<32U>,
            T::ResultCapacity<0U>, T::StackCapacity<4096U>, T::Affinity<1U>, T::ObserveTaskQueue<Isolated>>
    >;
    using Runtime = T::StaticThreadingRuntime<Topology, std::tuple<>, P::FreeRTOS::Synchronization::SignalProvider,
        P::ESPIDF::Execution::ExecutionContextProvider, P::ESPIDF::Synchronization::SpinLockProvider,
        P::FreeRTOS::Synchronization::MutexProvider>;
    Runtime Workers(std::tuple<>{});
    std::atomic<bool> Entered{false};
    std::atomic<bool> Release{false};

    template<class TPredicate>
    void Wait(TPredicate predicate) noexcept {
        const auto start = C::MonotonicNow().Nanoseconds();
        while (!predicate()) {
            Require(C::MonotonicNow().Nanoseconds() - start < 3000000000ULL);
            vTaskDelay(1U);
        }
    }

    template<class TPool>
    std::uint64_t Exercise() noexcept {
        const auto start = C::MonotonicNow().Nanoseconds();
        for (unsigned index = 0; index < 64; ++index) {
            auto result = Workers.Dispatch<TPool>([]() noexcept {}, T::TaskDispatchPolicy::Queue);
            Require(result.IsSucceeded());
            auto task = result.TakeTask();
            Wait([&] { return task.IsFinished(); });
        }
        return C::MonotonicNow().Nanoseconds() - start;
    }

    /// Measures the same owner path without scheduler polling, with and without observation.
    /// The callback has identical observable work in both configurations.
    template<class TPolicy>
    std::uint64_t ExerciseCore() noexcept {
        using namespace T::Detail;
        TaskFacilityCore<2U, 32U, 0U, 3U, TPolicy> core;
        std::atomic<unsigned> calls{0U};
        T::TaskContext context(nullptr, [](const void*) noexcept { return false; });
        const auto start = C::MonotonicNow().Nanoseconds();
        for (unsigned index = 0U; index < 4096U; ++index) {
            const auto admitted = core.Admit([&]() noexcept {
                calls.fetch_add(1U, std::memory_order_relaxed);
            });
            Require(admitted.IsAdmitted());
            const auto claimed = core.ClaimNextForWorker(0U);
            Require(claimed.IsClaimed());
            const auto binding = claimed.Binding().value();
            const auto outcome = core.Invoke(binding.RecordIndex, context);
            core.PublishInvocationOutcome(binding.RecordIndex, binding.Phase, outcome);
            core.ReleaseOwner(binding.RecordIndex, binding.Phase);
            Require(core.Reclaim(binding.RecordIndex, binding.Phase) == TaskReclaimResult::Reclaimed);
        }
        const auto elapsed = C::MonotonicNow().Nanoseconds() - start;
        Require(calls.load(std::memory_order_relaxed) == 4096U);
        return elapsed;
    }

    void Run() noexcept {
        Require(xPortGetCoreID() == 0);
        using Timebase = P::ESPIDF::Timing::EspTimerMonotonicTimebaseProvider;
        static Timebase source;
        static C::MonotonicClockProvider<Timebase> clock(source);
        Require(C::BindMonotonicClock(clock));
        Require(Workers.Initialize() == T::ThreadingInitializationResult::Succeeded);
        Require(Workers.Start() == T::ThreadingStartResult::Succeeded);

        auto firstResult = Workers.Dispatch<ObservedPool>([]() noexcept {
            Entered.store(true, std::memory_order_release);
            Wait([] { return Release.load(std::memory_order_acquire); });
        }, T::TaskDispatchPolicy::Queue);
        Require(firstResult.IsSucceeded());
        {
            auto first = firstResult.TakeTask();
            Wait([] { return Entered.load(std::memory_order_acquire); });
            auto secondResult = Workers.Dispatch<ObservedPool>([]() noexcept { Require(false); }, T::TaskDispatchPolicy::Queue);
            Require(secondResult.IsSucceeded());
            auto second = secondResult.TakeTask();
            auto refused = Workers.Dispatch<ObservedPool>([]() noexcept { Require(false); }, T::TaskDispatchPolicy::AbandonImmediately);
            Require(!refused.IsSucceeded());
            Require(second.Cancel() == T::TaskCancelResult::Accepted);
            Release.store(true, std::memory_order_release);
            Wait([&] { return first.IsFinished() && second.IsFinished(); });
        }

        const auto plain = Exercise<PlainPool>();
        const auto observed = Exercise<ObservedPool>();
        auto isolated = Workers.DispatchDedicated<Dedicated>(Dedicated{}, T::TaskDispatchPolicy::Queue);
        Require(isolated.IsSucceeded());
        {
            auto task = isolated.TakeTask();
            Wait([&] { return task.IsFinished(); });
        }
        Require(Workers.BeginShutdown() == T::ThreadingShutdownResult::Accepted);
        Wait([] { return Workers.IsExecutionQuiescent(); });
        Require(Workers.FinalizeShutdown() == T::ThreadingFinalizationResult::Completed);
        Require(Observed::Accepted == 66 && Observed::Rejected == 1 && Observed::Abandoned == 1);
        Require(Observed::Started == 65 && Observed::Finished == 65);
        Require(Isolated::Accepted == 1 && Isolated::Started == 1 && Isolated::Finished == 1);
        using DefaultRecord = T::Detail::TaskRecord<32U, 0U, 2U, 3U>;
        using SelectedRecord = T::Detail::TaskRecord<32U, 0U, 2U, 3U, Observed>;
        std::printf("QUEUE_COST default=%u observed=%u metadata=%u plain64_ns=%llu observed64_ns=%llu mean_queue_ns=%llu max_queue_ns=%llu\n",
            unsigned(sizeof(DefaultRecord)), unsigned(sizeof(SelectedRecord)), unsigned(sizeof(Observed::Metadata)),
            (unsigned long long)plain, (unsigned long long)observed,
            (unsigned long long)(Observed::SumDelay / Observed::Started), (unsigned long long)Observed::MaxDelay);
        // Alternating runs reduce ordering bias. These are fixture measurements without
        // a real capture provider or a Worker lock, so they are not a system overhead bound.
        const auto corePlain1 = ExerciseCore<T::NoTaskQueueObservation>();
        const auto coreObserved1 = ExerciseCore<Probe<13U, false>>();
        const auto corePlain2 = ExerciseCore<T::NoTaskQueueObservation>();
        const auto coreObserved2 = ExerciseCore<Probe<13U, false>>();
        std::printf("QUEUE_CORE_4096_NS plain1=%llu observed1=%llu plain2=%llu observed2=%llu\n",
            (unsigned long long)corePlain1, (unsigned long long)coreObserved1,
            (unsigned long long)corePlain2, (unsigned long long)coreObserved2);
        std::puts("QUEUE_OBSERVATION_PASS");
        std::fflush(stdout);
    }

} // Qualification

extern "C" void app_main() { Qualification::Run(); }
