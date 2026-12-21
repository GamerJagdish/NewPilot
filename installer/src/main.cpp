#include <windows.h>
#include <wincrypt.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include "resource.h"

static bool ExtractResource(int resId, std::vector<BYTE>& outBuffer) {
    HRSRC hRes = FindResourceW(NULL, MAKEINTRESOURCEW(resId), MAKEINTRESOURCEW((ULONG_PTR)RT_RCDATA));
    if (!hRes) return false;
    HGLOBAL hGlobal = LoadResource(NULL, hRes);
    if (!hGlobal) return false;
    DWORD size = SizeofResource(NULL, hRes);
    void* ptr = LockResource(hGlobal);
    if (!ptr || size == 0) return false;
    outBuffer.resize(size);
    memcpy(outBuffer.data(), ptr, size);
    return true;
}

static bool WriteBufferToFile(const std::wstring& filePath, const std::vector<BYTE>& buffer) {
    HANDLE hFile = CreateFileW(filePath.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(hFile, buffer.data(), static_cast<DWORD>(buffer.size()), &written, NULL);
    CloseHandle(hFile);
    return ok && (written == buffer.size());
}

// Is this exact certificate in the given LocalMachine store? (Reading needs no admin rights.)
static bool IsCertInMachineStore(const std::vector<BYTE>& certData, const wchar_t* storeName) {
    if (certData.empty()) return false;
    bool found = false;
    PCCERT_CONTEXT ourCert = CertCreateCertificateContext(
        X509_ASN_ENCODING, certData.data(), static_cast<DWORD>(certData.size()));
    if (!ourCert) return false;
    HCERTSTORE hStore = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, NULL,
                                      CERT_SYSTEM_STORE_LOCAL_MACHINE | CERT_STORE_READONLY_FLAG, storeName);
    if (hStore) {
        PCCERT_CONTEXT match = CertFindCertificateInStore(
            hStore, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, ourCert, NULL);
        if (match) {
            found = true;
            CertFreeCertificateContext(match);
        }
        CertCloseStore(hStore, 0);
    }
    CertFreeCertificateContext(ourCert);
    return found;
}

// Elevated step: trust the cert for MSIX sideloading. Returns true if it is trusted afterwards.
static bool ImportCertificate(const std::vector<BYTE>& certData) {
    if (certData.empty()) return false;

    // MSIX sideloading only needs the signing cert in LocalMachine\TrustedPeople
    // (CurrentUser stores are not enough). Never add it to Root: that would make
    // every program signed with this key trusted machine-wide.
    HCERTSTORE hStore = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, NULL,
                                      CERT_SYSTEM_STORE_LOCAL_MACHINE, L"TrustedPeople");
    if (hStore) {
        CertAddEncodedCertificateToStore(
            hStore,
            X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
            certData.data(),
            static_cast<DWORD>(certData.size()),
            CERT_STORE_ADD_REPLACE_EXISTING,
            NULL
        );
        CertCloseStore(hStore, 0);
    }

    // Older NewPilot installers also put this cert into LocalMachine\Root.
    // Remove that copy (only this exact certificate) if it is there.
    PCCERT_CONTEXT ourCert = CertCreateCertificateContext(
        X509_ASN_ENCODING, certData.data(), static_cast<DWORD>(certData.size()));
    if (ourCert) {
        HCERTSTORE hRoot = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, NULL,
                                         CERT_SYSTEM_STORE_LOCAL_MACHINE, L"Root");
        if (hRoot) {
            PCCERT_CONTEXT found = CertFindCertificateInStore(
                hRoot, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, ourCert, NULL);
            if (found) {
                CertDeleteCertificateFromStore(found); // also frees 'found'
            }
            CertCloseStore(hRoot, 0);
        }
        CertFreeCertificateContext(ourCert);
    }

    return IsCertInMachineStore(certData, L"TrustedPeople");
}

// Runs this installer again elevated with --trust-cert, so that only the certificate
// step gets admin rights; the package itself is installed by the signed-in user.
// Returns ERROR_SUCCESS, ERROR_CANCELLED (UAC declined) or another error code.
static DWORD RunElevatedCertTrust(bool silent) {
    wchar_t selfPath[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, selfPath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return ERROR_FILE_NOT_FOUND;

    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = selfPath;
    sei.lpParameters = silent ? L"--trust-cert --silent" : L"--trust-cert";
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) return GetLastError();
    if (!sei.hProcess) return ERROR_GEN_FAILURE;

    WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(sei.hProcess, &exitCode);
    CloseHandle(sei.hProcess);
    return exitCode == 0 ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
}

static void TerminateRunningNewPilot() {
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap == INVALID_HANDLE_VALUE) return;

    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);

    if (Process32FirstW(hSnap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"NewPilot.exe") == 0) {
                HANDLE hProc = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                if (hProc) {
                    TerminateProcess(hProc, 0);
                    CloseHandle(hProc);
                }
            }
        } while (Process32NextW(hSnap, &pe));
    }
    CloseHandle(hSnap);
    Sleep(200);
}

static std::wstring Base64EncodeUtf16(const std::wstring& text) {
    const BYTE* bytes = reinterpret_cast<const BYTE*>(text.data());
    DWORD byteCount = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    DWORD charsNeeded = 0;
    if (!CryptBinaryToStringW(bytes, byteCount, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, NULL, &charsNeeded) || charsNeeded == 0) {
        return L"";
    }
    std::vector<wchar_t> buf(charsNeeded + 1, L'\0');
    if (!CryptBinaryToStringW(bytes, byteCount, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, buf.data(), &charsNeeded)) {
        return L"";
    }
    return std::wstring(buf.data());
}

// Full path to Windows PowerShell in System32. A bare "powershell.exe" would be
// searched for in the installer's own folder (e.g. Downloads) first, so a planted
// powershell.exe there would run with the installer's rights.
static std::wstring GetSystemPowerShellPath() {
    wchar_t sysDir[MAX_PATH];
    UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L"";
    return std::wstring(sysDir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
}

static bool RunHiddenPowerShellScript(const std::wstring& script, DWORD timeoutMs = 90000) {
    std::wstring encoded = Base64EncodeUtf16(script);
    if (encoded.empty()) return false;

    std::wstring psPath = GetSystemPowerShellPath();
    if (psPath.empty()) return false;

    std::wstring cmd = L"\"" + psPath + L"\" -NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -EncodedCommand " + encoded;

    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    if (!CreateProcessW(psPath.c_str(), cmdBuf.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return false;
    }

    DWORD waitRes = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD exitCode = 1;
    if (waitRes == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi.hProcess, &exitCode);
    } else {
        TerminateProcess(pi.hProcess, 1);
    }

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    return (exitCode == 0);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    // Only load DLLs from System32 from here on (statically linked DLLs are
    // covered by the /DEPENDENTLOADFLAG linker option in CMakeLists.txt).
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    bool silent = false;
    bool trustCertOnly = false;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"/s") == 0 ||
            _wcsicmp(argv[i], L"/silent") == 0 ||
            _wcsicmp(argv[i], L"-s") == 0 ||
            _wcsicmp(argv[i], L"--silent") == 0) {
            silent = true;
        } else if (_wcsicmp(argv[i], L"--trust-cert") == 0) {
            trustCertOnly = true;
        }
    }
    if (argv) LocalFree(argv);

    // Elevated helper mode (started by RunElevatedCertTrust): only trust the embedded cert.
    if (trustCertOnly) {
        std::vector<BYTE> certOnly;
        if (!ExtractResource(IDR_DEV_CERT, certOnly)) return 1;
        return ImportCertificate(certOnly) ? 0 : 1;
    }

    // 1. Extract embedded assets
    std::vector<BYTE> certData;
    std::vector<BYTE> msixData;

    if (!ExtractResource(IDR_DEV_CERT, certData) || !ExtractResource(IDR_MSIX_PACKAGE, msixData)) {
        if (!silent) {
            MessageBoxW(NULL, L"Failed to load installation resources from installer.", L"NewPilot Setup Error", MB_ICONERROR | MB_OK);
        }
        return 1;
    }

    // 2. Trust the developer certificate. This is the only step that needs admin
    // rights, so it runs in an elevated copy of this installer, and only when needed
    // (cert not trusted yet, or an old copy is still in the Root store). The package
    // itself is installed below as the signed-in user, so it lands in their account
    // even if UAC was approved with a different administrator account.
    bool certTrusted = IsCertInMachineStore(certData, L"TrustedPeople");
    if (!certTrusted || IsCertInMachineStore(certData, L"Root")) {
        DWORD trustResult = RunElevatedCertTrust(silent);
        certTrusted = IsCertInMachineStore(certData, L"TrustedPeople");
        if (!certTrusted) {
            if (!silent) {
                MessageBoxW(NULL,
                    trustResult == ERROR_CANCELLED
                        ? L"NewPilot needs administrator permission once, to trust its signing certificate so Windows can install the package.\n\nSetup was cancelled."
                        : L"Failed to trust the NewPilot signing certificate.",
                    L"NewPilot Setup Error", MB_ICONERROR | MB_OK);
            }
            return 1;
        }
    }

    // 3. Prepare temporary extraction directory
    wchar_t tempPath[MAX_PATH + 1];
    DWORD tempLen = GetTempPathW(MAX_PATH + 1, tempPath);
    std::wstring stagingDir;
    if (tempLen > 0 && tempLen <= MAX_PATH) {
        stagingDir = std::wstring(tempPath) + L"NewPilotSetup_" + std::to_wstring(GetCurrentProcessId());
        if (!CreateDirectoryW(stagingDir.c_str(), NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
            stagingDir.clear();
        }
    }

    std::wstring msixFile = stagingDir + L"\\NewPilot.msix";
    if (stagingDir.empty() || !WriteBufferToFile(msixFile, msixData)) {
        RemoveDirectoryW(stagingDir.c_str());
        if (!silent) {
            MessageBoxW(NULL, L"Failed to extract installer files to temporary directory.", L"NewPilot Setup Error", MB_ICONERROR | MB_OK);
        }
        return 1;
    }

    // 4. Terminate any running instances (the tray icon is started again after the update)
    bool trayWasRunning = FindWindowW(L"NewPilotTrayClass", NULL) != NULL;
    TerminateRunningNewPilot();

    // 5. Build and execute installation script.
    // The MSIX path is handed over in an environment variable (inherited by the
    // PowerShell child) instead of being pasted into the script text, so paths
    // containing quotes (e.g. a user folder like C:\Users\D'Souza) work.
    SetEnvironmentVariableW(L"NEWPILOT_MSIX_PATH", msixFile.c_str());
    SetEnvironmentVariableW(L"NEWPILOT_RESTART_TRAY", trayWasRunning ? L"1" : NULL);

    //
    // Install as an in-place update: Add-AppxPackage over an existing install keeps
    // the app's data (config.json lives in the package's LocalCache) and never
    // leaves the user without NewPilot if something fails. Only when Windows
    // refuses the update (e.g. same version number with different contents) do we
    // fall back to remove + add, carrying config.json across via a backup file.
    std::wstring installScript =
        LR"PS($ErrorActionPreference = 'Stop'
Stop-Process -Name NewPilot -Force -ErrorAction SilentlyContinue
$msix = $env:NEWPILOT_MSIX_PATH
$backupFile = Join-Path $env:LOCALAPPDATA 'NewPilot-settings-backup.json'
try {
    Add-AppxPackage -Path $msix -ForceApplicationShutdown -ForceUpdateFromAnyVersion
} catch {
    $existing = Get-AppxPackage -Name 'NewPilot'
    if (-not $existing) { throw }
    # Back up config.json outside the package (removing the package deletes its data,
    # and the app only reads its own LocalCache copy) before reinstalling.
    $cfgFile = Join-Path $env:LOCALAPPDATA ('Packages\' + $existing.PackageFamilyName + '\LocalCache\Local\NewPilot\config.json')
    if (Test-Path -LiteralPath $cfgFile) { Copy-Item -LiteralPath $cfgFile -Destination $backupFile -Force }
    Remove-AppxPackage -Package $existing.PackageFullName
    Add-AppxPackage -Path $msix -ForceApplicationShutdown
}
# Restore settings saved by a previous remove + reinstall (also if that one failed halfway)
$pkg = Get-AppxPackage -Name 'NewPilot'
if ($pkg -and (Test-Path -LiteralPath $backupFile)) {
    $cfgDir = Join-Path $env:LOCALAPPDATA ('Packages\' + $pkg.PackageFamilyName + '\LocalCache\Local\NewPilot')
    if (-not (Test-Path -LiteralPath (Join-Path $cfgDir 'config.json'))) {
        New-Item -ItemType Directory -Force -Path $cfgDir | Out-Null
        Copy-Item -LiteralPath $backupFile -Destination (Join-Path $cfgDir 'config.json')
    }
    Remove-Item -LiteralPath $backupFile -Force
}
)PS"
        L"$pkg = Get-AppxPackage -Name 'NewPilot'\n"
        L"if ($pkg) {\n"
        L"    if ($env:NEWPILOT_RESTART_TRAY) { Start-Process (Join-Path $env:WINDIR 'explorer.exe') -ArgumentList ('shell:AppsFolder\\' + $pkg.PackageFamilyName + '!Tray') -ErrorAction SilentlyContinue }\n"
        L"    $aumid = 'shell:AppsFolder\\' + $pkg.PackageFamilyName + '!Settings'\n"
        L"    Start-Process (Join-Path $env:WINDIR 'explorer.exe') -ArgumentList $aumid -ErrorAction SilentlyContinue\n"
        L"}\n";

    bool installOk = RunHiddenPowerShellScript(installScript);

    // 6. Cleanup temporary files
    DeleteFileW(msixFile.c_str());
    RemoveDirectoryW(stagingDir.c_str());

    if (!installOk) {
        if (!silent) {
            MessageBoxW(
                NULL,
                L"Installation of NewPilot MSIX package failed.\n\n"
                L"Please verify that your system is running Windows 11 and that sideloading / package installation is enabled.",
                L"NewPilot Setup Error",
                MB_ICONERROR | MB_OK
            );
        }
        return 1;
    }

    return 0;
}
