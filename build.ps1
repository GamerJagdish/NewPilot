[CmdletBinding()]
param(
    [string]$Configuration = "Release",
    [string]$StoreIdentityName = "GamerJagdish.NewPilot",
    [string]$StorePublisher = "CN=CAC481E5-AF67-48DF-8DF8-A641563FA629",
    [string]$StorePublisherDisplayName = "GamerJagdish"
)

$ErrorActionPreference = "Stop"

$rootDir = $PSScriptRoot
Set-Location $rootDir

# $ErrorActionPreference doesn't stop on failing native tools (cmake, makepri, makeappx)
function Assert-ExitCode([string]$step) {
    if ($LASTEXITCODE -ne 0) { throw "$step failed (exit code $LASTEXITCODE)" }
}

Write-Host "=== Building NewPilot Native C++ Executable ===" -ForegroundColor Cyan
$exePath = Join-Path $rootDir "build\$Configuration\NewPilot.exe"
# Delete the old exe first so a failed compile can never package a stale build
if (Test-Path $exePath) { Remove-Item $exePath -Force }
cmake -B build -S . -A x64
Assert-ExitCode "CMake configure"
cmake --build build --config $Configuration
Assert-ExitCode "Build"

if (-not (Test-Path $exePath)) {
    throw "Executable not found at $exePath"
}

$exeSizeKB = [math]::Round(((Get-Item $exePath).Length / 1KB), 2)
Write-Host "Compiled binary size: $exeSizeKB KB" -ForegroundColor Green

Write-Host "`n=== Preparing Packaging Staging Directory ===" -ForegroundColor Cyan
$stagingDir = Join-Path $rootDir "build\staging"
$outDir = Join-Path $rootDir "build\out"

if (Test-Path $stagingDir) { Remove-Item $stagingDir -Recurse -Force }
if (Test-Path $outDir) { Remove-Item $outDir -Recurse -Force }

New-Item -ItemType Directory -Force -Path $stagingDir | Out-Null
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

Copy-Item $exePath -Destination (Join-Path $stagingDir "NewPilot.exe")
Copy-Item (Join-Path $rootDir "packaging\resources\Images") -Destination (Join-Path $stagingDir "Images") -Recurse
# StoreLogo300.png is a Store listing image, not referenced by AppxManifest.xml; keep it out of the package
Remove-Item (Join-Path $stagingDir "Images\StoreLogo300.png") -ErrorAction SilentlyContinue

# Find SDK tools dynamically
function Find-SdkTool([string]$toolName) {
    $cmd = Get-Command $toolName -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $kitsBin = "C:\Program Files (x86)\Windows Kits\10\bin"
    if (Test-Path $kitsBin) {
        $sdkDirs = Get-ChildItem $kitsBin -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending
        foreach ($dir in $sdkDirs) {
            $candidate = Join-Path $dir.FullName "x64\$toolName"
            if (Test-Path $candidate) { return $candidate }
        }
    }
    return $toolName
}

$makeappx = Find-SdkTool "makeappx.exe"
$signtool = Find-SdkTool "signtool.exe"
$makepri = Find-SdkTool "makepri.exe"

# RFC 3161 timestamp server: keeps signatures valid after the signing cert expires
$timestampUrl = "http://timestamp.digicert.com"

# -------------------------------------------------------------
# 1. BUILD MICROSOFT STORE PACKAGE (Unsigned for Partner Center)
# -------------------------------------------------------------
Write-Host "`n=== Packaging Microsoft Store Package (Unsigned for Partner Center) ===" -ForegroundColor Cyan
$rawManifest = Get-Content (Join-Path $rootDir "packaging\AppxManifest.xml") -Raw

# Stamp Store Identity Credentials
$storeManifest = $rawManifest -replace '<Identity\s+Name="NewPilot"', "<Identity Name=`"$StoreIdentityName`""
$storeManifest = $storeManifest -replace 'Publisher="CN=GamerJagdish"', "Publisher=`"$StorePublisher`""
$storeManifest = $storeManifest -replace '<PublisherDisplayName>GamerJagdish</PublisherDisplayName>', "<PublisherDisplayName>$StorePublisherDisplayName</PublisherDisplayName>"

Set-Content -Path (Join-Path $stagingDir "AppxManifest.xml") -Value $storeManifest -Encoding UTF8

# makepri's config is a build input; keep it outside the staging folder so it isn't packed into the MSIX
$priConfig = Join-Path $rootDir "build\priconfig.xml"
$priOut = Join-Path $stagingDir "resources.pri"
& $makepri createconfig /cf $priConfig /dq en-US /pv 10.0.0 /o | Out-Null
Assert-ExitCode "makepri createconfig"
& $makepri new /pr $stagingDir /cf $priConfig /of $priOut /o | Out-Null
Assert-ExitCode "makepri (Store)"

$storeMsixPath = Join-Path $outDir "NewPilot.Store.msix"
& $makeappx pack /d $stagingDir /p $storeMsixPath /o
Assert-ExitCode "makeappx (Store)"
$storeMsixSizeKB = [math]::Round(((Get-Item $storeMsixPath).Length / 1KB), 2)
Write-Host "Created Store Package: $storeMsixPath ($storeMsixSizeKB KB)" -ForegroundColor Green

# -------------------------------------------------------------
# 2. BUILD LOCAL SIDELOAD PACKAGE (Signed for local testing)
# -------------------------------------------------------------
Write-Host "`n=== Packaging Local Sideload MSIX Package ===" -ForegroundColor Cyan
Set-Content -Path (Join-Path $stagingDir "AppxManifest.xml") -Value $rawManifest -Encoding UTF8
& $makepri new /pr $stagingDir /cf $priConfig /of $priOut /o | Out-Null
Assert-ExitCode "makepri (sideload)"

$msixPath = Join-Path $outDir "NewPilot.msix"
& $makeappx pack /d $stagingDir /p $msixPath /o
Assert-ExitCode "makeappx (sideload)"
$msixSizeKB = [math]::Round(((Get-Item $msixPath).Length / 1KB), 2)

Write-Host "`n=== Managing Developer Certificate (GamerJagdish) ===" -ForegroundColor Cyan
$certSubject = "CN=GamerJagdish"
$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $certSubject } | Select-Object -First 1

if (-not $cert) {
    $localPfx = Join-Path $rootDir "packaging\NewPilotDevCert.pfx"
    if (Test-Path $localPfx) {
        Write-Host "Found local PFX certificate: $localPfx" -ForegroundColor Cyan
        $pfxPwd = if ($env:DEV_CERT_PASSWORD) { ConvertTo-SecureString $env:DEV_CERT_PASSWORD -AsPlainText -Force } else { ConvertTo-SecureString "" -AsPlainText -Force }
        try {
            $imported = Import-PfxCertificate -FilePath $localPfx -CertStoreLocation Cert:\CurrentUser\My -Password $pfxPwd -Exportable
            $cert = $imported | Select-Object -First 1
        } catch {
            Write-Warning "Failed to import local PFX: $_"
        }
    }
}

if (-not $cert) {
    Write-Host "Creating developer self-signed certificate '$certSubject'..." -ForegroundColor Yellow
    $cert = New-SelfSignedCertificate -Type Custom -Subject $certSubject -KeyUsage DigitalSignature -FriendlyName "GamerJagdish Development Certificate" -CertStoreLocation Cert:\CurrentUser\My -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3", "2.5.29.19={text}")
}

# Export .cer file
$cerPath = Join-Path $outDir "NewPilotDevCert.cer"
Export-Certificate -Cert $cert -FilePath $cerPath -Force | Out-Null
Write-Host "Exported developer certificate to: $cerPath" -ForegroundColor Green

# Trust cert locally in CurrentUser TrustedPeople (for local testing only, skipped in CI)
if (-not $env:CI -and -not $env:GITHUB_ACTIONS) {
    Import-Certificate -FilePath $cerPath -CertStoreLocation Cert:\CurrentUser\TrustedPeople | Out-Null
}

Write-Host "`n=== Signing Local Sideload Package ===" -ForegroundColor Cyan
& $signtool sign /fd SHA256 /tr $timestampUrl /td SHA256 /sha1 $cert.Thumbprint $msixPath
if ($LASTEXITCODE -ne 0) {
    throw "Signtool failed to sign MSIX package."
}

# -------------------------------------------------------------
# 3. BUILD STANDALONE SETUP EXECUTABLE (NewPilot-Setup.exe)
# -------------------------------------------------------------
Write-Host "`n=== Building Standalone Setup Executable (NewPilot-Setup.exe) ===" -ForegroundColor Cyan
$installerBuildDir = Join-Path $rootDir "build\installer"
$setupExePath = Join-Path $installerBuildDir "$Configuration\NewPilot-Setup.exe"
if (Test-Path $setupExePath) { Remove-Item $setupExePath -Force }
cmake -B $installerBuildDir -S (Join-Path $rootDir "installer") -A x64
Assert-ExitCode "CMake configure (installer)"
cmake --build $installerBuildDir --config $Configuration
Assert-ExitCode "Build (installer)"
$outSetupExePath = Join-Path $outDir "NewPilot-Setup.exe"
$setupSizeKB = 0

if (Test-Path $setupExePath) {
    Copy-Item $setupExePath -Destination $outSetupExePath -Force
    # Sign NewPilot-Setup.exe with developer certificate
    & $signtool sign /fd SHA256 /tr $timestampUrl /td SHA256 /sha1 $cert.Thumbprint $outSetupExePath
    if ($LASTEXITCODE -ne 0) {
        throw "Signtool failed to sign NewPilot-Setup.exe"
    }
    $setupSizeKB = [math]::Round(((Get-Item $outSetupExePath).Length / 1KB), 2)
    Write-Host "Created Standalone Setup: $outSetupExePath ($setupSizeKB KB)" -ForegroundColor Green
} else {
    throw "NewPilot-Setup.exe failed to build at $setupExePath"
}

Write-Host "`n=======================================================" -ForegroundColor Green
Write-Host "SUCCESS! Packages built and ready!" -ForegroundColor Green
Write-Host "Store Package (Upload to Partner Center): $storeMsixPath ($storeMsixSizeKB KB)" -ForegroundColor Green
Write-Host "Sideload Package (Local testing): $msixPath ($msixSizeKB KB)" -ForegroundColor Green
Write-Host "Standalone Setup (.exe Installer): $outSetupExePath ($setupSizeKB KB)" -ForegroundColor Green
Write-Host "Executable Size: $exePath ($exeSizeKB KB)" -ForegroundColor Green
Write-Host "=======================================================" -ForegroundColor Green
