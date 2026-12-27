---
name: diagnose-janus-esp-idf
description: Diagnose Janus Bridge ESP-IDF build, configuration and environment failures. Use for build errors, SDK versions, dependencies or menuconfig issues.
---

# Diagnose ESP-IDF

1. Read the actual error and identify its phase. Check the README, ESP-IDF version, selected Python environment, target, sdkconfig and dependency lock only as relevant.
2. Trace the cause before changing configuration. Keep existing settings and locked dependencies unless the task requires a change.
3. Use the available ESP-IDF integration or documented build workflow; validate with the smallest relevant build or check. Report exact failures and untested environments.
4. Never erase, flash, clean build data or install dependencies without need and appropriate authorization; avoid exposing credentials in logs.
