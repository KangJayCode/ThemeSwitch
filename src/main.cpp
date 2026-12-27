// ThemeSwitch 1.0 - C++17 / Win32. No framework, service, polling or admin rights.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <strsafe.h>
#include <cstring>
#include "resource.h"

namespace {
constexpr wchar_t kAppName[] = L"深浅切换";
constexpr wchar_t kWindowClass[] = L"ThemeSwitch.Tray.Window.v1";
constexpr wchar_t kMutexName[] = L"Local\\ThemeSwitch.Tray.Singleton.v1";
constexpr wchar_t kThemeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunName[] = L"ThemeSwitch";
constexpr UINT kTrayCallback = WM_APP + 1;
constexpr UINT kWorkDone = WM_APP + 2;
constexpr UINT kCommandMessage = WM_APP + 3;
constexpr UINT kProbeMessage = WM_APP + 4;
constexpr UINT kTrayId = 1;
constexpr UINT_PTR kRetryTray = 1;
constexpr UINT_PTR kRetryWatch = 2;
constexpr UINT kToggle = 1001;
constexpr UINT kLight = 1002;
constexpr UINT kDark = 1003;
constexpr UINT kStartup = 1004;
constexpr UINT kSettings = 1005;
constexpr UINT kAbout = 1006;
constexpr UINT kExit = 1007;

struct ThemeState {
    bool systemKnown = false;
    bool appsKnown = false;
    bool systemLight = false;
    bool appsLight = false;
};
struct SavedValue {
    bool exists = false;
    DWORD type = REG_DWORD;
    DWORD size = sizeof(DWORD);
    BYTE data[sizeof(DWORD)] = {};
};
struct WorkContext {
    HWND window = nullptr;
    bool light = false;
    DWORD error = ERROR_SUCCESS;
    DWORD rollbackError = ERROR_SUCCESS;
    bool broadcastDelivered = true;
};

HINSTANCE g_instance = nullptr;
HWND g_window = nullptr;
HANDLE g_mutex = nullptr;
HANDLE g_watchEvent = nullptr;
HKEY g_watchKey = nullptr;
HANDLE g_worker = nullptr;
WorkContext g_work;
ThemeState g_theme;
HICON g_trayIcon = nullptr;
bool g_trayAdded = false;
bool g_busy = false;
bool g_quitWhenDone = false;
bool g_menuOpen = false;
UINT g_taskbarCreated = 0;
UINT g_trayAttempts = 0;
UINT g_watchAttempts = 0;
ULONGLONG g_lastMouseActivation = 0;
DWORD g_iconLoadError = 0;
DWORD g_trayError = 0;
using SetPreferredAppModeFn = int (WINAPI*)(int);
using FlushMenuThemesFn = void (WINAPI*)();
HMODULE g_uxTheme = nullptr;
SetPreferredAppModeFn g_setPreferredAppMode = nullptr;
FlushMenuThemesFn g_flushMenuThemes = nullptr;

bool ReadBool(HKEY key, const wchar_t* name, bool& value) {
    DWORD data = 0;
    DWORD size = sizeof(data);
    DWORD type = 0;
    const LSTATUS status = RegQueryValueExW(key, name, nullptr, &type,
        reinterpret_cast<BYTE*>(&data), &size);
    if (status != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(data) || data > 1) return false;
    value = data != 0;
    return true;
}
ThemeState ReadTheme() {
    ThemeState result;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kThemeKey, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        result.systemKnown = ReadBool(key, L"SystemUsesLightTheme", result.systemLight);
        result.appsKnown = ReadBool(key, L"AppsUseLightTheme", result.appsLight);
        RegCloseKey(key);
    }
    return result;
}
bool IsHighContrast() {
    HIGHCONTRASTW contrast = {};
    contrast.cbSize = sizeof(contrast);
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)
        && (contrast.dwFlags & HCF_HIGHCONTRASTON);
}
bool UseBrightIcon() {
    if (IsHighContrast()) {
        const COLORREF color = GetSysColor(COLOR_WINDOWTEXT);
        return (299u * GetRValue(color) + 587u * GetGValue(color) + 114u * GetBValue(color)) >= 128000u;
    }
    return !g_theme.systemKnown || !g_theme.systemLight;
}
void InitMenuTheme() {
    // Optional Windows 10/11 shell-menu styling; failure keeps the normal native menu.
    // Only load the system copy. No dependency on these optional exports for functionality.
    g_uxTheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (g_uxTheme) {
        const FARPROC preferred = GetProcAddress(g_uxTheme, MAKEINTRESOURCEA(135));
        const FARPROC flush = GetProcAddress(g_uxTheme, MAKEINTRESOURCEA(136));
        static_assert(sizeof(preferred) == sizeof(g_setPreferredAppMode));
        static_assert(sizeof(flush) == sizeof(g_flushMenuThemes));
        std::memcpy(&g_setPreferredAppMode, &preferred, sizeof(preferred));
        std::memcpy(&g_flushMenuThemes, &flush, sizeof(flush));
        if (g_setPreferredAppMode) g_setPreferredAppMode(1); // AllowDark
    }
}
void RefreshMenuTheme() {
    if (g_setPreferredAppMode) g_setPreferredAppMode(IsHighContrast() ? 0 : 1);
    if (g_flushMenuThemes) g_flushMenuThemes();
}
NOTIFYICONDATAW TrayData() {
    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof(data);
    data.hWnd = g_window;
    data.uID = kTrayId;
    return data;
}
void RemoveTray() {
    if (g_trayAdded) {
        auto data = TrayData();
        Shell_NotifyIconW(NIM_DELETE, &data);
        g_trayAdded = false;
    }
}
void ScheduleTrayRetry() {
    if (g_trayAttempts < 12) {
        ++g_trayAttempts;
        SetTimer(g_window, kRetryTray, g_trayAttempts < 4 ? 1000 : 5000, nullptr);
    }
}
void RefreshTray() {
    g_theme = ReadTheme();
    const bool light = g_theme.systemKnown && g_theme.systemLight;
    const bool bright = UseBrightIcon();
    const int resource = light ? (bright ? IDI_SUN_LIGHT : IDI_SUN_DARK)
                               : (bright ? IDI_MOON_LIGHT : IDI_MOON_DARK);
    const UINT dpi = GetDpiForWindow(g_window);
    int size = GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : 96);
    if (size <= 0) size = 16;
    HICON icon = reinterpret_cast<HICON>(LoadImageW(g_instance, MAKEINTRESOURCEW(resource), IMAGE_ICON, size, size, 0));
    g_iconLoadError = icon ? ERROR_SUCCESS : GetLastError();
    if (!icon) return;
    auto data = TrayData();
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = kTrayCallback;
    data.hIcon = icon;
    const wchar_t* system = g_theme.systemKnown ? (g_theme.systemLight ? L"浅色" : L"深色") : L"未知";
    const wchar_t* apps = g_theme.appsKnown ? (g_theme.appsLight ? L"浅色" : L"深色") : L"未知";
    StringCchPrintfW(data.szTip, ARRAYSIZE(data.szTip), L"深浅切换\n系统：%s · 应用：%s\n%s", system, apps,
        g_busy ? L"正在切换…" : (light ? L"单击切换到深色 · 右键更多选项" : L"单击切换到浅色 · 右键更多选项"));
    // MODIFY first also handles repeated TaskbarCreated / primary-DPI notifications.
    // The shell may still own this ID even when our cached state says otherwise.
    SetLastError(ERROR_SUCCESS);
    BOOL ok = Shell_NotifyIconW(NIM_MODIFY, &data);
    if (!ok) { SetLastError(ERROR_SUCCESS); ok = Shell_NotifyIconW(NIM_ADD, &data); }
    g_trayError = ok ? ERROR_SUCCESS : GetLastError();
    if (ok) {
        g_trayAdded = true;
        data.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &data);
        HICON old = g_trayIcon;
        g_trayIcon = icon;
        if (old) DestroyIcon(old);
        KillTimer(g_window, kRetryTray);
        g_trayAttempts = 0;
    } else {
        DestroyIcon(icon);
        ScheduleTrayRetry();
    }
}
void ShowError(DWORD error, const wchar_t* context, DWORD rollbackError = ERROR_SUCCESS) {
    wchar_t detail[512] = {};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
        error, 0, detail, ARRAYSIZE(detail), nullptr);
    wchar_t message[1024] = {};
    StringCchPrintfW(message, ARRAYSIZE(message), L"%s\n\n%s（错误 %lu）%s", context,
        detail, error, rollbackError ? L"\n恢复原设置时也遇到错误，请到系统设置检查当前模式。" : L"");
    MessageBoxW(g_window, message, kAppName, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}
LSTATUS SaveValue(HKEY key, const wchar_t* name, SavedValue& value) {
    value.size = sizeof(value.data);
    LSTATUS result = RegQueryValueExW(key, name, nullptr, &value.type, value.data, &value.size);
    if (result == ERROR_FILE_NOT_FOUND) {
        value.exists = false;
        return ERROR_SUCCESS;
    }
    if (result == ERROR_SUCCESS) value.exists = true;
    // Refuse oversized/unexpected original values rather than losing their contents on rollback.
    if (result == ERROR_SUCCESS && (value.type != REG_DWORD || value.size != sizeof(DWORD))) return ERROR_INVALID_DATA;
    return result;
}
LSTATUS RestoreValue(HKEY key, const wchar_t* name, const SavedValue& value) {
    if (value.exists) return RegSetValueExW(key, name, 0, value.type, value.data, value.size);
    const LSTATUS status = RegDeleteValueW(key, name);
    return status == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : status;
}
DWORD ApplyTheme(bool light, DWORD& rollbackError) {
    HKEY key = nullptr;
    LSTATUS result = RegCreateKeyExW(HKEY_CURRENT_USER, kThemeKey, 0, nullptr, 0,
        KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &key, nullptr);
    if (result != ERROR_SUCCESS) return result;
    SavedValue apps;
    SavedValue system;
    result = SaveValue(key, L"AppsUseLightTheme", apps);
    if (result == ERROR_SUCCESS) result = SaveValue(key, L"SystemUsesLightTheme", system);
    if (result == ERROR_SUCCESS) {
        const DWORD data = light ? 1 : 0;
        result = RegSetValueExW(key, L"AppsUseLightTheme", 0, REG_DWORD,
            reinterpret_cast<const BYTE*>(&data), sizeof(data));
        if (result == ERROR_SUCCESS) {
            result = RegSetValueExW(key, L"SystemUsesLightTheme", 0, REG_DWORD,
                reinterpret_cast<const BYTE*>(&data), sizeof(data));
            if (result != ERROR_SUCCESS) rollbackError = RestoreValue(key, L"AppsUseLightTheme", apps);
        }
    }
    RegCloseKey(key);
    return result;
}
bool BroadcastTheme() {
    DWORD_PTR ignored = 0;
    return SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
        reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
        SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 150, &ignored) != 0;
}
DWORD WINAPI ThemeWorker(void*) {
    g_work.error = ApplyTheme(g_work.light, g_work.rollbackError);
    if (g_work.error == ERROR_SUCCESS || g_work.rollbackError != ERROR_SUCCESS) {
        g_work.broadcastDelivered = BroadcastTheme();
    }
    PostMessageW(g_work.window, kWorkDone, 0, 0);
    return 0;
}
void StartApply(bool light) {
    if (g_busy || g_quitWhenDone) return;
    g_busy = true;
    g_work = {};
    g_work.window = g_window;
    g_work.light = light;
    g_worker = CreateThread(nullptr, 0, ThemeWorker, nullptr, 0, nullptr);
    if (!g_worker) {
        const DWORD error = GetLastError();
        g_busy = false;
        ShowError(error, L"无法开始切换。");
    }
    RefreshTray();
}
void ToggleTheme() {
    const auto theme = ReadTheme();
    // For a mixed/custom theme the system/taskbar mode determines the next mode.
    StartApply(!(theme.systemKnown && theme.systemLight));
}

void StopWatch() {
    if (g_watchKey) {
        RegCloseKey(g_watchKey);
        g_watchKey = nullptr;
    }
    if (g_watchEvent) ResetEvent(g_watchEvent);
}
bool ArmWatch() {
    if (!g_watchKey) {
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kThemeKey, 0, KEY_QUERY_VALUE | KEY_NOTIFY,
            &g_watchKey) != ERROR_SUCCESS) return false;
    }
    ResetEvent(g_watchEvent);
    const LSTATUS status = RegNotifyChangeKeyValue(g_watchKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET,
        g_watchEvent, TRUE);
    if (status != ERROR_SUCCESS) {
        StopWatch();
        return false;
    }
    g_watchAttempts = 0;
    KillTimer(g_window, kRetryWatch);
    return true;
}
void RetryWatch() {
    if (g_watchAttempts < 6) {
        ++g_watchAttempts;
        SetTimer(g_window, kRetryWatch, 5000, nullptr);
    }
}
void WatchChanged() {
    // Notifications are one-shot. Rearm before reading, so no change is lost in the gap.
    if (!ArmWatch()) RetryWatch();
    RefreshTray();
    RefreshMenuTheme();
}
bool GetExePath(wchar_t* path, DWORD capacity) {
    const DWORD length = GetModuleFileNameW(nullptr, path, capacity);
    return length > 0 && length < capacity;
}
bool StartupMatches() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    wchar_t actual[32768] = {};
    DWORD size = sizeof(actual);
    DWORD type = 0;
    const LSTATUS result = RegQueryValueExW(key, kRunName, nullptr, &type,
        reinterpret_cast<BYTE*>(actual), &size);
    RegCloseKey(key);
    if (result != ERROR_SUCCESS || type != REG_SZ || size < sizeof(wchar_t) || size >= sizeof(actual)) return false;
    actual[ARRAYSIZE(actual) - 1] = 0;
    wchar_t path[32768] = {};
    wchar_t expected[32768] = {};
    return GetExePath(path, ARRAYSIZE(path))
        && SUCCEEDED(StringCchPrintfW(expected, ARRAYSIZE(expected), L"\"%s\"", path))
        && lstrcmpiW(actual, expected) == 0;
}
void ToggleStartup() {
    HKEY key = nullptr;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0,
        KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &key, nullptr);
    if (status == ERROR_SUCCESS) {
        if (StartupMatches()) {
            status = RegDeleteValueW(key, kRunName);
        } else {
            wchar_t path[32768] = {};
            wchar_t command[32768] = {};
            if (!GetExePath(path, ARRAYSIZE(path))) status = ERROR_INSUFFICIENT_BUFFER;
            else if (FAILED(StringCchPrintfW(command, ARRAYSIZE(command), L"\"%s\"", path))) status = ERROR_INSUFFICIENT_BUFFER;
            else status = RegSetValueExW(key, kRunName, 0, REG_SZ,
                reinterpret_cast<const BYTE*>(command), (lstrlenW(command) + 1) * sizeof(wchar_t));
        }
        RegCloseKey(key);
    }
    if (status != ERROR_SUCCESS) ShowError(status, L"无法更改开机启动选项。");
}
void ExecuteCommand(UINT command) {
    switch (command) {
    case kToggle: ToggleTheme(); break;
    case kLight: StartApply(true); break;
    case kDark: StartApply(false); break;
    case kStartup: ToggleStartup(); break;
    case kSettings: {
        const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(g_window, L"open", L"ms-settings:colors", nullptr, nullptr, SW_SHOWNORMAL));
        if (result <= 32) ShowError(ERROR_OPEN_FAILED, L"无法打开 Windows 颜色设置。");
        break;
    }
    case kAbout:
        MessageBoxW(g_window,
            L"深浅切换  1.0\n\n单击托盘图标：切换系统与应用的深浅色。\n太阳表示当前浅色，月亮表示当前深色。\n外部更改主题时，图标也会自动跟随。\n\nC++ / Win32 · 无需管理员权限\n开机启动默认关闭，可在右键菜单选择。\n\n部分自行固定主题的应用需要在应用内设置。",
            kAppName, MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        break;
    case kExit:
        if (g_busy) g_quitWhenDone = true;
        else DestroyWindow(g_window);
        break;
    default: break;
    }
}
void ShowMenu(POINT point) {
    if (g_menuOpen || g_quitWhenDone) return;
    g_menuOpen = true;
    g_theme = ReadTheme();
    RefreshMenuTheme();
    HMENU menu = CreatePopupMenu();
    if (!menu) { g_menuOpen = false; return; }
    const bool bothLight = g_theme.systemKnown && g_theme.appsKnown && g_theme.systemLight && g_theme.appsLight;
    const bool bothDark = g_theme.systemKnown && g_theme.appsKnown && !g_theme.systemLight && !g_theme.appsLight;
    const UINT disabled = g_busy ? MF_GRAYED : MF_ENABLED;
    AppendMenuW(menu, MF_STRING | disabled, kToggle, L"切换深浅色(&T)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | disabled | (bothLight ? MF_CHECKED : 0), kLight, L"浅色(&L)");
    AppendMenuW(menu, MF_STRING | disabled | (bothDark ? MF_CHECKED : 0), kDark, L"深色(&D)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (StartupMatches() ? MF_CHECKED : 0), kStartup, L"开机启动(&S)");
    AppendMenuW(menu, MF_STRING, kSettings, L"Windows 颜色设置(&C)");
    AppendMenuW(menu, MF_STRING, kAbout, L"关于(&A)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kExit, L"退出(&X)");
    SetMenuDefaultItem(menu, kToggle, FALSE);
    if (point.x == -1 && point.y == -1) {
        NOTIFYICONIDENTIFIER id = {};
        id.cbSize = sizeof(id); id.hWnd = g_window; id.uID = kTrayId;
        RECT rect = {};
        if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &rect))) {
            point.x = (rect.left + rect.right) / 2;
            point.y = rect.top;
        } else GetCursorPos(&point);
    }
    SetForegroundWindow(g_window);
    const UINT command = TrackPopupMenuEx(menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_WORKAREA,
        point.x, point.y, g_window, nullptr);
    PostMessageW(g_window, WM_NULL, 0, 0);
    DestroyMenu(menu);
    g_menuOpen = false;
    if (command) ExecuteCommand(command);
    if (IsWindow(g_window)) {
        auto data = TrayData();
        Shell_NotifyIconW(NIM_SETFOCUS, &data);
    }
}
LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (g_taskbarCreated && message == g_taskbarCreated) {
        g_trayAdded = false;
        g_trayAttempts = 0;
        RefreshTray();
        return 0;
    }
    switch (message) {
    case kTrayCallback:
        if (HIWORD(lParam) != kTrayId) return 0;
        switch (LOWORD(lParam)) {
        case NIN_SELECT: {
            const ULONGLONG now = GetTickCount64();
            if (g_lastMouseActivation == 0 || now - g_lastMouseActivation > GetDoubleClickTime()) {
                g_lastMouseActivation = now;
                ToggleTheme();
            }
            break;
        }
        case NIN_KEYSELECT: ToggleTheme(); break;
        case WM_CONTEXTMENU: ShowMenu({GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)}); break;
        default: break;
        }
        return 0;
    case kCommandMessage:
        if (wParam != kToggle && wParam != kLight && wParam != kDark && wParam != kExit) return ERROR_INVALID_PARAMETER;
        if (wParam != kExit && (g_busy || g_quitWhenDone)) return ERROR_BUSY;
        ExecuteCommand(static_cast<UINT>(wParam));
        return ERROR_SUCCESS;
    case kProbeMessage:
        if (wParam == 1) return g_iconLoadError;
        if (wParam == 2) return g_trayError;
        if (wParam == 3) return sizeof(NOTIFYICONDATAW);
        if (wParam == 4) return g_trayAttempts;
        // Read-only diagnostic bits: known system/apps, light system/apps, busy, tray present.
        return (g_theme.systemKnown ? 1 : 0) | (g_theme.appsKnown ? 2 : 0)
            | (g_theme.systemLight ? 4 : 0) | (g_theme.appsLight ? 8 : 0)
            | (g_busy ? 16 : 0) | (g_trayAdded ? 32 : 0);
    case kWorkDone: {
        if (g_worker) {
            // Posted after all worker accesses to context. Wait only for its final return.
            WaitForSingleObject(g_worker, INFINITE);
            CloseHandle(g_worker);
            g_worker = nullptr;
        }
        g_busy = false;
        RefreshTray();
        RefreshMenuTheme();
        if (g_work.error != ERROR_SUCCESS) ShowError(g_work.error, L"无法完整切换主题。", g_work.rollbackError);
        if (g_quitWhenDone) DestroyWindow(window);
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        RefreshTray();
        RefreshMenuTheme();
        if (!g_watchKey && !ArmWatch()) RetryWatch();
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        RefreshTray();
        return 0;
    case WM_TIMER:
        KillTimer(window, wParam);
        if (wParam == kRetryTray) RefreshTray();
        if (wParam == kRetryWatch) {
            if (!ArmWatch()) RetryWatch();
            else { RefreshTray(); RefreshMenuTheme(); }
        }
        return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION:
        if (wParam) RemoveTray();
        return 0;
    case WM_CLOSE: ExecuteCommand(kExit); return 0;
    case WM_DESTROY:
        RemoveTray();
        PostQuitMessage(0);
        return 0;
    default: return DefWindowProcW(window, message, wParam, lParam);
    }
}
int RunOneShot(const wchar_t* argument) {
    if (lstrcmpiW(argument, L"--status") == 0) {
        const auto theme = ReadTheme();
        return (!theme.systemKnown || !theme.appsKnown) ? 4 : ((theme.systemLight ? 1 : 0) | (theme.appsLight ? 2 : 0));
    }
    UINT command = 0;
    if (lstrcmpiW(argument, L"--light") == 0) command = kLight;
    else if (lstrcmpiW(argument, L"--dark") == 0) command = kDark;
    else if (lstrcmpiW(argument, L"--toggle") == 0) command = kToggle;
    else if (lstrcmpiW(argument, L"--exit") == 0) command = kExit;
    else return -1;
    HWND existing = FindWindowW(kWindowClass, nullptr);
    if (existing) {
        DWORD_PTR accepted = ERROR_GEN_FAILURE;
        if (!SendMessageTimeoutW(existing, kCommandMessage, command, 0,
            SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 1000, &accepted)) return 5;
        return accepted == ERROR_SUCCESS ? 0 : (accepted == ERROR_BUSY ? 6 : 5);
    }
    if (command == kExit) return 0;
    const auto theme = ReadTheme();
    const bool light = command == kLight || (command == kToggle && !(theme.systemKnown && theme.systemLight));
    DWORD rollbackError = 0;
    const DWORD error = ApplyTheme(light, rollbackError);
    if (error == ERROR_SUCCESS || rollbackError != ERROR_SUCCESS) BroadcastTheme();
    return error == ERROR_SUCCESS ? 0 : 5;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, wchar_t*, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;
    if (argc > 1) {
        const int result = RunOneShot(argv[1]);
        LocalFree(argv);
        if (result >= 0) return result;
        MessageBoxW(nullptr, L"支持参数：--light、--dark、--toggle、--exit、--status。", kAppName, MB_OK | MB_ICONINFORMATION);
        return 2;
    }
    LocalFree(argv);
    g_mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    if (!g_mutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(g_mutex); return 0; }
    g_instance = instance;
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    InitMenuTheme();
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.hIcon = reinterpret_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 32, 32, LR_SHARED));
    wc.hIconSm = reinterpret_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 16, 16, LR_SHARED));
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);
    // A hidden top-level window (not HWND_MESSAGE) receives shell/theme broadcasts.
    g_window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kWindowClass, kAppName,
        WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!g_window) { CloseHandle(g_mutex); if (g_uxTheme) FreeLibrary(g_uxTheme); return 1; }
    g_watchEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_watchEvent && !ArmWatch()) RetryWatch();
    RefreshTray();
    bool quit = false;
    int exitCode = 0;
    while (!quit) {
        HANDLE event = g_watchEvent;
        const DWORD count = event && g_watchKey ? 1 : 0;
        const DWORD wait = MsgWaitForMultipleObjectsEx(count, count ? &event : nullptr,
            INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (count && wait == WAIT_OBJECT_0) WatchChanged();
        if (wait == WAIT_FAILED) { exitCode = 1; break; }
        MSG msg = {};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { quit = true; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    RemoveTray();
    StopWatch();
    if (g_watchEvent) CloseHandle(g_watchEvent);
    if (g_trayIcon) DestroyIcon(g_trayIcon);
    if (g_uxTheme) FreeLibrary(g_uxTheme);
    CloseHandle(g_mutex);
    return exitCode;
}
