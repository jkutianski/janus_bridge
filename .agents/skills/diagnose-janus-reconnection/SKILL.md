---
name: diagnose-janus-reconnection
description: Diagnose Janus Bridge connectivity, Tuya device liveness and recovery. Use for offline devices, reconnect loops or interrupted networks.
---

# Diagnose reconnection

1. Identify the affected device, network conditions and observed timeline without collecting credentials. Trace configuration, liveness and reconnection paths as relevant.
2. Check timeouts, retry policy, socket generations, concurrent operations and reachable-state updates. Distinguish evidence from hypotheses.
3. If changes are requested, preserve endpoint identity, manual operations and existing retry semantics; add focused failure and recovery tests.
4. Run relevant tests and build. Report recovery results, limits and hardware or network scenarios not tested.
