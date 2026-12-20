#pragma once
#include <windows.h>
#include <string>

enum class StartupResult {
    Ok,
    DisabledByUser,    // turned off in Settings > Apps > Startup / Task Manager; only the user can re-enable
    DisabledByPolicy,  // blocked by group policy
    EnabledByPolicy,   // forced on by group policy
    Failed
};

class TrayApplication {
public:
    static bool is_running_elsewhere();
    static int run(HINSTANCE hInstance);
    static StartupResult set_startup_enabled(bool enable);
    static bool is_startup_enabled();
    // Moves a pre-1.4 Startup-folder shortcut over to the startup task (packaged only).
    static void migrate_legacy_startup_link();
    // Handles the internal --startup-task-* switches (used when the Tray app entry is
    // started just to read/change its startup task). Returns true if one was given.
    static bool handle_startup_task_command(int argc, wchar_t* argv[], int& exit_code);
    static std::wstring get_package_family_name();
    static void ensure_tray_running();
    static void stop_tray_if_running();
};
