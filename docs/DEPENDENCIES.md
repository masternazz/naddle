# Dependency and distribution strategy

Status: provisional decision for the private pre-alpha. This is an engineering
policy, not legal advice; distribution terms require review before a public or
commercial release.

## Distribution posture

Naddle remains private-source while the recorder is prototyped. No repository
license is granted yet. The engine must therefore avoid dependencies that would
require the combined Naddle application to be distributed under a reciprocal
open-source license.

If the owners later choose an open-source model, that is a deliberate project
decision rather than an accidental result of linking a capture library.

## Approved foundation

- C++20 standard library
- Windows SDK and system APIs: Win32, COM, Direct3D 11, DXGI, Windows Graphics
  Capture, WASAPI, and Media Foundation
- CMake/MSVC for the build
- GitHub-maintained CI actions pinned by major version

These cover initial capture, audio, hardware encoding, diagnostics, and UI
experiments without adding a third-party media framework.

## Deferred dependencies

### libobs

Do not link libobs during the private-source prototype. OBS Studio/libobs uses
GPL v2-or-later terms. It can be reconsidered only if Naddle intentionally
adopts a compatible GPL distribution model and the owners accept the resulting
source-distribution obligations.

### FFmpeg libraries

FFmpeg is not approved yet. FFmpeg is primarily LGPL v2.1-or-later, but optional
GPL components change the effective license. If Naddle later uses FFmpeg, the
proposal must use dynamically linked DLLs from a reproducible LGPL-only build,
exclude GPL/nonfree components, ship corresponding source/build information,
and complete the project's compliance checklist. Codec patent and distribution
questions are separate from copyright licensing and also need review.

### Codec vendor SDKs

Prefer encoders exposed by Windows Media Foundation for the first prototype.
Direct NVENC, AMF, or oneVPL SDK integration requires a separate proposal that
records redistribution terms, driver/runtime requirements, supported hardware,
and a fallback path.

### Desktop UI

The engine remains independent of UI technology. WinUI 3 through the stable
Windows App SDK is the preferred first desktop option, but it is added only
after capture and replay APIs stabilize. The repository must pin the chosen
Windows App SDK version and document packaged versus unpackaged deployment.

## Adding a dependency

Every proposal must record:

1. The exact problem that cannot reasonably use an existing approved component
2. Version and upstream source
3. License and notices
4. Static/dynamic/process-boundary integration
5. Reproducible build or binary provenance
6. Security/update owner
7. Installer size and runtime impact
8. Removal or replacement strategy

Dependencies are pinned, reviewed in a pull request, and updated through an
auditable automated process where possible.
