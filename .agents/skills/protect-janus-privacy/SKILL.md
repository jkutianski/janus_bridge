---
name: protect-janus-privacy
description: Protect credentials, sessions and sensitive data in Janus Bridge. Use for authentication, TLS configuration, logging or storage changes.
---

# Protect security and privacy

1. Trace the relevant data, authorization checks and storage or transport configuration. Consult the README's security limitations.
2. Preserve authentication, session controls and established cryptographic libraries. Check that logs, errors, tests and release artifacts do not expose secrets or pairing codes.
3. If changes are requested, add focused defensive tests and run relevant tests and build. Never use real credentials in fixtures or output.
4. Report verified protections and remaining limitations; do not claim guarantees beyond the evidence.
