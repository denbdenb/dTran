# dTran 2.0.1

A major update focused on reliability, data safety, responsiveness, and a more compact native Windows interface.

## What's new

### Translation and everyday workflow

- Translate selected or copied text using the configured translation hotkey (Ctrl+Alt+T by default). System-wide Ctrl+C no longer opens the popup or triggers translation. Pasting directly into dTran uses the configured primary provider and skips same-language input.
- Compare Google, Yandex and DeepL independently, select a provider result, and see its success or error status. Copy, speech and Replace operate on the selected successful result.
- Cancel in-progress translations; outdated results cannot overwrite newer requests. Empty results and errors are displayed separately, and unsafe result actions are disabled.
- Improved editable-field detection and selection validation for in-place replacement, including browser text fields and native Windows editors.
- Improved text-to-speech playback and responsive stopping, with sequential Unicode-safe chunking.

### Interface and preferences

- Redesigned QuickPopup with balanced language selectors, centered language swap, unified utility controls, compact provider selection and floating text actions.
- Adaptive stacked and side-by-side text panels with independent scrolling, a DPI-aware minimum window size, concise headers and character count, and system accent colors.
- Improved history display, searchable records, provider and language metadata, and confirmation before clearing history.
- Improved Settings organization and accessibility, working primary-provider and theme preferences, close-to-tray behavior and optional history recording.
- Transactional hotkey registration preserves working shortcuts when registration fails, with clear error feedback.

### Reliability and data safety

- Thread-safe settings and history snapshots with serialized persistence, and independent parallel HTTP requests with managed WinHTTP handles.
- Robust HTTP failure handling, bounded response size, distinct HTTP and Win32 errors, and corrected Google Retry-After handling for both seconds and HTTP-date.
- Temporary selection capture and replacement preserve supported native clipboard formats, including registered formats; external clipboard changes are detected and preserved. Unsupported formats or restoration failures are reported.
- OCR success, empty results and errors are treated distinctly; OCR error messages cannot be copied as recognized text.
- Fixed localization callback deadlocks and strengthened cancellation and background-operation lifetimes.
- Expanded regression tests use isolated storage and fake clipboard/network backends; release builds and packaging now validate versions, propagate failures and generate SHA-256 checksums.

## Downloads

- **dTran-2.0.1-x64-Setup.exe** — self-contained Windows installer.
- **dTran-2.0.1-x64-Portable.zip** — standalone portable archive.
- **SHA256SUMS.txt** — SHA-256 checksums of both downloads.

DeepL Web remains experimental. Yandex may use third-party Mozhi fallback services when direct endpoints fail. Browser-specific replacement behavior depends on the target application's accessibility and input support; unsupported clipboard formats are rejected conservatively.

---

## Что нового в dTran 2.0.1

- Перевод выделенного или скопированного текста по настроенной горячей клавише (по умолчанию Ctrl+Alt+T). Системный Ctrl+C больше не открывает окно и не запускает перевод. Вставка непосредственно в dTran учитывает основного переводчика и язык назначения.
- Раздельное сравнение Google, Яндекса и DeepL с выбором результата и отображением состояния каждого сервиса.
- Компактный интерфейс с симметричными полями выбора языков, едиными кнопками, плавающими действиями и адаптивным расположением панелей.
- Улучшенная история, настройки основного переводчика, темы и записи истории. Транзакционная регистрация горячих клавиш.
- Отмена устаревших переводов, безопасная обработка ошибок OCR и перевода, улучшенное озвучивание и корректное разбиение Unicode.
- Улучшена защита данных буфера обмена при захвате и замене выделенного текста, включая обнаружение внешних изменений.
- Повышена потокобезопасность хранения настроек и истории, сетевых запросов и фоновых операций.
- Исправлена обработка ошибок HTTP и Retry-After, расширены изолированные регрессионные тесты, сборка и упаковка проверяют согласованность версии.

Доступны установщик, портативная версия и контрольные суммы SHA-256. DeepL Web остаётся экспериментальным; Яндекс может использовать сторонние сервисы Mozhi в качестве резервного маршрута.
