# Security policy

## Reporting a vulnerability

Do not open a public issue for vulnerabilities involving arbitrary file access,
privilege escalation, unsafe updates, capture without user intent, or exposure
of recorded media. Use the repository's private security-advisory form instead.

Include a minimal reproduction, affected commit, Windows version, and impact.
Do not include real credentials or private recordings.

## Current support

Naddle is alpha software. Only the latest commit on `main` receives fixes.
It must not yet be treated as a security-hardened recorder or installed on
sensitive production systems.

## Security principles

- Local recording works without an account or network service.
- Recording state is visible and can be stopped immediately.
- Logs never contain captured frames, audio samples, or authentication tokens. The only log V3 keeps is
  `%LOCALAPPDATA%\Naddle\v3\recorder.log` (at most about 16 KB): when the recorder started and why it ended.
  It holds no window titles and no clip names.
- Updates will be signed and verified before the updater is released.
- Administrator rights are not required for normal capture.
- Capture techniques that may interact with anti-cheat systems require an
  explicit security and compatibility review.
