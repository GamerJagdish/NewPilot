[CmdletBinding()]
param()

$ErrorActionPreference = "Stop"

Write-Host "=======================================================" -ForegroundColor Cyan
Write-Host "            NewPilot All-in-One Installer              " -ForegroundColor Cyan
Write-Host "=======================================================" -ForegroundColor Cyan

# -------------------------------------------------------------
# Helper: Extract Package Version from MSIX Archive
# -------------------------------------------------------------
function Get-PackageVersionFromMsix {
    param([string]$path)
    try {
        Add-Type -AssemblyName "System.IO.Compression.FileSystem" -ErrorAction SilentlyContinue
        $zip = [System.IO.Compression.ZipFile]::OpenRead((Convert-Path $path))
        $entry = $zip.Entries | Where-Object { $_.FullName -eq "AppxManifest.xml" }
        if ($entry) {
            $stream = $entry.Open()
            $reader = New-Object System.IO.StreamReader($stream)
            $content = $reader.ReadToEnd()
            $reader.Close()
            $stream.Close()
            $zip.Dispose()
            $xml = [xml]$content
            return $xml.Package.Identity.Version
        }
        if ($zip) { $zip.Dispose() }
    } catch {}
    return "Unknown"
}

# -------------------------------------------------------------
# 1. Check Administrator Privileges
# -------------------------------------------------------------
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if ($isAdmin) {
    Write-Host "`n[Notice] NewPilot is installed for the account running this script. Run it from a normal (non-Administrator) PowerShell to install it for yourself; it will ask for admin rights only to trust the certificate." -ForegroundColor Yellow
}

# -------------------------------------------------------------
# 2. Resolve or Download Assets
# -------------------------------------------------------------
$rootDir = $PSScriptRoot

$msixPath = ""
$cerPath = ""

if ($rootDir) {
    $candidates = @(
        (Join-Path $rootDir "build\out\NewPilot.msix"),
        (Join-Path $rootDir "NewPilot.msix")
    )
    foreach ($path in $candidates) {
        if (Test-Path $path) { $msixPath = (Get-Item $path).FullName; break }
    }

    $cerCandidates = @(
        (Join-Path $rootDir "build\out\NewPilotDevCert.cer"),
        (Join-Path $rootDir "NewPilotDevCert.cer")
    )
    foreach ($path in $cerCandidates) {
        if (Test-Path $path) { $cerPath = (Get-Item $path).FullName; break }
    }

    if ((-not $msixPath -or -not $cerPath) -and (Test-Path (Join-Path $rootDir "build.ps1"))) {
        Write-Host "`nAssets not found locally. Building NewPilot from source..." -ForegroundColor Yellow
        & (Join-Path $rootDir "build.ps1")
        $msixPath = (Get-Item (Join-Path $rootDir "build\out\NewPilot.msix")).FullName
        $cerPath = (Get-Item (Join-Path $rootDir "build\out\NewPilotDevCert.cer")).FullName
    }
}

# Web execution fallback (irm ... | iex)
if (-not $msixPath -or -not (Test-Path $msixPath)) {
    Write-Host "`nDownloading latest NewPilot package files from GitHub..." -ForegroundColor Cyan
    $tempDir = Join-Path $env:TEMP "NewPilotInstall"
    if (-not (Test-Path $tempDir)) { New-Item -ItemType Directory -Force -Path $tempDir | Out-Null }
    
    $msixUrl = "https://raw.githubusercontent.com/GamerJagdish/NewPilot/main/build/out/NewPilot.msix"
    $cerUrl = "https://raw.githubusercontent.com/GamerJagdish/NewPilot/main/build/out/NewPilotDevCert.cer"

    $msixPath = Join-Path $tempDir "NewPilot.msix"
    $cerPath = Join-Path $tempDir "NewPilotDevCert.cer"

    [System.Net.ServicePointManager]::SecurityProtocol = [System.Net.SecurityProtocolType]::Tls12
    Invoke-WebRequest -Uri $msixUrl -OutFile $msixPath -UseBasicParsing
    Invoke-WebRequest -Uri $cerUrl -OutFile $cerPath -UseBasicParsing
}

if (-not (Test-Path $msixPath)) {
    throw "Error: Could not locate or download NewPilot.msix package file."
}

$targetVersion = Get-PackageVersionFromMsix -path $msixPath

# -------------------------------------------------------------
# 3. Trust Developer Certificate
# -------------------------------------------------------------
if ($cerPath -and (Test-Path $cerPath)) {
    Write-Host "`n[1/3] Trusting Security Certificate..." -ForegroundColor Cyan
    
    # MSIX only needs the cert in LocalMachine\TrustedPeople (CurrentUser stores are
    # not enough). Never add it to Root. Only this step needs admin rights, so when
    # not elevated it runs in a separate elevated PowerShell; the package itself is
    # installed below as the current user.
    $cert = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 $cerPath
    $thumb = $cert.Thumbprint
    $inTrustedPeople = [bool](Get-ChildItem Cert:\LocalMachine\TrustedPeople | Where-Object { $_.Thumbprint -eq $thumb })
    $inRoot = [bool](Get-ChildItem Cert:\LocalMachine\Root | Where-Object { $_.Thumbprint -eq $thumb })

    if (-not $inTrustedPeople -or $inRoot) {
        # Also removes the copy older NewPilot installers put into the Root store (this exact cert only)
        $trustScript = "Import-Certificate -FilePath '" + ($cerPath -replace "'", "''") + "' -CertStoreLocation Cert:\LocalMachine\TrustedPeople | Out-Null; " +
                       "Get-ChildItem Cert:\LocalMachine\Root | Where-Object { `$_.Thumbprint -eq '$thumb' } | Remove-Item -ErrorAction SilentlyContinue"
        if ($isAdmin) {
            Import-Certificate -FilePath $cerPath -CertStoreLocation Cert:\LocalMachine\TrustedPeople | Out-Null
            Get-ChildItem Cert:\LocalMachine\Root | Where-Object { $_.Thumbprint -eq $thumb } | Remove-Item -ErrorAction SilentlyContinue
        } else {
            Write-Host "Administrator permission is needed once to trust the certificate..." -ForegroundColor Yellow
            $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($trustScript))
            $psExe = Join-Path $env:SystemRoot "System32\WindowsPowerShell\v1.0\powershell.exe"
            try {
                Start-Process $psExe -Verb RunAs -Wait -WindowStyle Hidden -ArgumentList "-NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand $encoded"
            } catch {
                throw "Administrator permission is required to trust the NewPilot certificate."
            }
        }
        if (-not (Get-ChildItem Cert:\LocalMachine\TrustedPeople | Where-Object { $_.Thumbprint -eq $thumb })) {
            throw "Failed to trust the NewPilot certificate."
        }
    }
    Write-Host "Certificate trusted in LocalMachine\TrustedPeople." -ForegroundColor Green
}

# -------------------------------------------------------------
# 4. Stop Running Instances & Detect Old Package
# -------------------------------------------------------------
Write-Host "`n[2/3] Checking previous installation..." -ForegroundColor Cyan
# The tray icon has no visible window; remember if it was running so it can be started again after the update
$trayWasRunning = [bool](Get-Process -Name NewPilot -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -eq 0 })
Stop-Process -Name NewPilot -Force -ErrorAction SilentlyContinue

$existingPkg = Get-AppxPackage -Name "NewPilot"
if ($existingPkg) {
    Write-Host "Found installed package: v$($existingPkg.Version) (will be updated in place, settings kept)" -ForegroundColor Yellow
} else {
    Write-Host "No previous installation detected." -ForegroundColor Green
}

# -------------------------------------------------------------
# 5. Install NewPilot MSIX Package
# -------------------------------------------------------------
# Installing over the existing package is an in-place update: it keeps the app's
# data (config.json lives in the package's LocalCache) and never leaves you without
# NewPilot if something fails. Only if Windows refuses the update (e.g. same version
# number with different contents) do we remove + reinstall, carrying config.json over.
Write-Host "`n[3/3] Installing NewPilot v$targetVersion..." -ForegroundColor Cyan
$backupFile = Join-Path $env:LOCALAPPDATA "NewPilot-settings-backup.json"
try {
    Add-AppxPackage -Path $msixPath -ForceApplicationShutdown -ForceUpdateFromAnyVersion
} catch {
    if (-not $existingPkg) { throw }
    Write-Host "In-place update was refused ($($_.Exception.Message.Split([Environment]::NewLine)[0])). Reinstalling..." -ForegroundColor Yellow
    # Back up config.json outside the package (removing the package deletes its data,
    # and the app only reads its own LocalCache copy) before reinstalling.
    $cfgFile = Join-Path $env:LOCALAPPDATA ("Packages\" + $existingPkg.PackageFamilyName + "\LocalCache\Local\NewPilot\config.json")
    if (Test-Path -LiteralPath $cfgFile) { Copy-Item -LiteralPath $cfgFile -Destination $backupFile -Force }
    $existingPkg | Remove-AppxPackage
    Add-AppxPackage -Path $msixPath -ForceApplicationShutdown
}
# Restore settings saved by a previous remove + reinstall (also if that one failed halfway)
$installedPkg = Get-AppxPackage -Name "NewPilot"
if ($installedPkg -and (Test-Path -LiteralPath $backupFile)) {
    $cfgDir = Join-Path $env:LOCALAPPDATA ("Packages\" + $installedPkg.PackageFamilyName + "\LocalCache\Local\NewPilot")
    if (-not (Test-Path -LiteralPath (Join-Path $cfgDir "config.json"))) {
        New-Item -ItemType Directory -Force -Path $cfgDir | Out-Null
        Copy-Item -LiteralPath $backupFile -Destination (Join-Path $cfgDir "config.json")
    }
    Remove-Item -LiteralPath $backupFile -Force
}
Write-Host "NewPilot v$targetVersion installed successfully!" -ForegroundColor Green

Write-Host "`n=======================================================" -ForegroundColor Green
Write-Host "   SUCCESS! NewPilot v$targetVersion is installed!      " -ForegroundColor Green
Write-Host "=======================================================" -ForegroundColor Green

$pkg = Get-AppxPackage -Name "NewPilot"
if ($pkg) {
    if ($trayWasRunning) {
        Start-Process (Join-Path $env:WINDIR "explorer.exe") -ArgumentList ("shell:AppsFolder\" + $pkg.PackageFamilyName + "!Tray") -ErrorAction SilentlyContinue
    }
    Write-Host "`nOpening NewPilot Settings window..." -ForegroundColor Cyan
    Start-Sleep -Seconds 1
    $aumid = "shell:AppsFolder\" + $pkg.PackageFamilyName + "!Settings"
    Start-Process (Join-Path $env:WINDIR "explorer.exe") -ArgumentList $aumid -ErrorAction SilentlyContinue
}
