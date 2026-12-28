# No Owner-Thread Restrictions

## Status

Accepted engine-wide rule.

This note supersedes every earlier recommendation that exposes creator-thread,
owner-thread, UI-thread, scene-thread or render-thread affinity as a
precondition of an engine API. Earlier documents remain valid for ownership,
lifetime, transaction and ordering decisions, but not for thread-identity
checks imposed on callers.

## Decision

Owner-thread restrictions are prohibited in Termin.

An engine operation must not fail, assert, log an error or become undefined
merely because it was called from a thread different from the thread that
created an object or initialized a subsystem. In particular, code must not:

- capture a creator thread ID and later compare calls against it;
- install mutation-thread checkers such as
  `Live module mutation must run on the integration owner thread`;
- require application, editor, Python or plugin code to marshal an otherwise
  valid operation to a privileged thread;
- expose hidden host-owned `defer(callback)` queues that obscure when and where
  application work will execute or exist only to satisfy owner-thread checks;
- use owner-thread affinity as a substitute for synchronization, immutable
  snapshots, transactional publication or explicit lifetime management;
- document a public method as safe only on an implicit owner/UI/render thread.

Existing restrictions of this kind are architectural debt and must be removed
from the engine, bindings and application code. New ones must not be added.

## Required replacement model

Thread safety belongs to the subsystem that owns the state, not to its callers.
Depending on the operation, the implementation must use one or more of:

- immutable input snapshots and prepared results;
- atomic batch/commit publication;
- explicit locking around shared mutable state;
- explicitly named subsystem executors at genuine external concurrency
  boundaries, with documented execution and completion semantics;
- versioned handles and liveness validation;
- synchronous completion or an explicit future/result for asynchronous work;
- deterministic teardown that coordinates in-flight operations.

Serialization is allowed as an internal implementation detail. Thread affinity
is not. A graphics backend, platform API or foreign library that itself has
thread constraints must be isolated behind an adapter that accepts calls from
arbitrary threads and performs the required internal serialization. That
constraint must not leak upward as an engine-wide caller obligation.

## Execution and publication

The July discussion assumed synchronous scene loading. The engine now
supports a [background scene provider](../engine/world.md#native-preload).
The session lends it a separate scene and waits for completion before
publishing the result. The important part of the decision is the explicit
handoff, including failure, cancellation and shutdown.

A caller-driven [dispatcher](../core/events.md#thread-access) is useful
where an application needs to choose when to run a callback. It cannot
provide lifetime guarantees for the objects captured by that callback.

## Error policy

Errors must describe the actual failed operation or resource condition.
Messages such as `must run on the owner thread`, `wrong thread` and
`thread-affinity violation` are not acceptable runtime outcomes. They indicate
an unfinished migration in the engine itself.

Removing a thread check without making the underlying state safe is also not
acceptable. The check and the unsafe ownership assumption must be eliminated
together.

## Immediate migration targets

The first mandatory cleanup targets are:

1. Remove `ModuleRuntime::MutationThreadChecker` and
   `TermModulesIntegration` owner-thread validation.
2. Make module discovery, load, unload, reload and shutdown safe through
   transaction boundaries and subsystem-owned synchronization.
3. Remove editor-side owner-action/defer choreography whose only purpose is to
   satisfy module-runtime thread identity.
4. Audit scene, resource, render, GUI, MCP and window code for creator-thread
   checks and replace them with internal coordination.
5. Update tests: tests must verify concurrent correctness and deterministic
   ordering, not rejection of calls from a non-owner thread.

The repository should contain no engine diagnostic enforcing owner-thread
affinity when this migration is complete.
