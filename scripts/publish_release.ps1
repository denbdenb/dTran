param(
    [string]$Token = $env:GITHUB_TOKEN,
    [string]$Repo = "denbdenb/dTran",
    [string]$Tag,
    [string]$Name,
    [string]$NotesPath
)

if (-not $Token) {
    throw "GitHub token must be provided via -Token parameter or GITHUB_TOKEN environment variable."
}

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $repoRoot
[xml]$manifest = Get-Content (Join-Path $repoRoot "src\App\Package.appxmanifest")
$version = ([version]$manifest.Package.Identity.Version).ToString(3)
if (!$Tag) { $Tag = "v$version" }
if ($Tag -ne "v$version") { throw "Release tag does not match package version $version." }
if (!$Name) { $Name = "dTran $version" }
if (!$NotesPath) { $NotesPath = "scripts\release_notes_v$version.md" }

Write-Host "Publishing release $Tag for $Repo..." -ForegroundColor Cyan

$releaseNotes = Get-Content -Raw -Encoding UTF8 -Path $NotesPath

$payloadObj = [PSCustomObject]@{
    tag_name = $Tag
    target_commitish = "main"
    name = $Name
    body = $releaseNotes
    draft = $false
    prerelease = $false
}

$tempJson = Join-Path $PSScriptRoot "release_payload.json"
$payloadJson = $payloadObj | ConvertTo-Json -Depth 5
$utf8NoBom = [System.Text.UTF8Encoding]::new($false)
[System.IO.File]::WriteAllText($tempJson, $payloadJson, $utf8NoBom)

$createUrl = "https://api.github.com/repos/$Repo/releases"
Write-Host "Creating release at $createUrl..."

$createRes = & curl.exe -s -S -X POST `
    -H "Authorization: Bearer $Token" `
    -H "Accept: application/vnd.github+json" `
    -H "Content-Type: application/json" `
    --data-binary "@$tempJson" `
    "$createUrl"

Remove-Item -Force $tempJson -ErrorAction SilentlyContinue

$release = $createRes | ConvertFrom-Json
if (-not $release.id) {
    Write-Error "Failed to create release: $createRes"
    exit 1
}

Write-Host "Release created with ID: $($release.id)" -ForegroundColor Green
Write-Host "Release URL: $($release.html_url)" -ForegroundColor Green

$uploadBase = $release.upload_url -replace '\{\?name,label\}', ''

$assets = @(
    @{
        Path = "dist\dTran-$version-x64-Setup.exe"
        Name = "dTran-$version-x64-Setup.exe"
        ContentType = "application/octet-stream"
    },
    @{
        Path = "dist\dTran-$version-x64-Portable.zip"
        Name = "dTran-$version-x64-Portable.zip"
        ContentType = "application/zip"
    },
    @{
        Path = "dist\SHA256SUMS.txt"
        Name = "SHA256SUMS.txt"
        ContentType = "text/plain"
    }
)

foreach ($asset in $assets) {
    if (-not (Test-Path $asset.Path)) {
        throw "Asset file not found: $($asset.Path)"
    }
    
    $assetUrl = "$uploadBase`?name=$($asset.Name)"
    Write-Host "Uploading $($asset.Name) ($((Get-Item $asset.Path).Length) bytes)..." -ForegroundColor Yellow
    
    $uploadRes = & curl.exe -s -S -X POST `
        -H "Authorization: Bearer $Token" `
        -H "Accept: application/vnd.github+json" `
        -H "Content-Type: $($asset.ContentType)" `
        --data-binary "@$($asset.Path)" `
        "$assetUrl"
        
    $uploadJson = $uploadRes | ConvertFrom-Json
    if (-not $uploadJson.id) {
        Write-Error "Failed to upload $($asset.Name): $uploadRes"
        exit 1
    }
    
    Write-Host "Uploaded $($asset.Name) successfully (Asset ID: $($uploadJson.id))!" -ForegroundColor Green
}

Write-Host "`nAll release assets uploaded successfully!" -ForegroundColor Cyan
Write-Host "Release live at: $($release.html_url)" -ForegroundColor Green
