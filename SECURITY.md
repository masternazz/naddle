# Security policy

## Reporting a vulnerability

Private reporting on GitHub is not switched on for this repository. What works today:

1. Open an issue that says you have a security problem, with no details (no reproduction, no recordings).
2. Ask in it for a private way to send the details. The maintainer will answer there with a contact.

Once you have a private contact, include a minimal reproduction, the version or commit, your Windows
version, and the impact. Do not include real credentials or private recordings.

Vulnerabilities involving arbitrary file access, privilege escalation, capture without user intent, or
exposure of recorded media should always go this private route, never a public issue with details.

## Current support

Naddle is alpha software. Only the newest alpha release and the `main` branch get fixes.
It must not yet be treated as a security-hardened recorder or installed on sensitive systems.

## Security principles

- Local recording works without an account or network service.
- Recording state is visible and can be stopped immediately.
- Logs never contain captured frames, audio samples, or authentication tokens. The only log V3 keeps is
  `%LOCALAPPDATA%\Naddle\v3\recorder.log` (at most about 16 KB): when the recorder started and why it ended.
  It holds no window titles and no clip names.
- Updates will be signed and verified before an updater is released.
- Administrator rights are not required for normal capture.
- Capture techniques that may interact with anti-cheat systems require an
  explicit security and compatibility review.
