# Task queue observation

An application may select an ordinary-context task queue observation policy for an individual TaskExecutionFacility or DedicatedWorkerLease. The Threading owner invokes the selected policy directly at the facility admission and execution boundaries. No new dependency on a recording library is required.

For an ordinary facility, use the sixth TaskExecutionFacility template argument for the policy Type. For a DedicatedWorkerLease, include ObserveTaskQueue<Policy> in its properties. The default NoTaskQueueObservation has no observation state. A policy with Enabled=false likewise selects the empty record representation. All ordinary unselected queues retain the original record capacity, payload and control representation.

An enabled policy defines a trivially copyable, nothrow default-constructible Metadata Type. Static, noexcept methods provide the following contract:

| Policy operation | Owner boundary |
| --- | --- |
| BeginAdmission() | Starts a publication attempt before the runtime acquires its facility lock or waits for capacity. Returns an attempt value. |
| AcceptAdmission(attempt) | Queue insertion has committed under the existing facility lock. Returns the accepted item's metadata by value before any Worker can receive the grant. |
| RejectAdmission(attempt, reason) | Resolves a failed pre-commit attempt. The reason is a Threading classification. |
| Abandon(metadata) | An accepted but still queued record is removed by cancellation or abandonment. |
| BeginDispatch(metadata) | The actual receiving Worker is about to invoke the callable. Returns a receiving-context value. |
| EndDispatch(token, outcome) | The callable returned, before its payload/result lifetime transition. |

AcceptAdmission and Abandon run under the existing facility mutex. Policy operations must be finite, nonblocking and non-reentrant into Threading. They must never influence the application Task outcome. Recording failure is owned by the policy. Policy hooks must use only ordinary-context qualified timing and identities. Bootstrap owns and prepares all required policy state before the selected task facility becomes operational, and retires it only after the Workers have ceased use. The policy must treat unbound producer contexts and exhausted or invalid identity as unavailable.

Metadata survives until the queued record has either been abandoned or dispatched. The next accepted incarnation overwrites it before the record becomes available to a Worker. A Worker grant is not dispatch. A caller may receive a failed dispatch result after the facility already accepted then abandoned the item, so the accepted event must never be replaced with a rejection. A lifecycle rejection before entering the facility is outside this facility publication boundary. Exceptions escaping a callable do not produce a normal EndDispatch; observers must preserve missing-end evidence.

The policy can choose just a timestamp for statistical queue measurements or the bounded by-value identities required for trace correlation. Neither a runtime registry nor an extra allocation is necessary.
