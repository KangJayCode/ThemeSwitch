# ThemeSwitch 1.0

C++17 / Win32 notification-area application for Windows 11 AMD64. Left click toggles both Windows and application light/dark preferences. Native context menu includes explicit modes, an opt-in current-user startup entry, Settings and Exit. No services, scheduled tasks, network access, framework or additional runtime installation.

## Build

The toolchain used for the published build is Zig 0.14.1 for Windows x86_64, which provides Clang, MinGW headers/libraries and a resource compiler. No Visual Studio or installed Windows SDK is needed.

Official archive metadata: https://ziglang.org/download/index.json

Archive: `zig-x86_64-windows-0.14.1.zip`, 82,229,343 bytes, SHA-256:

```
554f5378228923ffd558eac35e21af020c73789d87afeabf4bfd16f2e6feed2c
```

```
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Zig C:\tools\zig\zig.exe
```

`build.ps1` keeps compiler temp/cache files under `build/` for that process and restores its environment. The app is a Windows GUI PE with AMD64 machine type, DEP, ASLR and high-entropy ASLR. Icons and the `asInvoker` / PerMonitorV2 manifest are embedded. The executable imports only Windows-provided DLLs. The `assets/` directory is not needed at runtime.

Run the executable from an ordinary user directory, such as an extracted release ZIP. Some sandbox-managed workspaces apply a Low mandatory integrity label to inherited files; Windows may then start the executable at Low integrity, preventing shell tray communication and normal HKCU theme writes. Copy or extract the program into a normal directory instead of running it directly from such a workspace. Normal use does not require changing ACLs or security settings.

## Implementation

- `src/main.cpp`: hidden top-level owner window, Win32 tray icon, asynchronous theme writes/broadcast, menu, singleton mutex, optional startup entry.
- `src/app.rc`, `src/app.manifest`, `src/resource.h`: version information, icon resources, manifest.
- `tools/make_icons.py`: generates the transparent multi-resolution tray symbols and Explorer app icon using Pillow; build-time only.
- Theme preferences: `HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize`, `SystemUsesLightTheme` and `AppsUseLightTheme`, DWORD 0/1. Original application value is rolled back if the second write fails.
- A persistent UI thread arms one-shot `RegNotifyChangeKeyValue` notifications and uses `MsgWaitForMultipleObjectsEx`. No steady polling timer.
- A worker exists only while applying preferences and broadcasting `WM_SETTINGCHANGE` / `ImmersiveColorSet`. The UI remains responsive. Some applications have their own theme preference and will not follow this broadcast.
- `TaskbarCreated` and DPI/display notifications refresh the icon. Refresh tries `NIM_MODIFY` before `NIM_ADD` so repeated shell notifications remain idempotent. Successful registration sets V4 semantics.
- Solar/lunar symbols represent the current system mode; tooltip includes the separate application mode, including mixed mode. High-contrast icon colors follow the system text contrast. Icons span 16, 20, 24, 32, 40, 48, 64, 128 and 256 pixels.
- Optional native dark menu styling is loaded dynamically from system `uxtheme.dll` exports; the native menu remains available if those exports are absent.
- No startup modification at first run. The user can opt into a quoted executable path in `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\ThemeSwitch`.

## Verification

`tools/inspect_pe.py` inspects architecture, GUI subsystem, mitigations, imports and icon sizes.

`tools/verify_windows.py` tests the actual running tray process: registration, singleton, explicit modes, registry watcher without broadcast, mixed mode, V4 selection de-duplication, keyboard selection, repeated shell-recreation message handling, 80 registry changes and GDI/USER/handle counts, idle CPU and default startup state. It restores the captured theme values in `finally`. Set `THEMESWITCH_EXE` to the executable under test, for example an extracted release copy. The test switches the current desktop theme, so review the script before running it.

The included JSON reports were captured on Windows 11 26H2 build 26300.10248. The callback/registry integration checks passed; 80 external changes retained exactly 135 handles, 13 GDI objects and 6 USER objects. Sample idle working set was 10,690,560 bytes, private commit was 1,695,744 bytes, and idle CPU was 0.0% of one core. Actual left-click switching, both taskbar icon appearances, right-click menu opening and the optional startup toggle were also checked interactively. These reports describe the development machine's tested build and configuration; they are not a guarantee for every Windows release or third-party application. See the packaged JSON reports for the exact checks and their limits.
