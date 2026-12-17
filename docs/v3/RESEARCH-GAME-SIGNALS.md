# Naddle V3 - telling a game from a non-game, offline and without touching it (2026-12-17)

Primary sources only where they exist. "not found" means I could not confirm it from a primary page.
Where only community reverse-engineering exists I say so. Local checks were read-only, on one Windows 11 test PC
(registry reads, file reads, a read of window styles, two perf-counter samples). Nothing was started, stopped, focused or
typed into. Paths and names of the games on it are left out on purpose.

Rule for all of this: nothing below reads another process's memory, injects, or hooks. Section 3 spells out which calls
cross that line.

## 1. Windows' own game knowledge

### 1a. `Windows.Gaming.Preview.GamesEnumeration.GameList`

- What it is: "a list of games on the local system" that is used for launching and for Game Mode settings (https://learn.microsoft.com/en-us/uwp/api/windows.gaming.preview.gamesenumeration.gamelist).
- Methods: `FindAllAsync()`, `FindAllAsync(packageFamilyName)`, `MergeEntriesAsync`, `UnmergeEntryAsync`; events `GameAdded/Removed/Updated` (same page). Capability required: `gameList`.
- Entry fields: `Category`, `DisplayInfo`, `GameModeConfiguration`, `LaunchableState`, `LauncherExecutable` ("the path to the game's executable"), `LaunchParameters`, `Properties`, `TitleId` (may be empty) (https://learn.microsoft.com/en-us/uwp/api/windows.gaming.preview.gamesenumeration.gamelistentry).
- Category enum: `Candidate` 0, `ConfirmedBySystem` 1, `ConfirmedByUser` 2; "has been confirmed to be a game by either the user or the system" (https://learn.microsoft.com/en-us/uwp/api/windows.gaming.preview.gamesenumeration.gamelistcategory).
- Warning on every page: "not available to all apps. Unless your developer account is specially provisioned by Microsoft, calls to these APIs will fail at runtime."
- Test PC result: called from an ordinary unpackaged PowerShell process it did NOT fail. It returned 790 entries: 596 `Candidate`, 194 `ConfirmedBySystem`, 0 `ConfirmedByUser`; 5 of the confirmed ones had empty display names. So it does list non-Store games (Candidate entries are mostly desktop exes Windows saw). That is observed behaviour, not documented, and Microsoft says it can fail; treat as a best-effort hint, never a dependency.
- Reliability read: `ConfirmedBySystem` looks useful, `Candidate` is far too broad (596 candidates vs a few hundred real games) to use alone. Cost: one async call, ms-scale; can be cached and refreshed on `GameAdded/Updated`.
- Gap: how Windows decides "confirmed by system" is not documented.

### 1b. `HKCU\System\GameConfigStore\Children`

- Microsoft documents none of `Children`, `MatchedExeFullPath` or `GameDVR_GameGUID` that I could find. The only docs found cover the machine-wide GameDVR values in the parent key (e.g. `GameDVR_Enabled`), via a community-answered Microsoft Q&A thread (https://learn.microsoft.com/en-us/answers/a/7368116). Treat the whole `Children` layout as undocumented and observed.
- Test PC, observed:
  - 281 child keys. Every child has `Type`, `Revision`, `Flags`, `Parent`.
  - `Type` = 1 on 228 entries, 2 on 53. All 53 Type-2 entries had no `MatchedExeFullPath`. Meaning of the Types: not found; they look like "exe-matched" versus "other/package" entries, but that is a guess.
  - 177 entries have `MatchedExeFullPath` (plus `LastAccessed`); 131 of those point under a Steam `steamapps\common` folder, 5 under an Epic folder, the rest elsewhere. Sample leaf names were real game executables (shipping builds, launch exes).
  - 221 have `TitleId`; 48 have `UtmItemId` (not found in any doc); a few have `Arguments`, `WorkingDirectory`, `ExeParentDirectory`, `ProcessDependencies`.
  - `Flags` varied (17, 19, 21, 51, 529, 561); meaning not found.
- Does it list only games the user marked? Not proven either way. 177 matched exes on a PC where the user never touched Game Bar per entry suggests Windows adds entries by itself when it sees a game-like process (Game Bar / Game Mode / fullscreen-optimization bookkeeping). The "Remember this is a game" prompt is not documented anywhere I could reach (search returned nothing).
- Use: a cheap `exe full path -> known game` lookup. Good recall for games run on this PC, because it is built from what ran. False positives: some matched entries are launcher helpers or tools (e.g. emulators, game-adjacent apps are present in the sample). Cost: a registry enumeration, about 281 keys; read once, re-read on change. Because the user already ran the game, this also covers games from launchers we do not parse.

### 1c. `SHQueryUserNotificationState`

- Values (https://learn.microsoft.com/en-us/windows/win32/api/shellapi/ne-shellapi-query_user_notification_state):
  - `QUNS_BUSY` (2): "a full-screen application is running or Presentation Settings are applied".
  - `QUNS_RUNNING_D3D_FULL_SCREEN` (3): "a full-screen (exclusive mode) Direct3D application is running".
  - `QUNS_PRESENTATION_MODE` (4): the user turned on presentation settings.
  - `QUNS_ACCEPTS_NOTIFICATIONS` (5), `QUNS_QUIET_TIME` (6), `QUNS_APP` (7, a Store app is running), `QUNS_NOT_PRESENT` (1).
- Function page (https://learn.microsoft.com/en-us/windows/win32/api/shellapi/nf-shellapi-shqueryusernotificationstate): it is about whether a notification is polite. It says no message is sent when a full-screen app starts or stops, so you must poll.
- It returns one machine-wide value, with no process or window attached. It does not say which window is the game. Whether a borderless-windowed game triggers 2 or 3: not documented. The wording says exclusive mode for 3, so a borderless window should not get 3. "Full-screen application" for 2 is not defined in the doc; treat as unknown, and a test is needed with a real borderless game (I did not start one). On the test PC with nothing fullscreen it returned 5.
- Use: a weak hint "something fullscreen is running", useful as a tie-breaker. Cheap (one call). Cannot name the window; also fires for a fullscreen video or presentation.

### 1d. Game Mode / `HasExpandedResources`

- `HasExpandedResources(BOOL*)` reports whether the calling app is in Game Mode (https://learn.microsoft.com/en-us/windows/win32/api/expandedresources/nf-expandedresources-hasexpandedresources). `GetExpandedResourceExclusiveCpuCount` gives the exclusive CPU sets the calling app would get (https://learn.microsoft.com/en-us/windows/win32/api/expandedresources/nf-expandedresources-getexpandedresourceexclusivecpucount). Both live in Gamemode.dll and say "the app must be in the foreground and have focus before exclusive resources are granted".
- They answer for the caller itself only; there is no parameter for another process. A recorder cannot use them to ask "is the foreground a game". The older Game Mode overview also carries a note that the APIs are deprecated from Windows 10 1809 (found via search snippet, not re-read on the page: https://learn.microsoft.com/ko-kr/previous-versions/windows/desktop/gamemode). Not usable. Skip.
- The `GameModeConfiguration` class on a GameList entry holds per-game CPU masks (https://learn.microsoft.com/en-us/uwp/api/windows.gaming.preview.gamesenumeration.gamemodeconfiguration); same gating as 1a.

## 2. Launcher libraries

General test: "the exe's full path starts with a known game install folder". Find the folders, normalise case and slashes, resolve symlinks and junctions, and compare path prefixes. Build the folder set once at start and on a low-rate timer; reading these files costs nothing next to polling windows.

| Launcher | How to find installs | Notes |
|---|---|---|
| Steam | `HKCU\Software\Valve\Steam` value `SteamPath`; `steamapps\libraryfolders.vdf` lists every library (libraries may no longer exist; the default one must be added even if missing); each library's `steamapps\appmanifest_<id>.acf` has `appid`, `name`, `installdir`; game folder = `<library>\steamapps\common\<installdir>` (https://github.com/erri120/GameFinder/wiki/Steam). Valve's own wiki pages returned 403 to me, so the format is confirmed only via that community wiki and my local read. | Local read: `libraryfolders.vdf` held 7 library entries; each has `path` and an `apps` map of appid to size; this PC had 4 `.acf` in the main library. Text KeyValues format, tab-separated quoted pairs. |
| Epic | `%ProgramData%\Epic\EpicGamesLauncher\Data\Manifests\*.item`, one JSON object each; fallback registry `HKCU\Software\Epic Games\EOS` value `ModSdkMetadataDir`; fields `InstallLocation`, `LaunchExecutable` (relative), `AppName`, `DisplayName`, `bIsIncompleteInstall` (https://github.com/erri120/GameFinder/wiki/Epic-Games-Store). Epic's dev docs page had nothing on this. | Local read: 14 `.item` files; also seen: `MainWindowProcessName`, `ProcessNames`, `BackgroundProcessNames`, `IgnoredProcessNames`, `AppCategories`, `bIsApplication`. `AppCategories` mixed `games`, `addons`, `public/games`, `hidden`: filter on `games` or on `bIsApplication`, else add-ons and tools match. `ProcessNames` and `MainWindowProcessName` are an extra exact-name hint. |
| GOG Galaxy | `HKLM\SOFTWARE\GOG.com\Games\<gameID>` (use the 32-bit registry view, not a literal `WOW6432Node` string); community-reported values `gameID`, `path`, `exe`, `exeFile`, `launchCommand` (https://github.com/erri120/GameFinder/wiki/GOG-Galaxy; value names from a forum post found by search, unofficial). | Not installed on the test PC, so unverified here. GOG does not publish this layout; keep as best-effort. |
| EA app | Per-game `__Installer\installerdata.xml` points to a registry key whose `Install Dir` gives the path; the `IS` file under `%ProgramData%\EA Desktop` is AES-encrypted with a key derived from the machine's hardware, includes uninstalled and DLC entries (https://github.com/erri120/GameFinder/wiki/EA-Desktop). | Do not decrypt it; reverse-engineered and fragile. On the test PC `HKLM\SOFTWARE\WOW6432Node\Electronic Arts` had a few entries (EA Core, EA Desktop, one older game): usable only for the old per-game keys. For EA app games, rely on 1b and the generic folder rules in 2.1. |
| Ubisoft Connect | `HKLM\SOFTWARE\WOW6432Node\Ubisoft\Launcher\Installs\<id>` with value `InstallDir` (observed locally: 3 keys, values `InstallDir`, `Language`). No primary doc found. | Observed, not documented. |
| Battle.net | `%ProgramData%\Battle.net` held only `Agent`, `Setup` here. Per-game install paths: not found in any doc I could reach (Battle.net keeps them in a product database). | Use 1b plus generic rules. |
| Riot | `%ProgramData%\Riot Games\RiotClientInstalls.json`, keys `associated_client`, `patchlines`, `rc_default`, `rc_live` (observed; same shape parsed by a community crate: https://docs.rs/crate/game-scanner/1.1.1/source/src/riotgames/yaml.rs). `associated_client` maps a game install folder to the client exe, so its keys are game install folders. Per-game metadata sits in `%ProgramData%\Riot Games\Metadata\*\*.product_settings.yaml` (name from the crate source; not read here). | `rc_default`/`rc_live` are the Riot Client exe, a launcher, not a game. The crate also exposes game folders via `associated_client` keys. Riot's FAQ says all Riot games launch through the Riot Client from 2026 (https://support-valorant.riotgames.com/hc/en-us/articles/4406274296339-Riot-Client-FAQ). |
| Xbox / Microsoft Store | PC Game Pass and Store games install to `<drive>\XboxGames\<Title>\Content`, with a `.GamingRoot` file at each drive root marking the drive's games folder (observed: `.GamingRoot` on 3 drives, 3 `XboxGames` title folders, each holding `pgs` and `wgs` here; no `Content\MicrosoftGame.config` in that sample). Game identity is `MicrosoftGame.config`, whose `ExecutableList/Executable@Name` is the exe path relative to the game root (https://learn.microsoft.com/en-us/gaming/gdk/docs/reference/system/microsoftgameconfig/elements/microsoftgameconfig-element-executable). The Learn page on the XboxGames folder returned 404; the `XboxGames`/`.GamingRoot` layout is from my read of this PC, not a Microsoft page. | `QUNS_APP` (value 7) also marks a running Store app, but it is not game-specific. GameList's `FindAllAsync(packageFamilyName)` can query by package. |
| itch.io | The itch app's install location is user-configurable; the docs say the default and extra locations are on the Preferences page (https://itch.io/docs/app/faq). Games can ship an `.itch.toml` manifest with launch actions (https://itch.io/docs/itch/integrating/manifest.html). Local database (`butler.db`) is only mentioned in a user issue. | Not installed here. Not worth parsing a database; use the generic rules. |
| Prism / CurseForge (Minecraft) | Prism: each folder under its instances directory with an `instance.cfg` is an instance (third-party mirror docs, not the official wiki: https://www.mintlify.com/PrismLauncher/PrismLauncher/development/architecture/instance-management). The game runs as `javaw.exe` (or `java.exe`) from a runtime folder, with the instance's `.minecraft` as its working directory. | A `javaw.exe` is not a game by name or by folder: the same exe runs Minecraft, servers, and tools. Needs a second signal: a window titled and sized like a game, or the launcher being the parent. The parent process can be read from a process snapshot (`TH32CS_SNAPPROCESS`, not a memory read). On the test PC Prism's own window had `WS_POPUP` set together with a caption, so style flags alone do not classify even a launcher. |

### 2.1 Is "the exe lives under a game's install folder" reliable?

- As a positive signal it is the best offline test we have: Steam, Epic and Xbox publish exact roots, and 1b adds the games Windows already saw. Test PC: 131 of 177 `GameConfigStore` matches were under a Steam common folder.
- False positives that sit inside install folders, which must be rejected:
  - The launcher's own tree. Steam's embedded browser `steamwebhelper.exe` lives in the Steam folder; it runs with a caption, `WS_POPUP`, `WS_THICKFRAME` and maximize all set (see 4), and its version info reads "Valve Corporation / Steam Client WebHelper". Rule: never classify anything under a launcher's own root (`Steam\bin`, `steamwebhelper`, `EpicGamesLauncher`, `Riot Client`, `Battle.net`) as a game, only under `steamapps\common`, Epic `InstallLocation`, etc.
  - Steam's `steamapps\common\Steamworks Shared` (present here) and per-game redistributables (`_CommonRedist`, `DirectX`, `vcredist`), crash reporters, `UnityCrashHandler*.exe`, EAC/BattlEye service exes, `*Setup*`/`*Launcher*`/`*Config*`.
  - Game folders that are a tool: Wallpaper Engine, Blender, OBS and similar apps are installed through Steam; for these, Steam `appmanifest` alone does not say "game". Use Epic's `AppCategories` for Epic; Steam has no per-app genre in the `.acf` I read.
- Cheap exclusion rules, in order: exe name matches a helper list; exe version-info `FileDescription` contains crash, update, setup, redist, helper, service; the process has no visible top-level window; the process is the Steam/Epic client itself.
- Version info is read from the file on disk (3).

## 3. Process facts without reading the process

| Call | What it does | Memory-safe? |
|---|---|---|
| `QueryFullProcessImageNameW` | Full exe path of a process. Needs a handle with `PROCESS_QUERY_INFORMATION` or `PROCESS_QUERY_LIMITED_INFORMATION` (https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-queryfullprocessimagenamew). | Yes. Asks the kernel, no read of the target. Limited access works for most user processes; elevated or protected processes (anti-cheat protected games) can fail to open, then fall back to the window's process id only. |
| Version-info resources (`GetFileVersionInfo` on the exe path from above) | CompanyName, ProductName, FileDescription, OriginalFilename read from the file on disk. | Yes. Reads our own handle to a file, not the process. Local read: `steamwebhelper` reported "Valve Corporation" / "Steam Client WebHelper". Publisher names are a hint only (a studio name is not "game"; many indie exes have empty version info). I did not find a Microsoft statement about this, so it is plain file I/O. |
| `GetGuiResources` | Count of GDI or USER objects for a process; needs `PROCESS_QUERY_LIMITED_INFORMATION`; handle must be in the current session (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getguiresources). | Yes (query rights only). But the count says nothing about "game": a game window with few GDI objects looks like a console tool, a browser has thousands. Zero means no GUI. Not a classifier. Skip. |
| `EnumProcessModules` | Module list of another process. The page says it is "primarily designed for use by debuggers" and "may fail or return incorrect information" if "the module list in the target process is corrupted or not yet initialized" (https://learn.microsoft.com/en-us/windows/win32/api/psapi/nf-psapi-enumprocessmodules). | NO. It works by reading the target's loader data (PEB) out of its memory; the page's own failure text refers to the target's module list. The rights needed (`PROCESS_VM_READ`) are not on the fetched page; I am stating that from general knowledge. |
| `CreateToolhelp32Snapshot` with `TH32CS_SNAPMODULE` | Same, as a snapshot. The page says module and heap snapshots of another process "can fail or return incorrect information" if "the loader data table in the target process is corrupted or not initialized" (https://learn.microsoft.com/en-us/windows/win32/api/tlhelp32/nf-tlhelp32-createtoolhelp32snapshot). | NO, for the same reason (it reads the loader data table in the target). `TH32CS_SNAPPROCESS` (process list with parent id, exe name, thread count) and `TH32CS_SNAPTHREAD` do NOT read the target's memory; they come from the kernel's process table. |

Why this matters: Naddle's rule (see AGENTS.md and `scripts/check-anticheat.ps1`) bans `ReadProcessMemory`, `NtReadVirtualMemory`, injection and hooks, and the spirit is never to touch another process's memory at all. Anti-cheat treats a handle with `PROCESS_VM_READ` on a protected game as a threat, whatever we do with it. So: never ask for module lists of a running game. Detecting "this process loaded d3d11/d3d12/vulkan-1/dxgi.dll" would be a strong game signal, but it is not available without crossing that line. Keep it out of the design. Use only the "Yes" rows above plus `TH32CS_SNAPPROCESS`. (Per-process GPU use, below, is how to get graphics evidence instead, from the kernel's own counters.)

### 3.1 Per-process GPU counters (PDH)

- Task Manager's GPU data "requires a GPU driver that supports WDDM version 2.0 or above"; per-process use is the busiest engine, not an average (https://devblogs.microsoft.com/directx/gpus-in-the-task-manager/). The counter set names `GPU Engine` and `GPU Process Memory` are not used on that page.
- Instance naming (`pid_<n>_luid_..._phys_0_eng_<n>_engtype_3D`) is not defined in any Microsoft doc I found; community examples show it, and a Microsoft Q&A thread suggests expanding wildcards and filtering by pid (https://learn.microsoft.com/en-us/answers/questions/5641645/how-to-get-the-special-process-gpu-usage-with-the; that answer is marked as partly machine-written). Enumerate at runtime, never hard-code instance names.
- Test PC: `\GPU Engine(*engtype_3D)\Utilization Percentage` existed; one 2-sample read at 1 s took about 2.1 s total and returned 319 instances across 51 processes; only 3 instances were above 0.5 percent. Rate counters need two samples, so there is no instant answer: one interval of delay.
- It tells you "this pid is using the 3D engine heavily right now". It does NOT separate a game from Discord, a browser, a video player or a compositor-heavy app: all draw on the 3D engine. Many hardware-accelerated apps show some 3D use (Electron apps, Chromium). A game is typically near-sustained, high, and from the foreground process, but that is a heuristic I have not measured here with a game running.
- Cost: wildcard expansion over hundreds of instances; polling every few seconds is fine, every frame is not. Only open it when a candidate already exists.
- Verdict: a good tie-breaker among already-plausible candidates (the foreground window's process has high 3D use for several seconds). Poor as a primary signal.

## 4. Window facts

- Styles from `GetWindowLong(GWL_STYLE / GWL_EXSTYLE)` (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getwindowlongptra), values from https://learn.microsoft.com/en-us/windows/win32/winmsg/window-styles: `WS_CAPTION` = 0x00C00000 (title bar plus border), `WS_POPUP` = 0x80000000, `WS_THICKFRAME` = 0x00040000, `WS_MAXIMIZE` = 0x01000000. Reading another process's window style is a user32 call, not a memory read.
- A borderless-windowed game normally has no `WS_CAPTION` (no title bar) and often `WS_POPUP`, and its rectangle equals the whole monitor. A maximized normal app keeps `WS_CAPTION` and `WS_MAXIMIZE`, and its rectangle fits the work area (monitor minus taskbar), not the full monitor. That distinction needs `MONITORINFO.rcMonitor` against `rcWork` via `MonitorFromWindow` and `GetMonitorInfo` (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getmonitorinfoa; the page I fetched does not describe rcMonitor/rcWork, so that part is from general knowledge).
- Test PC, visible top-level windows (14 processes) with cloaked, tool and tiny windows excluded:
  - Maximized apps (browser, Electron chat clients, Discord): `caption` yes, `thickframe` yes, `maximize` yes, covers monitor NO (fits the work area).
  - Steam's `steamwebhelper`: caption, `WS_POPUP`, thickframe, maximize, covers NO.
  - Prism Launcher: caption plus `WS_POPUP` (so `WS_POPUP` alone says nothing).
  - A couple of apps with no `WS_CAPTION` at all (custom-drawn title bars: a desktop chat client, a VPN app) but not covering the monitor.
  - No window in the sample covered a full monitor, so the "covers the monitor" case is not shown by data here; I did not start a game.
- Therefore the useful test for borderless is: no `WS_CAPTION` AND rect covers `rcMonitor` (not `rcWork`) AND not a shell window. This still matches: fullscreen video players, fullscreen browser (F11), a fullscreen Electron app, a slideshow, a screen-saver-like utility. Separate those by process identity (1, 2) and by GPU use (3.1), not by geometry.
- DWM: `DWMWA_CLOAKED` tells you a window exists but is hidden (UWP suspended windows, other virtual desktops); exclude cloaked windows. `DWMWA_EXTENDED_FRAME_BOUNDS` gives the real visible rectangle without the invisible resize shadow, so use it instead of `GetWindowRect` for size comparisons (https://learn.microsoft.com/en-us/windows/win32/api/dwmapi/ne-dwmapi-dwmwindowattribute). No DWM attribute says "fullscreen" or "game"; I checked the list. The DirectX team says borderless-windowed games can get the "independent flip" fast path (https://devblogs.microsoft.com/directx/dxgi-flip-model/, via search snippet), but there is no API a third party can query to see which window is in it.
- Windowed game that does not fill its monitor: geometry cannot say it. Fall back to process identity (1b, 2, Epic `ProcessNames`), then to sustained 3D engine use on the foreground process (3.1). Decide per process, not per rectangle: choose the monitor from `MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)` for the window's centre, and capture/overlay that window's monitor or the window rectangle (with `DWMWA_EXTENDED_FRAME_BOUNDS`). This is also how to stop picking a music app or chat window on another monitor: take only the foreground window, require a positive game signal for its process, and use that process's own monitor.

## 5. Usable for Naddle (ranked)

Order is by how much to trust the signal alone. Combine: a process is a game when it has an identity signal (rows 1-3), is not on the helper rejection list, and has a visible top-level window.

| # | Signal | Reliability | Cost | False positives / limits |
|---|---|---|---|---|
| 1 | Exe path under an install root from Steam (`libraryfolders.vdf` + `.acf` `installdir`), Epic (`.item` `InstallLocation`, filtered by `AppCategories` / `bIsApplication`), Xbox (`XboxGames`/`.GamingRoot`), Riot (`associated_client` keys), Ubisoft/GOG (registry) | High for those launchers | File reads at start plus a timer; `QueryFullProcessImageNameW` per candidate | Helpers and redistributables in the same folder; tools bought on Steam; launcher's own tree; stale libraries; EA and Battle.net not covered |
| 2 | `GameConfigStore\Children` `MatchedExeFullPath` set | High recall for anything the PC has run (177 matched on the test PC) | One registry enumeration | Undocumented; includes some non-game exes; meanings of `Type`/`Flags` unknown; Windows can change it |
| 3 | `GameList` `ConfirmedBySystem` / `ConfirmedByUser` | Medium to high where it works | One async call, cacheable | Documented as provisioning-gated yet worked here; may break; `Candidate` is far too broad |
| 4 | Window shape: visible, no `WS_CAPTION`, rect covers `rcMonitor`, uncloaked, foreground | Medium alone; gates which window to record | Trivial (user32) | Fullscreen video, F11 browser, fullscreen Electron; does not catch windowed games |
| 5 | Per-process 3D engine use via PDH `GPU Engine` for the foreground pid | Medium as a tie-breaker | Moderate; two samples, wildcard expansion; only when needed | Discord, browsers, video use the 3D engine too; WDDM 2.0 needed; instance naming undocumented |
| 6 | Exe version info (CompanyName/FileDescription) | Low; useful mainly to reject helpers and launchers | One file read per exe | Many games have empty or odd resources |
| 7 | Parent process from `TH32CS_SNAPPROCESS` (child of Steam, Epic, Riot, Prism) | Low to medium | One snapshot | Launchers can be gone by then; `javaw.exe` needs it; Steam children include non-games |
| 8 | `SHQueryUserNotificationState` 2 or 3 | Low as a game test (machine-wide, no window) | One call | Fullscreen video, presentations; unknown whether borderless triggers it |
| - | `GetGuiResources`, `HasExpandedResources`/Game Mode APIs | Not usable | - | Wrong question / caller-only / deprecated |
| - | `EnumProcessModules`, `TH32CS_SNAPMODULE` | Banned: they read the target's memory (PEB loader data) | - | Never use on a running game |

Suggested decision: foreground window -> process path -> (rows 1, 2, 3) -> helper rejection (row 6 plus name list) -> if no identity signal, accept only with row 5 sustained high and row 4 shape, and show the user what was picked so they can mark or reject it.

Open questions (need a real game running, which I did not start): does a borderless game raise `QUNS_BUSY`; what do `GameConfigStore` `Type` values mean; what 3D-engine percentage separates a game from a browser on a mid PC.
