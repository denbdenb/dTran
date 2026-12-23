# dTran

> Lightweight popup translator for Windows with Google Translate, Yandex Translate, and DeepL.

[English](README.md) | [Русский](README.ru.md)

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20%7C%2010%20x64-blue)](https://github.com/denbdenb/dTran)
[![Release](https://img.shields.io/badge/Release-v2.0.1-green.svg)](https://github.com/denbdenb/dTran/releases)

![dTran Screenshot](docs/screenshot-2026-12-23.png)

**dTran** is a fast, native Windows desktop translator that lives in your system tray. Highlight text in any application, press a global hotkey, read the translation in an instant popup window, and optionally replace the original selection in-place.

---

## Features

* **Triple Translation Engines:** Google Translate, Yandex Translate, and DeepL Web translation with automatic language detection.
* **Popup-First Workflow:** Stays unobtrusively in the system tray; press a hotkey or click the tray icon to open the lightweight popup.
* **Translate Selected (`Ctrl+Alt+T`):** Captures highlighted text in any active window (browsers, editors, documents) via UI Automation and clipboard fallback.
* **Clipboard Translation:** Use the translation hotkey (Ctrl+Alt+T by default) to translate selected or copied text. Pasting directly into dTran also translates it.
* **Replace Selected Text:** Translates and replaces the selected text directly inside the target application, safely restoring your clipboard afterwards.
* **Screen OCR (`Ctrl+Alt+O`):** Snip any portion of the screen to recognize text using native `Windows.Media.Ocr` and immediately translate it.
* **Text-to-Speech (TTS):** Clear audio pronunciation with automatic language detection and sequential streaming.
* **Long-Text Support:** Smart paragraph and sentence chunking (`TextChunker`) translates long passages without losing structure.
* **Side-by-Side Comparison:** Compare Google, Yandex and DeepL independently and choose the result to use.
* **Translation History:** Fast, searchable disk-backed history buffer with instant copy and re-insert capabilities.
* **Multilingual UI (10 Languages):** Fully localized into 10 world languages with instant runtime switching.
* **Start with Windows:** Integrated with native Windows Startup Tasks (`Windows.ApplicationModel.StartupTask`) and synchronized with Windows Task Manager.
* **Modern Windows 11 UI:** Built with WinUI 3 and Fluent Design, automatically matching system Light/Dark appearance.
* **Ultralight Memory Footprint:** Consumes only **~9–15 MB** of memory in the background.

---

## Installation

### Recommended (Installer)
1. Download **[`dTran-2.0.1-x64-Setup.exe`](https://github.com/denbdenb/dTran/releases/latest)** from the latest GitHub Release.
2. Run the installer (installs into standard `C:\Program Files\dTran` without requiring Developer Mode).
3. All framework dependencies (Windows App SDK Runtime and VCLibs) are self-contained.
4. Launch dTran from the Start Menu, Desktop shortcut, or system tray.
5. Highlight any text and press `Ctrl+Alt+T` to translate!

### Standalone (Portable Zip)
1. Download **[`dTran-2.0.1-x64-Portable.zip`](https://github.com/denbdenb/dTran/releases/latest)** from the latest GitHub Release.
2. Unpack the archive to any folder and run `dTranslate.exe`. No installation required.

### Uninstallation
* To uninstall, open **Windows Settings** → **Apps** → **Installed apps** → search for **dTran** → click **Uninstall**, or use the Start Menu uninstaller. User settings and history in `%LOCALAPPDATA%\dTranslate` are safely preserved.

---

## Supported Platforms

* **Windows 11 x64** (All editions, 21H2 and newer)
* **Windows 10 x64** (Build 19041 and newer)
* *Architecture:* x64

---

## Default Hotkeys

| Hotkey | Action |
|---|---|
| **`Ctrl + Alt + T`** | Translate selected text / Open dTran Popup |
| **`Ctrl + Alt + O`** | Screen OCR snip & translate |
| **`Esc`** | Dismiss popup back to system tray / Cancel snipping |

> *Note: Hotkeys can be customized or reset in the Settings dialog.*

---

## Architecture

dTran is engineered in pure **C++20** using **C++/WinRT** and **WinUI 3**. It does not use Electron, Node.js, .NET runtime, or WebView2 rendering.

```text
System Tray
    ↓
Popup Translator
    ├── Google Translate Engine
    ├── Yandex Translate Engine
    ├── DeepL Web Translate Engine
    ├── Windows Media OCR
    ├── Google Text-to-Speech
    ├── Translation History Buffer
    └── Settings Dialog
```

---

## Privacy

* **Direct Provider Communication:** Translation requests use HTTPS via native WinHTTP. Yandex may use third-party Mozhi fallback services if its direct endpoints fail.
* **No dTran Server:** dTran does not run an external cloud backend, database, or analytics collector.
* **No Telemetry or Tracking:** Zero user telemetry, crash uploads, or trackers.
* **Local Data Storage:** Settings and Translation History are stored exclusively on your local machine in `%LOCALAPPDATA%`.

---

## Known Limitations

* **Language Support Differences:** While Google Translate supports over 100 languages, DeepL supports ~30 languages and Yandex supports ~90 languages. If an unsupported language pair is requested, dTran gracefully notifies the user and suggests switching engines.
* **Non-Selectable Controls:** Text inside certain hardened applications (e.g. elevated command prompts or protected games) cannot be read via UI Automation; in such cases, use the **Screen OCR** feature (`Ctrl+Alt+O`).

---

## Building from Source

### Prerequisites
* Windows 10/11 x64
* [Visual Studio 2022](https://visualstudio.microsoft.com/) (Community or Build Tools) with:
  * Desktop development with C++
  * MSVC v143 toolset (C++20)
  * Windows 10/11 SDK (10.0.22621.0 or newer)
* [Inno Setup 6](https://www.innosetup.com/) (for building the setup installer)

### Build Steps

```powershell
# 1. Clone repository
git clone https://github.com/denbdenb/dTran.git
cd dTran

# 2. Build Release x64 binary
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Configuration Release

# 3. Run automated tests (189/189 tests)
powershell -ExecutionPolicy Bypass -File .\scripts\build_test_runner.ps1

# 4. Build distribution packages (Setup.exe + Portable Zip)
powershell -ExecutionPolicy Bypass -File .\scripts\build_installer.ps1
```

All distribution artifacts will be generated in the `dist/` directory.

---

## License

This project is licensed under the [MIT License](LICENSE).
Third-party notices and licenses are documented in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
