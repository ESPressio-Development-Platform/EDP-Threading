#pragma once

#include <cstdint>
#include <type_traits>
#include <utility>

namespace ESPressio::Threading {

    /// Owner-confirmed reason why publication did not commit.
    enum class TaskQueueRejection : std::uint8_t {
        Capacity = 0,
        Policy = 1,
        Interrupted = 2,
        Unknown = 3
    };


    /// Owner-observed end of a payload invocation.
    enum class TaskQueueInvocationEnd : std::uint8_t {
        Completed = 0,
        Cancelled = 1
    };


    /// Default queue observation policy. Empty state and no observation operations.
    struct NoTaskQueueObservation final {

        /// Compile-time selection of queue observation.
        static constexpr bool Enabled = false;

        /// Empty per-record state.
        struct Metadata final {};

    };


    namespace Detail {

        /// Compile-time admission scope. The enabled policy owns the observation token.
        /// @tparam TPolicy Queue observation policy selected by the application.
        /// @tparam TEnabled Whether the policy supplies recording operations.
        template<class TPolicy, bool TEnabled = TPolicy::Enabled>
        class TaskQueueAdmission;

        /// Disabled admission has no observation state or calls.
        template<class TPolicy>
        class TaskQueueAdmission<TPolicy, false> final {};

        /// Tracks the publication attempt until owner-confirmed acceptance or rejection.
        template<class TPolicy>
        class TaskQueueAdmission<TPolicy, true> final {

            private:

                /// Context-local attempt value returned by the selected policy.
                using Attempt = decltype(TPolicy::BeginAdmission());

                /// The publishing context's observation token.
                Attempt _attempt = TPolicy::BeginAdmission();

                /// Indicates that the attempt has already received an outcome.
                bool _finished = false;

            public:

                /// Starts observation before any admission wait or queue mutation.
                TaskQueueAdmission() noexcept = default;

                /// Admission ownership cannot be transferred.
                TaskQueueAdmission(const TaskQueueAdmission&) = delete;

                /// Records unknown outcome if an attempt escapes without explicit resolution.
                ~TaskQueueAdmission() noexcept {
                    Reject(TaskQueueRejection::Unknown);
                }

                /// Commits the accepted observation exactly once while the queue is serialized.
                typename TPolicy::Metadata Accept() noexcept {
                    _finished = true;
                    return TPolicy::AcceptAdmission(_attempt);
                }

                /// Records a rejection only if the owner has yet to commit publication.
                void Reject(TaskQueueRejection reason) noexcept {
                    if (!_finished) {
                        _finished = true;
                        TPolicy::RejectAdmission(
                            _attempt,
                            reason
                        );
                    }
                }

                static_assert(noexcept(TPolicy::BeginAdmission()));
                static_assert(noexcept(TPolicy::AcceptAdmission(std::declval<Attempt&>())));
                static_assert(noexcept(TPolicy::RejectAdmission(std::declval<Attempt&>(), TaskQueueRejection::Unknown)));
                static_assert(noexcept(TPolicy::Abandon(std::declval<const typename TPolicy::Metadata&>())));
                static_assert(std::is_trivially_copyable_v<typename TPolicy::Metadata>);
                static_assert(std::is_nothrow_default_constructible_v<typename TPolicy::Metadata>);
        };

        /// Invocation-local observation kept only through the actual callback.
        /// @tparam TPolicy Queue observation policy.
        /// @tparam TEnabled Whether the policy supplies recording operations.
        template<class TPolicy, bool TEnabled = TPolicy::Enabled>
        class TaskQueueDispatch;

        /// Disabled invocation observation compiles away.
        template<class TPolicy>
        class TaskQueueDispatch<TPolicy, false> final {

            public:

                /// Accepts the empty record observation.
                explicit TaskQueueDispatch(const NoTaskQueueObservation::Metadata&) noexcept {}

                /// No observation is emitted.
                void End(TaskQueueInvocationEnd) noexcept {}

        };

        /// Holds the Worker-local dispatch identity while the callable executes.
        template<class TPolicy>
        class TaskQueueDispatch<TPolicy, true> final {

            private:

                /// Type of the Worker-local dispatch token.
                using Token = decltype(TPolicy::BeginDispatch(std::declval<const typename TPolicy::Metadata&>()));

                /// Worker-local token, independent of the publishing context.
                Token _token;

            public:

                /// Records the actual receiving-context invocation boundary.
                explicit TaskQueueDispatch(const typename TPolicy::Metadata& metadata) noexcept :
                    _token(TPolicy::BeginDispatch(metadata)) {}

                /// Records the observed ending of the callable.
                void End(TaskQueueInvocationEnd outcome) noexcept {
                    TPolicy::EndDispatch(
                        _token,
                        outcome
                    );
                }

                static_assert(noexcept(TPolicy::BeginDispatch(std::declval<const typename TPolicy::Metadata&>())));
                static_assert(noexcept(TPolicy::EndDispatch(std::declval<Token&>(), TaskQueueInvocationEnd::Completed)));
        };

    } // Detail

} // ESPressio::Threading
