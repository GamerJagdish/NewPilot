#include "tray_icon.h"
#include "config.h"
#include "action_runner.h"
#include "settings_ui.h"
#include "resource.h"
#include <shlobj.h>
#include <shellapi.h>
#include <windowsx.h>
#include <appmodel.h>
#include <shobjidl.h>
#include <vector>
#include <thread>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.ApplicationModel.h>

#define WM_TRAYICON (WM_USER + 100)
#define IDM_SETTINGS 1001
#define IDM_RUN_ACTION 1002
#define IDM_EXIT 1003
#define IDM_ABOUT 1004

static HWND g_hTrayWnd = NULL;
static UINT g_uTaskbarCreated = 0;  // broadcast by Explorer whenever the taskbar is (re)created

#define IDT_ADD_ICON_RETRY 2001
static int g_addIconRetries = 0;
static NOTIFYICONDATAW g_nid = {};
static HANDLE g_hMutex = NULL;

bool TrayApplication::is_running_elsewhere() {
    HANDLE hMutex = CreateMutexW(NULL, FALSE, L"Local\\NewPilot.TrayMutex");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return true;
    }
    g_hMutex = hMutex;
    return false;
}

std::wstring TrayApplication::get_package_family_name() {
    UINT32 length = 0;
    LONG rc = GetPackageFamilyName(GetCurrentProcess(), &length, NULL);
    if (rc == ERROR_INSUFFICIENT_BUFFER && length > 0) {
        std::vector<wchar_t> buf(length);
        rc = GetPackageFamilyName(GetCurrentProcess(), &length, buf.data());
        if (rc == ERROR_SUCCESS) {
            return std::wstring(buf.data()); // Clean C-string constructor
        }
    }
    return L"";
}

// ---------------------------------------------------------------------------
// Start at sign-in
//
// Packaged (MSIX) install: use the windows.startupTask declared on the Tray app in
// AppxManifest.xml. Windows owns it: it shows up in Settings > Apps > Startup and
// Task Manager, respects the user turning it off there, and is removed together
// with the package on uninstall. (Writing a .lnk into the Startup folder instead
// left a shortcut behind after uninstall that opened a stray File Explorer window
// at every sign-in.)
//
// Unpackaged (dev) build: no package identity, so fall back to a Startup-folder
// shortcut that runs "NewPilot.exe --tray".
// ---------------------------------------------------------------------------

static const wchar_t* kStartupTaskId = L"NewPilotTrayStartup";

static std::wstring get_startup_link_path() {
    wchar_t startup_dir[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_STARTUP, NULL, 0, startup_dir))) return L"";
    return std::wstring(startup_dir) + L"\\NewPilot.lnk";
}

// Runs fn on a fresh MTA thread and returns its result (or fallback on failure).
// WinRT async calls are waited on with .get(), which must not block an STA/UI thread.
template <typename T, typename F>
static T run_winrt_on_mta(T fallback, F fn) {
    T result = fallback;
    std::thread worker([&] {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        } catch (...) {
            return;
        }
        try {
            result = fn();
        } catch (...) {
            result = fallback;
        }
        winrt::uninit_apartment();
    });
    worker.join();
    return result;
}

static bool is_enabled_state(int state) {
    using winrt::Windows::ApplicationModel::StartupTaskState;
    return state == static_cast<int>(StartupTaskState::Enabled) ||
           state == static_cast<int>(StartupTaskState::EnabledByPolicy);
}

enum class StartupTaskOp { Query, Enable, Disable };

// Performs op on the startup task and returns its resulting StartupTaskState, or -1.
// Only works in a process of the "Tray" app entry: Windows only exposes a startup
// task to the app entry it is declared on (other entries get E_INVALIDARG / no tasks).
static int startup_task_op_in_this_process(StartupTaskOp op) {
    using winrt::Windows::ApplicationModel::StartupTask;
    using winrt::Windows::ApplicationModel::StartupTaskState;
    return run_winrt_on_mta(-1, [op] {
        StartupTask task = StartupTask::GetAsync(kStartupTaskId).get();
        if (op == StartupTaskOp::Enable) {
            if (task.State() == StartupTaskState::Disabled) {
                return static_cast<int>(task.RequestEnableAsync().get());
            }
        } else if (op == StartupTaskOp::Disable) {
            task.Disable();
        }
        return static_cast<int>(task.State());
    });
}

static const wchar_t* startup_task_op_arg(StartupTaskOp op) {
    switch (op) {
        case StartupTaskOp::Enable:  return L"--startup-task-enable";
        case StartupTaskOp::Disable: return L"--startup-task-disable";
        default:                     return L"--startup-task-query";
    }
}

static bool is_running_as_tray_entry() {
    UINT32 length = 0;
    if (GetCurrentApplicationUserModelId(&length, NULL) != ERROR_INSUFFICIENT_BUFFER || length == 0) return false;
    std::vector<wchar_t> buf(length);
    if (GetCurrentApplicationUserModelId(&length, buf.data()) != ERROR_SUCCESS) return false;
    std::wstring aumid(buf.data());
    return aumid.length() >= 5 && _wcsicmp(aumid.c_str() + aumid.length() - 5, L"!Tray") == 0;
}

// Performs op on the startup task from any app entry of the package: directly when
// this process is the Tray entry, otherwise by starting the Tray entry with a
// --startup-task-* argument and reading the resulting state from its exit code.
static int startup_task_op(StartupTaskOp op) {
    if (is_running_as_tray_entry()) return startup_task_op_in_this_process(op);

    std::wstring pfn = TrayApplication::get_package_family_name();
    if (pfn.empty()) return -1;
    std::wstring tray_aumid = pfn + L"!Tray";

    int state = -1;
    HRESULT hrInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IApplicationActivationManager* pAppAct = NULL;
    if (SUCCEEDED(CoCreateInstance(CLSID_ApplicationActivationManager, NULL, CLSCTX_LOCAL_SERVER,
                                   IID_PPV_ARGS(&pAppAct)))) {
        DWORD pid = 0;
        if (SUCCEEDED(pAppAct->ActivateApplication(tray_aumid.c_str(), startup_task_op_arg(op), AO_NOERRORUI, &pid)) && pid) {
            HANDLE hProc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (hProc) {
                DWORD exitCode = STILL_ACTIVE;
                if (WaitForSingleObject(hProc, 15000) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(hProc, &exitCode) && exitCode <= 4) {
                    state = static_cast<int>(exitCode);
                }
                CloseHandle(hProc);
            }
        }
        pAppAct->Release();
    }
    if (SUCCEEDED(hrInit)) CoUninitialize();
    return state;
}

bool TrayApplication::handle_startup_task_command(int argc, wchar_t* argv[], int& exit_code) {
    for (int i = 1; i < argc; ++i) {
        for (StartupTaskOp op : { StartupTaskOp::Query, StartupTaskOp::Enable, StartupTaskOp::Disable }) {
            if (_wcsicmp(argv[i], startup_task_op_arg(op)) == 0) {
                exit_code = startup_task_op_in_this_process(op);
                return true;
            }
        }
    }
    return false;
}

bool TrayApplication::is_startup_enabled() {
    if (!get_package_family_name().empty()) {
        return is_enabled_state(startup_task_op(StartupTaskOp::Query));
    }
    std::wstring link_path = get_startup_link_path();
    return !link_path.empty() && GetFileAttributesW(link_path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static const wchar_t* kStartupApprovedKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder";

// Did the user turn the Startup-folder shortcut off in Task Manager / Settings?
// Windows records that as an odd first byte (3 = off, 2 = on); no value means on.
static bool is_startup_link_disabled_by_user() {
    BYTE data[12] = {};
    DWORD size = sizeof(data);
    return RegGetValueW(HKEY_CURRENT_USER, kStartupApprovedKey, L"NewPilot.lnk", RRF_RT_REG_BINARY, NULL, data, &size) == ERROR_SUCCESS &&
           size > 0 && (data[0] & 1) != 0;
}

static void clear_startup_approved_override() {
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kStartupApprovedKey, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, L"NewPilot.lnk");
        RegCloseKey(hKey);
    }
}

static bool write_unpackaged_startup_link(const std::wstring& link_path) {
    clear_startup_approved_override();

    HRESULT hrInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    bool ok = false;
    IShellLinkW* psl = NULL;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&psl)) && psl) {
        wchar_t exe_path[MAX_PATH];
        GetModuleFileNameW(NULL, exe_path, MAX_PATH);
        psl->SetPath(exe_path);
        psl->SetArguments(L"--tray");

        IPersistFile* ppf = NULL;
        if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, (void**)&ppf))) {
            ok = SUCCEEDED(ppf->Save(link_path.c_str(), TRUE));
            ppf->Release();
        }
        psl->Release();
    }
    if (SUCCEEDED(hrInit)) CoUninitialize();
    return ok;
}

void TrayApplication::migrate_legacy_startup_link() {
    // Versions before 1.4 started the tray with a Startup-folder shortcut. Move that
    // over to the startup task, so upgrading users don't see auto-start as off (and
    // lose it on their next Save) or keep the shortcut after uninstalling.
    if (get_package_family_name().empty()) return;
    std::wstring link_path = get_startup_link_path();
    if (link_path.empty() || GetFileAttributesW(link_path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    // Turned off by the user: keep it off, and just remove the unused shortcut.
    // Otherwise only drop the shortcut once the task is really on, so auto-start is never lost.
    if (is_startup_link_disabled_by_user() || is_enabled_state(startup_task_op(StartupTaskOp::Enable))) {
        DeleteFileW(link_path.c_str());
    }
}

StartupResult TrayApplication::set_startup_enabled(bool enable) {
    std::wstring link_path = get_startup_link_path();

    if (!get_package_family_name().empty()) {
        // Remove the Startup-folder shortcut older versions created; the startup task replaces it.
        if (!link_path.empty()) DeleteFileW(link_path.c_str());

        using winrt::Windows::ApplicationModel::StartupTaskState;
        int state = startup_task_op(enable ? StartupTaskOp::Enable : StartupTaskOp::Disable);

        if (state < 0) return StartupResult::Failed;
        if (enable && state == static_cast<int>(StartupTaskState::DisabledByUser)) return StartupResult::DisabledByUser;
        if (enable && state == static_cast<int>(StartupTaskState::DisabledByPolicy)) return StartupResult::DisabledByPolicy;
        if (!enable && state == static_cast<int>(StartupTaskState::EnabledByPolicy)) return StartupResult::EnabledByPolicy;
        return (is_enabled_state(state) == enable) ? StartupResult::Ok : StartupResult::Failed;
    }

    if (link_path.empty()) return StartupResult::Failed;
    if (!enable) {
        DeleteFileW(link_path.c_str());
        return StartupResult::Ok;
    }
    return write_unpackaged_startup_link(link_path) ? StartupResult::Ok : StartupResult::Failed;
}

void TrayApplication::ensure_tray_running() {
    HWND hExisting = FindWindowW(L"NewPilotTrayClass", NULL);
    if (hExisting != NULL) {
        return; // Already running
    }

    std::wstring pfn = get_package_family_name();
    if (!pfn.empty()) {
        std::wstring args = L"shell:AppsFolder\\" + pfn + L"!Tray";
        ShellExecuteW(NULL, L"open", L"explorer.exe", args.c_str(), NULL, SW_SHOWNORMAL);
    } else {
        wchar_t exe_path[MAX_PATH];
        GetModuleFileNameW(NULL, exe_path, MAX_PATH);
        ShellExecuteW(NULL, L"open", exe_path, L"--tray", NULL, SW_SHOWNORMAL);
    }
}

void TrayApplication::stop_tray_if_running() {
    HWND hExisting = FindWindowW(L"NewPilotTrayClass", NULL);
    if (hExisting != NULL) {
        SendMessageW(hExisting, WM_CLOSE, 0, 0);
    }
}

// Adds the notification icon. Returns false if the shell is not ready to take it
// (e.g. right after sign-in, before the taskbar exists).
static bool add_tray_icon() {
    if (!Shell_NotifyIconW(NIM_ADD, &g_nid)) {
        // Already there (e.g. TaskbarCreated arrived twice): just refresh it.
        if (!Shell_NotifyIconW(NIM_MODIFY, &g_nid)) return false;
    }
    g_nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
    return true;
}

static void add_tray_icon_or_retry(HWND hWnd) {
    if (add_tray_icon()) {
        KillTimer(hWnd, IDT_ADD_ICON_RETRY);
        g_addIconRetries = 0;
    } else {
        // Try again every 2 s for up to 2 minutes; TaskbarCreated also re-adds it.
        SetTimer(hWnd, IDT_ADD_ICON_RETRY, 2000, NULL);
    }
}

// Opens Settings as its own process instead of inside the tray, so the tray doesn't
// keep the Settings window (and the installed-apps list it loads) in memory afterwards.
// Started with CreateProcess rather than ShellExecute, which would load the Windows
// shell's DLLs into the tray and keep them there.
static void open_settings_window() {
    if (SettingsUI::focus_existing_window()) return;
    std::wstring exe, cmd;
    std::wstring pfn = TrayApplication::get_package_family_name();
    if (!pfn.empty()) {
        wchar_t win_dir[MAX_PATH];
        if (!GetWindowsDirectoryW(win_dir, MAX_PATH)) return;
        exe = std::wstring(win_dir) + L"\\explorer.exe";
        cmd = L"\"" + exe + L"\" shell:AppsFolder\\" + pfn + L"!Settings";
    } else {
        wchar_t exe_path[MAX_PATH];
        GetModuleFileNameW(NULL, exe_path, MAX_PATH);
        exe = exe_path;
        cmd = L"\"" + exe + L"\" --settings";
    }
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');
    if (CreateProcessW(exe.c_str(), cmd_buf.data(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

// The tray sits idle almost all the time: give back memory it isn't using.
static void trim_memory() {
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

static LRESULT CALLBACK TrayWndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (g_uTaskbarCreated != 0 && message == g_uTaskbarCreated) {
        // Explorer restarted (or the taskbar appeared late): our icon is gone, add it again.
        add_tray_icon_or_retry(hWnd);
        return 0;
    }

    switch (message) {
        case WM_TRAYICON:
            // NOTIFYICON_VERSION_4: the event is in LOWORD(lParam). WM_CONTEXTMENU covers
            // both right-click and the keyboard (Shift+F10 / menu key).
            if (LOWORD(lParam) == WM_CONTEXTMENU) {
                // Not the anchor in wParam: that is in physical pixels, while this DPI-scaled
                // process works in scaled ones, so the menu would open away from the icon.
                POINT pt;
                GetCursorPos(&pt);
                HMENU hMenu = CreatePopupMenu();
                AppendMenuW(hMenu, MF_STRING, IDM_SETTINGS, L"Settings...");
                AppendMenuW(hMenu, MF_STRING, IDM_RUN_ACTION, L"Run Action");
                AppendMenuW(hMenu, MF_STRING, IDM_ABOUT, L"About / GitHub");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
                AppendMenuW(hMenu, MF_STRING, IDM_EXIT, L"Exit");

                SetForegroundWindow(hWnd);
                int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hWnd, NULL);
                // Documented for notification icon menus: lets the menu close properly
                // when the user clicks elsewhere.
                PostMessageW(hWnd, WM_NULL, 0, 0);
                DestroyMenu(hMenu);

                if (cmd == IDM_SETTINGS) {
                    open_settings_window();
                } else if (cmd == IDM_RUN_ACTION) {
                    AppConfig config = AppConfig::load();
                    ActionRunner::run(config.tap_action);
                } else if (cmd == IDM_ABOUT) {
                    ShellExecuteW(NULL, L"open", L"https://github.com/GamerJagdish/newpilot", NULL, NULL, SW_SHOWNORMAL);
                } else if (cmd == IDM_EXIT) {
                    DestroyWindow(hWnd);
                }
                trim_memory();
            } else if (LOWORD(lParam) == NIN_SELECT || LOWORD(lParam) == NIN_KEYSELECT) {
                // Left click (or Enter / Space on the icon) opens Settings
                open_settings_window();
                trim_memory();
            }
            break;

        case WM_CLOSE:
            DestroyWindow(hWnd);
            break;

        case WM_TIMER:
            if (wParam == IDT_ADD_ICON_RETRY) {
                if (add_tray_icon() || ++g_addIconRetries >= 60) {
                    KillTimer(hWnd, IDT_ADD_ICON_RETRY);
                    g_addIconRetries = 0;
                }
            }
            break;

        case WM_DESTROY:
            KillTimer(hWnd, IDT_ADD_ICON_RETRY);
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            PostQuitMessage(0);
            break;

        default:
            return DefWindowProcW(hWnd, message, wParam, lParam);
    }
    return 0;
}

int TrayApplication::run(HINSTANCE hInstance) {
    if (is_running_elsewhere()) return 0;
    migrate_legacy_startup_link();

    WNDCLASSEXW wcex = { sizeof(wcex) };
    wcex.lpfnWndProc = TrayWndProc;
    wcex.hInstance = hInstance;
    wcex.lpszClassName = L"NewPilotTrayClass";
    RegisterClassExW(&wcex);

    g_uTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    // A hidden top-level window, not a message-only (HWND_MESSAGE) one: message-only
    // windows never receive broadcasts like TaskbarCreated, so the icon would be lost
    // for good whenever Explorer restarts. It is never shown (no WS_VISIBLE).
    g_hTrayWnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"NewPilotTrayClass", L"NewPilot Tray Window", WS_POPUP,
                                 0, 0, 0, 0, NULL, NULL, hInstance, NULL);
    if (!g_hTrayWnd) return 0;

    g_nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_nid.hWnd = g_hTrayWnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wcscpy_s(g_nid.szTip, L"NewPilot Copilot Key Remapper");

    add_tray_icon_or_retry(g_hTrayWnd);
    trim_memory();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_hMutex) {
        CloseHandle(g_hMutex);
        g_hMutex = NULL;
    }
    return (int)msg.wParam;
}
