# Naddle V2 Completion Design

## Intent

Finish the remaining V2 work so Naddle is safer to update, easier to tailor to individual games, and prepared for a strictly local Voice Clip feature. The priority is trust: no update changes files without an explicit user confirmation, no voice data leaves the PC, and no background Studio work is added to Recorder Host.

## Goals

- Prove upgrade, downgrade, and rollback behavior with copied temporary installs.
- Let users create and edit persisted per-game profiles from Studio.
- Add an opt-in Voice Clip capability gate that never records, stores, or transmits speech unless a later local listener is explicitly enabled.
- Reconcile product documentation and add a repeatable hardware-validation checklist.

## Non-goals

- Cloud speech recognition, cloud storage, accounts, and game-event auto-highlights.
- A permanent Studio or speech process while Voice Clips are disabled.
- Claiming cross-vendor hardware support without authorized runs on those machines.
- Replacing or deleting configured clip folders, `Videos\Naddle`, clips, or settings during updates.

## Constraints

- Windows 10/11, C++20, CMake, and Visual Studio 2022.
- Recorder Host remains the only capture owner.
- Every state-changing update operation needs its own user action and confirmation.
- Voice recognition must remain local and retain neither raw microphone audio nor transcripts.

## Approaches considered

### Reliability-first, then configuration, then voice — selected

Copied-install updater tests prove the existing update implementation without touching a real installation. Studio then gains a profile-management screen using the already persisted `GameProfile` model. Finally, Voice Clips begin with a Windows local-capability gate. This order protects existing clips and settings before adding new microphone behavior.

### Voice-first

This would make the visible feature arrive sooner but adds new microphone privacy and lifecycle behavior before the updater has full fixture coverage. Rejected because update safety and profile editing are more foundational.

### Release-only validation

This would avoid new functionality but leaves the existing per-game and local-voice product commitments incomplete. Rejected because the user asked to finish all remaining V2 work.

## Design

### Updater fixtures

`naddle-updater` gains an internal fixture-only application-root override accepted only by tests. Tests create copied executables and a separate clip/config fixture below `%TEMP%`. Confirmed install creates the rollback snapshot before copying only the five approved binaries. Confirmed rollback restores only those binaries. Tests assert clip and config fixture bytes never change.

### Per-game profiles

Studio gains a Profiles window accessible from Settings. It lists persisted `GameProfile` entries and supports Add, Save, and Remove. A profile has a display name, an exact executable path or filename match, and a complete `AppSettings` snapshot initialized from current defaults. Saving validates through `validate_profiles`, writes with `ConfigurationStore`, and asks Host to reload through existing IPC. Global settings remain untouched unless the user saves them separately.

### Voice Clip capability gate

The engine exposes a deterministic `VoiceCapability` result. The Windows implementation checks whether local speech-recognition support is present; it does not begin recognition or install anything. Studio shows Voice Clips as off by default and unavailable with a local explanation when Windows cannot support local recognition. This task deliberately does not add listener startup: a later listener requires a separate consent design for phrase selection, cooldown, and microphone lifecycle.

### Release validation

Documentation records completed work honestly and gives an operator checklist for authorized real-machine validation: CPU-only and vendor hardware where available, capture modes, audio routes, focus privacy, storage pressure, sleep/resume, updater, and uninstall. Automated Release build, CTest, packaging, and installer smoke tests remain required.

## Acceptance criteria

1. Copied-install update, downgrade, and rollback tests pass without touching any non-fixture path.
2. Studio can create, edit, delete, persist, and reload a valid per-game profile.
3. Voice Clip is visibly off by default and never silently starts or accesses network services.
4. Project docs no longer claim completed tray, Studio, storage, or update work is pending.
5. Debug and Release CTest pass; the unsigned package and installer smoke test pass.

## Builder review

Reviewed against the existing codebase: `GameProfile`, profile validation, settings persistence, authenticated Host reload, rollback snapshots, and Studio settings already exist. The implementation should reuse them rather than introduce another profile format or update service. The local Voice Clip probe is intentionally a capability gate, not a listener; the actual listener is not safe to invent without a user-approved microphone/phrase lifecycle design.
