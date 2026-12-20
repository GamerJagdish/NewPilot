# NewPilot

> **Lightweight Copilot key remapper for Windows 11**  
> Native C++ (Win32). ~360 KB installed, ~50 ms response, < 2 MB RAM, no runtimes needed.

<a href="https://apps.microsoft.com/detail/9NGW4QTD1SWF?referrer=appbadge&mode=full" target="_blank" rel="noopener noreferrer">
	<img src="https://get.microsoft.com/images/en-us%20dark.svg" width="200"/>
</a>

---

## Screenshots

<p align="center">
  <img src="screenshots/newpilot-screenshot-1.png" alt="NewPilot app selection screenshot" width="350" />
  <img src="screenshots/newpilot-screenshot-2.png" alt="NewPilot preset selection screenshot" width="350" />
  <img src="screenshots/newpilot-screenshot-3.png" alt="NewPilot custom menu screenshot" width="350" />
  <img src="screenshots/newpilot-screenshot-4.png" alt="NewPilot do nothing screenshot" width="350" />
</p>

## Install

### Option 1: Microsoft Store (Recommended)

<a href="https://apps.microsoft.com/detail/9NGW4QTD1SWF?referrer=appbadge&mode=full" target="_blank" rel="noopener noreferrer">
	<img src="https://get.microsoft.com/images/en-us%20dark.svg" width="180" alt="Download from Microsoft Store"/>
</a>

### Option 2: WinGet

```powershell
winget install "NewPilot"
```

### Option 3: Installer (.exe)

<a href="https://github.com/GamerJagdish/NewPilot/releases/latest/download/NewPilot-Setup.exe" target="_self">
	<img src="https://img.shields.io/badge/Download-NewPilot--Setup.exe-0078D4?style=for-the-badge&logo=windows" height="40" alt="Download NewPilot-Setup.exe"/>
</a>

### Option 4: PowerShell

```powershell
irm https://raw.githubusercontent.com/GamerJagdish/NewPilot/main/install.ps1 | iex
```

Options 3 and 4 trust the developer certificate (asks for admin once), install NewPilot and open its settings. Updates keep your settings.

### Turn it on

Windows **Settings** → **Bluetooth & devices** → **Keyboard** → **Customize Copilot key on keyboard** → **Custom** → **NewPilot**.

---

## Why NewPilot?

Windows only lists apps for the Copilot key if they're packaged as MSIX with the `com.microsoft.windows.copilotkeyprovider` extension. Other remappers that do this use .NET or Electron. NewPilot is pure C++ and Win32.

| Metric           | .NET / Electron apps | **NewPilot**     |
| :--------------- | :------------------- | :--------------- |
| Installed size   | ~15 – 60 MB          | **~360 KB**      |
| MSIX size        | ~15 – 50 MB          | **~200 KB**      |
| Keypress latency | ~100 – 300 ms        | **~50 ms**       |
| Tray RAM         | 30 – 80 MB           | **< 2 MB**       |
| Dependencies     | .NET runtime         | **None**         |

---

## Features

- **Context menu key** (`VK_APPS`)
- **Launch any Store or system app** from a picker
- **Open any program, file, folder or URL**, with optional arguments
- **Quick actions**: Snipping Tool, Task View, mute, volume, media controls, lock PC
- **Do nothing**
- **Optional tray icon** that can start when you sign in

---

## Project Structure

```
NewPilot/
├── build.ps1             # Build, package & sign
├── install.ps1           # PowerShell installer
├── build/out/            # Prebuilt MSIX + certificate used by install.ps1
├── installer/            # NewPilot-Setup.exe source
├── packaging/            # AppxManifest.xml & icons
├── scripts/              # Icon generators, trust_cert.ps1
├── .github/workflows/    # Release workflow
└── src/                  # App source (C++ / Win32)
```

---

## License

[MIT](LICENSE)
