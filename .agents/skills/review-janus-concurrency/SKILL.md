---
name: review-janus-concurrency
description: Analyze Janus Bridge task synchronization, locking and races. Use for concurrent device operations, callbacks, sockets or shared state.
---

# Review Janus concurrency

1. Trace the relevant tasks, callbacks, shared state and object lifetimes; identify locks, ownership and asynchronous handoffs.
2. Check lock ordering, blocking, reentrancy, stale socket generations, reconnect and edit/delete races as applicable. Preserve Matter stack-lock requirements and per-device synchronization.
3. If changes are requested, use existing synchronization patterns and add focused tests for the affected interleavings. Run relevant tests and build.
4. Describe evidence, remaining race risks and hardware scenarios not tested; do not claim race freedom without proof.
