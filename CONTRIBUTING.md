# Contributing to Naddle

Naddle is alpha software. Small, reviewable changes are preferred because
capture and audio failures can be hardware-specific.

V3 (`rust/` and `studio/`) is the current version. Its commands are in
[docs/v3/DEVELOPMENT.md](docs/v3/DEVELOPMENT.md). The prerequisites, build steps
and code style below that name CMake or C++ are for V2 (`engine/` and `apps/`).

## Prerequisites

- 64-bit Windows 10 or Windows 11
- Git
- Visual Studio 2022 or Build Tools 2022
- The **Desktop development with C++** workload
- CMake support for Windows (included with the Visual Studio CMake component)

## Build and test

From PowerShell:

```powershell
./scripts/build.ps1
./scripts/doctor.ps1
```

For the warnings-as-errors release configuration:

```powershell
./scripts/build.ps1 -Configuration Release
```

## Branch and pull-request workflow

1. Synchronize `main` before starting.
2. Create a branch such as `capture/window-picker` or `audio/device-enumeration`.
3. Keep commits focused and use an imperative subject.
4. Add tests for pure logic and focused diagnostics for hardware behavior.
5. Open a pull request and fill in the verification and hardware details.
6. Do not merge with a failing Windows or V3 Rust build.

Avoid committing directly to `main` once branch protection is enabled.

## Code style

- C++20, two-space indentation, and the checked-in `.clang-format` rules
- RAII for Windows handles and COM resources
- No work that can block on a real-time capture or audio callback
- No silent quality fallback: return an actionable capability/error result
- Keep Windows API details behind engine interfaces
- Avoid new dependencies until their license and maintenance cost are recorded

Format changed C++ files before opening a pull request:

```powershell
clang-format -i engine/src/example.cpp engine/include/example.hpp
```

## Privacy and diagnostic data

Never commit clips, microphone recordings, raw system audio, crash dumps,
tokens, signing certificates, or unsanitized logs. Logs should describe stream
formats and timing without containing captured media or application secrets.

## Definition of done

A change is done when it builds in Debug and Release, passes automated tests,
has a documented manual verification path where hardware is involved, and does
not make failure modes silent or destructive.
