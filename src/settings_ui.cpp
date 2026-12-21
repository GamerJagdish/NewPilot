#include "settings_ui.h"
#include "app_enumerator.h"
#include "action_runner.h"
#include "tray_icon.h"
#include "resource.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <vector>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

static bool is_dark_mode_enabled() {
    DWORD data = 1;
    DWORD dataSize = sizeof(data);
    LONG res = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        NULL,
        &data,
        &dataSize
    );
    if (res == ERROR_SUCCESS) {
        return data == 0;
    }
    return false;
}

static void apply_dark_mode(HWND hWnd) {
    BOOL isDark = is_dark_mode_enabled() ? TRUE : FALSE;
    DwmSetWindowAttribute(hWnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &isDark, sizeof(isDark));
}

// Enable modern Windows Visual Styles (Common Controls v6)
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

// Control IDs
#define IDC_COMBO_ACTION_KIND 2001

#define IDC_LBL_APP_PICKER    2002
#define IDC_COMBO_APP_PICKER  2003

#define IDC_LBL_PATH          2004
#define IDC_EDIT_PATH         2005
#define IDC_BTN_BROWSE        2006
#define IDC_LBL_ARGS          2007
#define IDC_EDIT_ARGS         2008

#define IDC_LBL_PRESET        2009
#define IDC_COMBO_PRESET      2010

#define IDC_CHK_SHOW_TRAY     2011
#define IDC_CHK_AUTO_START    2012
#define IDC_BTN_DONATE        2013
#define IDC_BTN_TEST          2014
#define IDC_BTN_SAVE          2015
#define IDC_BTN_CLOSE         2016
#define IDC_BTN_OPEN_WIN_SETTINGS 2017

#define IDT_SAVED_FEEDBACK    1001
#define WM_APP_LOAD_APPS      (WM_APP + 1)

static AppConfig g_config;
static std::vector<AppInfo> g_installed_apps;
static HFONT g_hFont = NULL;

struct PresetHotkey {
    const wchar_t* name;
    WORD vk;
    DWORD mods;
};

static PresetHotkey g_presets[] = {
    { L"Snipping Tool (Win + Shift + S)", 'S', MOD_WIN | MOD_SHIFT },
    { L"Task View (Win + Tab)", VK_TAB, MOD_WIN },
    { L"Mute / Unmute Audio", VK_VOLUME_MUTE, 0 },
    { L"Volume Up", VK_VOLUME_UP, 0 },
    { L"Volume Down", VK_VOLUME_DOWN, 0 },
    { L"Play / Pause Media", VK_MEDIA_PLAY_PAUSE, 0 },
    { L"Lock PC (Win + L)", 'L', MOD_WIN },
    { L"Next Track", VK_MEDIA_NEXT_TRACK, 0 },
    { L"Previous Track", VK_MEDIA_PREV_TRACK, 0 }
};

bool SettingsUI::focus_existing_window() {
    HWND hWnd = FindWindowW(L"NewPilotSettingsClass", L"NewPilot Settings");
    if (hWnd) {
        if (IsIconic(hWnd)) ShowWindow(hWnd, SW_RESTORE);
        SetForegroundWindow(hWnd);
        return true;
    }
    return false;
}

static void update_control_visibility(HWND hWnd) {
    int sel = (int)SendMessageW(GetDlgItem(hWnd, IDC_COMBO_ACTION_KIND), CB_GETCURSEL, 0, 0);

    // 0: Menu Key, 1: Store/System App, 2: Custom File/EXE, 3: Hotkey Preset, 4: Do Nothing
    ShowWindow(GetDlgItem(hWnd, IDC_LBL_APP_PICKER), (sel == 1) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hWnd, IDC_COMBO_APP_PICKER), (sel == 1) ? SW_SHOW : SW_HIDE);

    ShowWindow(GetDlgItem(hWnd, IDC_LBL_PATH), (sel == 2) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hWnd, IDC_EDIT_PATH), (sel == 2) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hWnd, IDC_BTN_BROWSE), (sel == 2) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hWnd, IDC_LBL_ARGS), (sel == 2) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hWnd, IDC_EDIT_ARGS), (sel == 2) ? SW_SHOW : SW_HIDE);

    ShowWindow(GetDlgItem(hWnd, IDC_LBL_PRESET), (sel == 3) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hWnd, IDC_COMBO_PRESET), (sel == 3) ? SW_SHOW : SW_HIDE);
}

// Auto-start only exists to show the tray icon, so without the icon it is turned off and greyed out.
static void update_auto_start_checkbox(HWND hWnd) {
    bool show_tray = (SendMessageW(GetDlgItem(hWnd, IDC_CHK_SHOW_TRAY), BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (!show_tray) SendMessageW(GetDlgItem(hWnd, IDC_CHK_AUTO_START), BM_SETCHECK, BST_UNCHECKED, 0);
    EnableWindow(GetDlgItem(hWnd, IDC_CHK_AUTO_START), show_tray);
}

static bool g_apps_loaded = false;

// Fills the app picker the first time it is needed.
static void load_app_list_once(HWND hWnd) {
    if (g_apps_loaded) return;
    g_apps_loaded = true;
    HCURSOR old_cursor = SetCursor(LoadCursor(NULL, IDC_WAIT));

    HWND hAppCombo = GetDlgItem(hWnd, IDC_COMBO_APP_PICKER);
    SendMessageW(hAppCombo, CB_RESETCONTENT, 0, 0);
    g_installed_apps = AppEnumerator::get_installed_apps();
    int sel_app_idx = 0;
    for (size_t i = 0; i < g_installed_apps.size(); ++i) {
        SendMessageW(hAppCombo, CB_ADDSTRING, 0, (LPARAM)g_installed_apps[i].display_name.c_str());
        if (g_config.tap_action.kind == ActionKind::ShellApp && g_installed_apps[i].aumid == g_config.tap_action.aumid) {
            sel_app_idx = (int)i;
        }
    }
    if (!g_installed_apps.empty()) {
        SendMessageW(hAppCombo, CB_SETCURSEL, sel_app_idx, 0);
    }

    SetCursor(old_cursor);
}

static void populate_dialog_data(HWND hWnd) {
    g_config = AppConfig::load();

    // Populate Action Kind Combo
    HWND hKindCombo = GetDlgItem(hWnd, IDC_COMBO_ACTION_KIND);
    SendMessageW(hKindCombo, CB_RESETCONTENT, 0, 0);
    SendMessageW(hKindCombo, CB_ADDSTRING, 0, (LPARAM)L"Context Menu Key (VK_APPS)");
    SendMessageW(hKindCombo, CB_ADDSTRING, 0, (LPARAM)L"Launch Store / System App");
    SendMessageW(hKindCombo, CB_ADDSTRING, 0, (LPARAM)L"Launch Custom File / Program / URL");
    SendMessageW(hKindCombo, CB_ADDSTRING, 0, (LPARAM)L"Quick Hotkey / System Action");
    SendMessageW(hKindCombo, CB_ADDSTRING, 0, (LPARAM)L"Do Nothing");

    int kind_idx = 0;
    if (g_config.tap_action.kind == ActionKind::ShellApp) kind_idx = 1;
    else if (g_config.tap_action.kind == ActionKind::File || g_config.tap_action.kind == ActionKind::Command) kind_idx = 2;
    else if (g_config.tap_action.kind == ActionKind::Hotkey) kind_idx = 3;
    else if (g_config.tap_action.kind == ActionKind::None) kind_idx = 4;
    SendMessageW(hKindCombo, CB_SETCURSEL, kind_idx, 0);

    // The installed-apps list takes about a second to build, so it is only loaded
    // when needed (see load_app_list_once), after the window is already showing.
    if (g_config.tap_action.kind == ActionKind::ShellApp) {
        PostMessageW(hWnd, WM_APP_LOAD_APPS, 0, 0);
    }

    // Custom Path & Args
    SetWindowTextW(GetDlgItem(hWnd, IDC_EDIT_PATH), g_config.tap_action.path.c_str());
    SetWindowTextW(GetDlgItem(hWnd, IDC_EDIT_ARGS), g_config.tap_action.arguments.c_str());

    // Populate Hotkey Presets Combo
    HWND hPresetCombo = GetDlgItem(hWnd, IDC_COMBO_PRESET);
    SendMessageW(hPresetCombo, CB_RESETCONTENT, 0, 0);
    int sel_preset_idx = 0;
    for (size_t i = 0; i < sizeof(g_presets)/sizeof(g_presets[0]); ++i) {
        SendMessageW(hPresetCombo, CB_ADDSTRING, 0, (LPARAM)g_presets[i].name);
        if (g_config.tap_action.kind == ActionKind::Hotkey &&
            g_config.tap_action.virtual_key == g_presets[i].vk &&
            g_config.tap_action.modifiers == g_presets[i].mods) {
            sel_preset_idx = (int)i;
        }
    }
    SendMessageW(hPresetCombo, CB_SETCURSEL, sel_preset_idx, 0);

    // Tray options
    TrayApplication::migrate_legacy_startup_link();
    bool startup_active = TrayApplication::is_startup_enabled();
    // With auto-start on, the tray icon does show at sign-in, whatever the config says
    bool show_tray = g_config.show_tray_icon || startup_active;
    SendMessageW(GetDlgItem(hWnd, IDC_CHK_SHOW_TRAY), BM_SETCHECK, show_tray ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hWnd, IDC_CHK_AUTO_START), BM_SETCHECK, startup_active ? BST_CHECKED : BST_UNCHECKED, 0);
    update_auto_start_checkbox(hWnd);

    update_control_visibility(hWnd);
}

static std::wstring get_window_text(HWND hCtrl) {
    int len = GetWindowTextLengthW(hCtrl);
    if (len <= 0) return L"";
    std::wstring text(len + 1, L'\0');
    int copied = GetWindowTextW(hCtrl, &text[0], len + 1);
    text.resize(copied > 0 ? copied : 0);
    return text;
}

static KeyAction build_action_from_ui(HWND hWnd) {
    KeyAction action;
    int kind_idx = (int)SendMessageW(GetDlgItem(hWnd, IDC_COMBO_ACTION_KIND), CB_GETCURSEL, 0, 0);

    if (kind_idx == 0) {
        action.kind = ActionKind::MenuKey;
    } else if (kind_idx == 1) {
        load_app_list_once(hWnd);
        action.kind = ActionKind::ShellApp;
        int app_idx = (int)SendMessageW(GetDlgItem(hWnd, IDC_COMBO_APP_PICKER), CB_GETCURSEL, 0, 0);
        if (app_idx >= 0 && app_idx < (int)g_installed_apps.size()) {
            action.aumid = g_installed_apps[app_idx].aumid;
        }
    } else if (kind_idx == 2) {
        action.kind = ActionKind::File;
        action.path = get_window_text(GetDlgItem(hWnd, IDC_EDIT_PATH));
        action.arguments = get_window_text(GetDlgItem(hWnd, IDC_EDIT_ARGS));
    } else if (kind_idx == 3) {
        action.kind = ActionKind::Hotkey;
        int preset_idx = (int)SendMessageW(GetDlgItem(hWnd, IDC_COMBO_PRESET), CB_GETCURSEL, 0, 0);
        if (preset_idx >= 0 && preset_idx < (int)(sizeof(g_presets)/sizeof(g_presets[0]))) {
            action.virtual_key = g_presets[preset_idx].vk;
            action.modifiers = g_presets[preset_idx].mods;
        }
    } else if (kind_idx == 4) {
        action.kind = ActionKind::None;
    }
    return action;
}

static LRESULT CALLBACK SettingsWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            apply_dark_mode(hWnd);
            INITCOMMONCONTROLSEX icex = { sizeof(icex), ICC_STANDARD_CLASSES };
            InitCommonControlsEx(&icex);

            // Clean, standard Segoe UI font (ClearType quality, natively scaled)
            g_hFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

            // Action Kind Header
            HWND hLblKind = CreateWindowW(L"STATIC", L"When Copilot key is pressed:", WS_CHILD | WS_VISIBLE, 20, 18, 450, 18, hWnd, NULL, NULL, NULL);
            SendMessageW(hLblKind, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hKindCombo = CreateWindowW(L"COMBOBOX", NULL, WS_CHILD | WS_TABSTOP | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 20, 40, 450, 160, hWnd, (HMENU)IDC_COMBO_ACTION_KIND, NULL, NULL);
            SendMessageW(hKindCombo, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            // App Picker Controls (Option 1)
            HWND hLblApp = CreateWindowW(L"STATIC", L"Select Application:", WS_CHILD, 20, 74, 450, 18, hWnd, (HMENU)IDC_LBL_APP_PICKER, NULL, NULL);
            SendMessageW(hLblApp, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hAppCombo = CreateWindowW(L"COMBOBOX", NULL, WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 20, 95, 450, 250, hWnd, (HMENU)IDC_COMBO_APP_PICKER, NULL, NULL);
            SendMessageW(hAppCombo, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            // File/Program/URL Path Controls (Option 2)
            HWND hLblPath = CreateWindowW(L"STATIC", L"Target File, Program, or URL Path:", WS_CHILD, 20, 74, 450, 18, hWnd, (HMENU)IDC_LBL_PATH, NULL, NULL);
            SendMessageW(hLblPath, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hEditPath = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 20, 95, 350, 23, hWnd, (HMENU)IDC_EDIT_PATH, NULL, NULL);
            SendMessageW(hEditPath, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hBtnBrowse = CreateWindowW(L"BUTTON", L"Browse...", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 380, 95, 90, 23, hWnd, (HMENU)IDC_BTN_BROWSE, NULL, NULL);
            SendMessageW(hBtnBrowse, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hLblArgs = CreateWindowW(L"STATIC", L"Command-Line Arguments (Optional):", WS_CHILD, 20, 127, 450, 18, hWnd, (HMENU)IDC_LBL_ARGS, NULL, NULL);
            SendMessageW(hLblArgs, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hEditArgs = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 20, 148, 450, 23, hWnd, (HMENU)IDC_EDIT_ARGS, NULL, NULL);
            SendMessageW(hEditArgs, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            // Hotkey Preset Controls (Option 3)
            HWND hLblPreset = CreateWindowW(L"STATIC", L"Select Preset Action:", WS_CHILD, 20, 74, 450, 18, hWnd, (HMENU)IDC_LBL_PRESET, NULL, NULL);
            SendMessageW(hLblPreset, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hPresetCombo = CreateWindowW(L"COMBOBOX", NULL, WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 20, 95, 450, 200, hWnd, (HMENU)IDC_COMBO_PRESET, NULL, NULL);
            SendMessageW(hPresetCombo, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            // Button to open Windows 11 Keyboard Settings directly
            HWND hBtnOpenWinSettings = CreateWindowW(L"BUTTON", L"Open Windows Keyboard Settings", WS_CHILD | WS_TABSTOP | WS_VISIBLE | BS_PUSHBUTTON, 20, 180, 450, 30, hWnd, (HMENU)IDC_BTN_OPEN_WIN_SETTINGS, NULL, NULL);
            SendMessageW(hBtnOpenWinSettings, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            // Group Box for System Tray & Startup Options
            HWND hGroupTray = CreateWindowW(L"BUTTON", L"Tray and Startup Options (optional)", WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 20, 220, 450, 85, hWnd, NULL, NULL, NULL);
            SendMessageW(hGroupTray, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hChkTray = CreateWindowW(L"BUTTON", L"Show notification area (tray) icon", WS_CHILD | WS_TABSTOP | WS_VISIBLE | BS_AUTOCHECKBOX | BS_VCENTER, 35, 244, 410, 18, hWnd, (HMENU)IDC_CHK_SHOW_TRAY, NULL, NULL);
            SendMessageW(hChkTray, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hChkStart = CreateWindowW(L"BUTTON", L"Start tray icon automatically when I sign in", WS_CHILD | WS_TABSTOP | WS_VISIBLE | BS_AUTOCHECKBOX | BS_VCENTER, 35, 270, 410, 18, hWnd, (HMENU)IDC_CHK_AUTO_START, NULL, NULL);
            SendMessageW(hChkStart, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            // Action Buttons: Donate, Test Action, Save, Close
            HWND hBtnDonate = CreateWindowW(L"BUTTON", L"Donate", WS_CHILD | WS_TABSTOP | WS_VISIBLE | BS_PUSHBUTTON | BS_CENTER | BS_VCENTER, 20, 318, 95, 30, hWnd, (HMENU)IDC_BTN_DONATE, NULL, NULL);
            SendMessageW(hBtnDonate, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hBtnTest = CreateWindowW(L"BUTTON", L"Test Action", WS_CHILD | WS_TABSTOP | WS_VISIBLE | BS_PUSHBUTTON | BS_CENTER | BS_VCENTER, 130, 318, 120, 30, hWnd, (HMENU)IDC_BTN_TEST, NULL, NULL);
            SendMessageW(hBtnTest, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hBtnSave = CreateWindowW(L"BUTTON", L"Save", WS_CHILD | WS_TABSTOP | WS_VISIBLE | BS_DEFPUSHBUTTON | BS_CENTER | BS_VCENTER, 265, 318, 95, 30, hWnd, (HMENU)IDC_BTN_SAVE, NULL, NULL);
            SendMessageW(hBtnSave, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            HWND hBtnClose = CreateWindowW(L"BUTTON", L"Close", WS_CHILD | WS_TABSTOP | WS_VISIBLE | BS_PUSHBUTTON | BS_CENTER | BS_VCENTER, 375, 318, 95, 30, hWnd, (HMENU)IDC_BTN_CLOSE, NULL, NULL);
            SendMessageW(hBtnClose, WM_SETFONT, (WPARAM)g_hFont, TRUE);

            populate_dialog_data(hWnd);
            break;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wParam;
            SetBkMode(hdc, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }

        case WM_COMMAND: {
            WORD id = LOWORD(wParam);
            WORD code = HIWORD(wParam);
            // Enter / Esc (sent by IsDialogMessage) act as Save / Close
            if (id == IDOK) id = IDC_BTN_SAVE;
            else if (id == IDCANCEL) id = IDC_BTN_CLOSE;

            if (id == IDC_COMBO_ACTION_KIND && code == CBN_SELCHANGE) {
                if (SendMessageW(GetDlgItem(hWnd, IDC_COMBO_ACTION_KIND), CB_GETCURSEL, 0, 0) == 1) {
                    load_app_list_once(hWnd);
                }
                update_control_visibility(hWnd);
            } else if (id == IDC_CHK_SHOW_TRAY) {
                update_auto_start_checkbox(hWnd);
            } else if (id == IDC_BTN_BROWSE) {
                wchar_t file_buf[MAX_PATH] = {};
                OPENFILENAMEW ofn = { sizeof(ofn) };
                ofn.hwndOwner = hWnd;
                ofn.lpstrFile = file_buf;
                ofn.nMaxFile = MAX_PATH;
                ofn.lpstrFilter = L"Executable Files (*.exe)\0*.exe\0All Files (*.*)\0*.*\0";
                ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
                if (GetOpenFileNameW(&ofn)) {
                    SetWindowTextW(GetDlgItem(hWnd, IDC_EDIT_PATH), file_buf);
                }
            } else if (id == IDC_BTN_DONATE) {
                ShellExecuteW(NULL, L"open", L"https://gamerjagdish.com/donate", NULL, NULL, SW_SHOWNORMAL);
            } else if (id == IDC_BTN_TEST) {
                KeyAction test_act = build_action_from_ui(hWnd);
                ActionRunner::run(test_act);
            } else if (id == IDC_BTN_OPEN_WIN_SETTINGS) {
                ShellExecuteW(NULL, L"open", L"ms-settings:personalization-textinput-copilot-hardwarekey", NULL, NULL, SW_SHOWNORMAL);
            } else if (id == IDC_BTN_SAVE) {
                g_config.tap_action = build_action_from_ui(hWnd);
                g_config.show_tray_icon = (SendMessageW(GetDlgItem(hWnd, IDC_CHK_SHOW_TRAY), BM_GETCHECK, 0, 0) == BST_CHECKED);
                g_config.auto_start_tray = (SendMessageW(GetDlgItem(hWnd, IDC_CHK_AUTO_START), BM_GETCHECK, 0, 0) == BST_CHECKED);
                
                if (!g_config.save()) {
                    MessageBoxW(hWnd, L"Could not save your settings to config.json.", L"NewPilot", MB_ICONERROR | MB_OK);
                    break;
                }
                StartupResult startup = TrayApplication::set_startup_enabled(g_config.auto_start_tray);
                if (startup == StartupResult::DisabledByUser) {
                    MessageBoxW(hWnd,
                        L"Windows has NewPilot's startup turned off.\n\n"
                        L"To start the tray icon when you sign in, turn on \"NewPilot Tray Icon\" in "
                        L"Settings > Apps > Startup (or in Task Manager > Startup apps).",
                        L"NewPilot", MB_ICONINFORMATION | MB_OK);
                    ShellExecuteW(hWnd, L"open", L"ms-settings:startupapps", NULL, NULL, SW_SHOWNORMAL);
                } else if (startup == StartupResult::DisabledByPolicy || startup == StartupResult::EnabledByPolicy) {
                    MessageBoxW(hWnd,
                        L"Starting NewPilot at sign-in is managed by your organization's policy and can't be changed here.",
                        L"NewPilot", MB_ICONINFORMATION | MB_OK);
                } else if (startup == StartupResult::Failed) {
                    MessageBoxW(hWnd, L"Could not change whether NewPilot starts when you sign in.",
                        L"NewPilot", MB_ICONWARNING | MB_OK);
                }
                // Show what Windows actually has, not just what was requested
                SendMessageW(GetDlgItem(hWnd, IDC_CHK_AUTO_START), BM_SETCHECK,
                    TrayApplication::is_startup_enabled() ? BST_CHECKED : BST_UNCHECKED, 0);

                if (g_config.show_tray_icon) {
                    TrayApplication::ensure_tray_running();
                } else {
                    TrayApplication::stop_tray_if_running();
                }

                // Temporary visual confirmation on the Save button
                SetWindowTextW(GetDlgItem(hWnd, IDC_BTN_SAVE), L"Saved!");
                SetTimer(hWnd, IDT_SAVED_FEEDBACK, 1200, NULL);
            } else if (id == IDC_BTN_CLOSE) {
                DestroyWindow(hWnd);
            }
            break;
        }

        case WM_APP_LOAD_APPS:
            load_app_list_once(hWnd);
            break;

        case WM_TIMER: {
            if (wParam == IDT_SAVED_FEEDBACK) {
                KillTimer(hWnd, IDT_SAVED_FEEDBACK);
                SetWindowTextW(GetDlgItem(hWnd, IDC_BTN_SAVE), L"Save");
            }
            break;
        }

        case WM_SETTINGCHANGE: {
            if (lParam && lstrcmpiW((LPCWSTR)lParam, L"ImmersiveColorSet") == 0) {
                apply_dark_mode(hWnd);
            }
            break;
        }

        case WM_DESTROY:
            if (g_hFont) DeleteObject(g_hFont);
            PostQuitMessage(0);
            break;

        default:
            return DefWindowProcW(hWnd, msg, wParam, lParam);
    }
    return 0;
}

void SettingsUI::show(HINSTANCE hInstance) {
    if (focus_existing_window()) return;

    WNDCLASSEXW wcex = { sizeof(wcex) };
    wcex.lpfnWndProc = SettingsWndProc;
    wcex.hInstance = hInstance;
    wcex.hCursor = LoadCursor(NULL, IDC_ARROW);
    wcex.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wcex.lpszClassName = L"NewPilotSettingsClass";
    wcex.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wcex.hIconSm = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    RegisterClassExW(&wcex);

    // Calculate exact window frame so client area is precisely 490x361 with balanced margins
    RECT rc = { 0, 0, 490, 361 };
    AdjustWindowRectEx(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0);
    int width = rc.right - rc.left;
    int height = rc.bottom - rc.top;

    int screen_w = GetSystemMetrics(SM_CXSCREEN);
    int screen_h = GetSystemMetrics(SM_CYSCREEN);
    int x = (screen_w - width) / 2;
    int y = (screen_h - height) / 2;

    HWND hWnd = CreateWindowExW(0, L"NewPilotSettingsClass", L"NewPilot Settings",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        x, y, width, height, NULL, NULL, hInstance, NULL);

    if (!hWnd) return;

    ShowWindow(hWnd, SW_SHOWNORMAL);
    UpdateWindow(hWnd);

    SetFocus(GetDlgItem(hWnd, IDC_COMBO_ACTION_KIND));

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        // Tab / Shift+Tab between controls, Enter = Save, Esc = Close
        if (IsWindow(hWnd) && IsDialogMessageW(hWnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
