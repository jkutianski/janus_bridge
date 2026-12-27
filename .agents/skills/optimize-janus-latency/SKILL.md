---
name: optimize-janus-latency
description: Measure or reduce Tuya and Matter message latency in Janus Bridge. Use for command, report, and event delivery performance.
---

# Optimize Janus message latency

1. Trace the requested direction and define start/end events. Measure per-stage and end-to-end latency on representative devices and load; report sample count, median, p95 and maximum. Use a monotonic clock per device; synchronize clocks or measure round trips across devices.
2. Profile the actual bottleneck, including queues, scheduling, socket waits and lock contention where relevant. Avoid busy-waiting.
3. If changes are requested, preserve message ordering, protocol behavior, synchronization, retry/timeout semantics and error handling. Run relevant tests and build; validate interoperability on hardware when available.
4. Compare the same workload, including CPU, RAM and failure rate. Report tradeoffs and unmeasured results; never invent numbers.
