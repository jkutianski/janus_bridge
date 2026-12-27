---
name: optimize-janus-memory
description: Measure or reduce Janus Bridge RAM usage and fragmentation. Use for ESP32 heap, PSRAM, task stack, or allocation optimization.
---

# Optimize Janus memory

1. Define the workload and baseline: internal RAM and PSRAM free/minimum heap, largest free block, and relevant task stack high-water marks. Measure peaks and steady state on hardware when available.
2. Trace the relevant allocations and lifetimes. Check capability requirements before moving data between internal RAM and PSRAM; preserve allocation failure handling and concurrency.
3. If changes are requested, make the smallest evidenced change. Run relevant tests and build; compare the same metrics and workload, including fragmentation and latency.
4. Report before/after, tradeoffs and unmeasured items. Never invent measurements; host tests do not replace device validation.
