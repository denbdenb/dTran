param([switch]$ConcurrencyOnly)
$ErrorActionPreference = 'Stop'
Set-Location (Split-Path -Parent $PSScriptRoot)
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'MSVC Build Tools not found.' }
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'

$sources = @(
    "tests\TestRunner.cpp",
    "src\Translation\TextChunker.cpp",
    "src\Translation\TranslationManager.cpp",
    "src\Translation\LanguageCatalog.cpp",
    "src\Translation\GoogleTranslateService.cpp",
    "src\Translation\YandexTranslateService.cpp",
    "src\Translation\DeepLWebTranslateService.cpp",
    "src\Audio\GoogleTtsService.cpp",
    "src\OCR\WindowsOcrService.cpp",
    "src\Networking\HttpClient.cpp",
    "src\Storage\SettingsManager.cpp",
    "src\Storage\HistoryManager.cpp",
    "src\Storage\LocalizationManager.cpp",
    "src\Windows\ClipboardHelper.cpp",
    "src\Windows\SelectionCapture.cpp"
) -join " "

$includes = "/I src\App /I `"src\App\Generated Files`" /I `"build\obj\x64\Release`" /I src\Translation /I src\Audio /I src\OCR /I src\Networking /I src\Storage /I src\Windows"
$libs = "winhttp.lib winmm.lib crypt32.lib windowsapp.lib shell32.lib user32.lib ws2_32.lib"
$out = "build\bin\x64\Release\TestRunner.exe"

$objDir = "build\obj\TestRunner\x64\Release\\"
New-Item -ItemType Directory -Path $objDir,(Split-Path -Parent $out) -Force | Out-Null
$cmd = "`"$vcvars`" && cl /nologo /std:c++20 /EHsc /utf-8 /bigobj /MP2 /MD /DWIN32_LEAN_AND_MEAN /DWINRT_LEAN_AND_MEAN /DNDEBUG /DDTRAN_TEST_RUNNER /Fo`"$objDir`" $includes $sources /link /out:$out $libs"

cmd.exe /c $cmd
if ($LASTEXITCODE -eq 0) {
    Write-Host "TestRunner built successfully!" -ForegroundColor Green
    if ($ConcurrencyOnly) { & $out --concurrency } else { & $out }
    exit $LASTEXITCODE
} else {
    throw "Build failed with exit code $LASTEXITCODE"
}
