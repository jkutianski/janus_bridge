---
name: trace-janus-flow
description: Trace a Janus Bridge request, event, data path, or lifecycle across components. Use when asked how a feature works end to end.
---

# Trace a Janus flow

1. Identify the entry point and requested endpoint. Use the [code map](../../../README.md#code-organization) if needed.
2. Follow only the relevant calls and data through code, configuration and tests. Include asynchronous handoffs, persistence, errors or concurrency when relevant.
3. Summarize the path in order, with file paths and lines. Explain supported design reasons; distinguish inference from documented intent and note gaps.

Answer in the user's language. Do not edit files unless asked.
