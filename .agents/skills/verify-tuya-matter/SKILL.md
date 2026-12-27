---
name: verify-tuya-matter
description: Verify Tuya-to-Matter compatibility, mappings, commands and reports in Janus Bridge. Use for device, profile or interoperability changes.
---

# Verify Tuya and Matter behavior

1. Identify the device, profile, DP types and both command/report paths. Inspect the relevant mapping, endpoint and profile code and tests.
2. Verify direction, scaling, inversion, bounds, state updates and endpoint identity where applicable. Do not assume DP meanings across devices.
3. If changes are requested, preserve existing device behavior and add focused regression tests for changed cases.
4. Run relevant tests and build. Validate with the specified Tuya device and Matter controller when available; distinguish host results from hardware interoperability.
