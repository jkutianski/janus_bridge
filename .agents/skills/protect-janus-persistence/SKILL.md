---
name: protect-janus-persistence
description: Safeguard Janus Bridge persistence, NVS migrations, OTA, rollback and partition changes. Use for updates, storage or recovery work.
---

# Protect persistence and updates

1. Trace the affected stored schema, partition layout, bootloader and OTA selection using code, tests and README. Identify existing installations and upgrade/downgrade paths.
2. Check migration, partial writes, interrupted updates, rollback, recovery and compatibility with earlier firmware. Preserve devices, credentials, TLS identity and Matter fabrics unless explicitly requested otherwise.
3. For changes, add focused tests, document migration and backup requirements, and run relevant tests and build.
4. Report untested hardware scenarios. Never erase or flash a device without explicit authorization.
