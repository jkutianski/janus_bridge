---
name: maintain-janus-consistency
description: Maintain consistency across Janus Bridge code, interfaces and documentation. Use when implementing, refactoring or reviewing related changes.
---

# Maintain code consistency

1. Inspect nearby code and existing helpers before changing anything. Follow applicable naming, types, ownership, synchronization and error-handling patterns without copying known bugs.
2. Trace affected callers, configurations, persisted formats, APIs and generated sources. Reuse shared logic; update dependent code and documentation together.
3. Keep changes scoped and preserve behavior unless explicitly requested. Do not edit generated output instead of its source.
4. For changes, add focused regression tests and run relevant checks and build. Report inconsistencies and unverified behavior with evidence.
