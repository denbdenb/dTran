# Changelog

All notable changes to **dTran** are documented in this file.

## [2.0.1]

### Changed
- Removed system-wide Ctrl+C monitoring and automatic popup activation. Translation is explicitly triggered using the configured shortcut or app controls.

## [2.0.0] — 2026-12-22

### Added
- Automatic translation on external Ctrl+C and clipboard paste, using the preferred provider and skipping same-language input.
- Independent Google, Yandex and DeepL comparison results, cancellation, explicit operation states and history recording preference.
- DPI-aware minimum popup size, adaptive text panels, floating actions, compact toolbar, system accent colors and improved accessibility.

### Changed
- Improved QuickPopup, history and settings layouts, primary provider preferences, system theme and close-to-tray behavior.
- Improved selection capture and revalidation for editable browser and native controls, and responsive TTS cancellation.
- Transactional hotkey registration, thread-safe settings/history persistence and independent HTTP request lifetimes.
- More robust WinHTTP error handling, response limits and Retry-After processing.
- Clipboard transactions preserve supported formats and detect external clipboard changes.
- Explicit OCR and translation failure states, safe Unicode chunking, localization callback synchronization and background task lifetime management.
- Isolated regression tests, version consistency checks, release artifact paths and build failure propagation.

---

## [1.2.5] — 2026-10-10

### Added
- **DeepL Web Translation Engine:** Native C++ integration with DeepL Web translation using WinHTTP, supporting 30+ languages, automatic source detection, and graceful rate-limiting handling without external dependencies or API keys.
- **10-Language UI Localization:** Full interface translation for English (`en`), Russian (`ru`), Spanish (`es`), German (`de`), French (`fr`), Brazilian Portuguese (`pt-BR`), Italian (`it`), Japanese (`ja`), Korean (`ko`), and Simplified Chinese (`zh-Hans`).
- **Zero-Heap Localization Architecture:** Static read-only string tables in the binary `.rdata` section with binary search lookup, eliminating runtime heap allocations at startup.
- **Windows System Language Auto-Detection:** Automatically detects the user's preferred Windows UI display language on first startup (`GetUserPreferredUILanguages`) with fallback to English, without overriding existing user choices in `settings.json`.
- **Adaptive Screen OCR Toolbar:** Dynamic Win32 GDI `DrawTextW` measurement for OCR floating toolbar buttons, preventing text clipping across diverse languages and screen DPI scales.

### Changed
- **Version Bump:** Updated application version to 1.2.5 across settings dialog, Win32 resources, package manifests, installer, and documentation.
- **UI Label Flexibility:** Added automatic text wrapping (`TextWrapping="Wrap"`) in the Settings dialog to ensure clean layout across longer localized phrases.

---

## [1.0.0] — 2026-10-07

### Added
- **Popup-First Architecture:** Lightweight system utility living in the Windows notification tray area with instant popup translation.
- **Dual Translation Engines:** Google Translate and Yandex Translate web engines with optional side-by-side comparison.
- **Translate Selected:** Global hotkey (`Ctrl+Alt+T`) grabs selected text from any active application via UI Automation or simulated clipboard copy.
- **Replace Selected:** Replaces highlighted source text in the target application with the translated output while preserving original clipboard state.
- **Screen OCR:** Screen snipping capture with Windows Media OCR (`Ctrl+Alt+O`) and inline text extraction.
- **Text-to-Speech:** Instant audio pronunciation using chunked sequential streaming and automatic source language detection.
- **Long-Text Support:** Sentence and paragraph chunker (`TextChunker`) preserving formatting across long inputs.
- **Character Counter:** Unicode code-point character counter with live tracking and locale formatting.
- **Translation History:** Disk-backed ring buffer storing recent translations with instant search, insertion, and clearing.
- **Windows Startup Integration:** Native `Windows.ApplicationModel.StartupTask` support ("Start with Windows") with Task Manager sync.
- **Modern Tray Menu:** WinUI 3 styled system tray menu supporting Windows 11 Light/Dark system themes and high DPI displays.
- **Bilingual Interface:** Complete English and Russian UI localization with instant runtime language switching.
- **Distribution & Installer:** Self-contained Inno Setup installer (`dTran-1.0.0-x64-Setup.exe`) and MSIX package (`dTran-1.0.0-x64.msix`).

### Changed
- **Memory Optimization:** Idle footprint reduced to **9–15 MB** in system tray.
- **Streamlined Design:** Completely removed legacy cloud AI (Gemini, OpenAI) and Dictionary (Reverso, Wikipedia) components for speed and privacy.
- **Single Instance:** Enforced single-instance application lifecycle with window wakeup IPC.
