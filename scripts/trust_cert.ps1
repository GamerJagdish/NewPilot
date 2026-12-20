# Trust the NewPilot developer certificate on this machine (needed to sideload NewPilot.msix).
# MSIX only needs the cert in LocalMachine\TrustedPeople; it is never added to Root.
$rootDir = Split-Path -Path $PSScriptRoot -Parent
$cerPath = Join-Path $rootDir "build\out\NewPilotDevCert.cer"

if (-not (Test-Path $cerPath)) {
    Write-Host "Certificate file not found at $cerPath" -ForegroundColor Red
    exit 1
}

Write-Host "Importing developer certificate into LocalMachine TrustedPeople..." -ForegroundColor Cyan

try {
    Import-Certificate -FilePath $cerPath -CertStoreLocation Cert:\LocalMachine\TrustedPeople -ErrorAction Stop | Out-Null
    Write-Host "Successfully imported certificate into LocalMachine\TrustedPeople!" -ForegroundColor Green
} catch {
    Write-Host "Importing to LocalMachine requires Administrator privileges. Run this script as Administrator." -ForegroundColor Yellow
    exit 1
}
