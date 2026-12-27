---
name: optimize-janus-cpu
description: Measure or reduce Janus Bridge CPU usage. Use for profiling hot paths, task load, polling, or computational overhead.
---

# Optimize Janus CPU

1. Define a representative workload and baseline task/core CPU time or runtime statistics on hardware when available. Include idle and active conditions.
2. Profile the relevant path before changing it; inspect polling, repeated work, allocations and lock contention. Avoid busy-waiting and guesses about bottlenecks.
3. If changes are requested, make the smallest change that preserves scheduling, synchronization, errors and observable behavior. Run relevant tests and build.
4. Compare CPU, RAM and message latency under the same workload. Report methodology, results and anything not measured; never fabricate improvements.
