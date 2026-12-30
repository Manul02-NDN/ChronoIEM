param(
    [string]$SourceDir,
    [string]$BuildDir
)
$ErrorActionPreference = "Stop"

# 1. License & 0-third-party header audit
$srcFiles = Get-ChildItem -Path $SourceDir -Recurse -File | Where-Object {
    $_.FullName -notmatch '\\\.git\\' -and
    $_.FullName -notmatch '\\build' -and
    $_.Extension -in @('.h','.hpp','.c','.cpp')
}
$badMarkers = @('GNU General Public License','LGPL','AGPL','Steinberg','ASIOSDK','vst3sdk','libopus','Oboe','WebRTC','libsodium')
$licFails = 0
foreach ($f in $srcFiles) {
    $txt = Get-Content -Path $f.FullName -Raw
    if ($txt -notmatch 'MIT License') {
        Write-Host "[FAIL] Missing MIT header in $($f.FullName)" -ForegroundColor Red
        $licFails++
    }
    foreach ($m in $badMarkers) {
        if ($txt -match [regex]::Escape($m)) {
            Write-Host "[FAIL] Forbidden marker '$m' in $($f.FullName)" -ForegroundColor Red
            $licFails++
        }
    }
}

# 2. Check DLL imports via dumpbin /dependents (strictly OS system DLLs only!)
$allowedDlls = @(
    'KERNEL32.dll','WS2_32.dll','qwave.dll','QWAVE.dll',
    'SHELL32.dll','ole32.dll',
    'VCRUNTIME140.dll','VCRUNTIME140_1.dll','MSVCP140.dll',
    'ucrtbase.dll','api-ms-win-crt-runtime-l1-1-0.dll',
    'api-ms-win-crt-heap-l1-1-0.dll','api-ms-win-crt-math-l1-1-0.dll',
    'api-ms-win-crt-stdio-l1-1-0.dll','api-ms-win-crt-string-l1-1-0.dll',
    'api-ms-win-crt-time-l1-1-0.dll','api-ms-win-crt-convert-l1-1-0.dll',
    'api-ms-win-crt-locale-l1-1-0.dll','api-ms-win-crt-filesystem-l1-1-0.dll',
    'api-ms-win-crt-environment-l1-1-0.dll','api-ms-win-crt-utility-l1-1-0.dll',
    'api-ms-win-crt-multibyte-l1-1-0.dll'
)
$dllFails = 0
$allFoundDlls = New-Object System.Collections.Generic.HashSet[string]
$exes = Get-ChildItem -Path $BuildDir -Filter "test_iem_*.exe" -File
$dumpbin = (Get-Command dumpbin.exe -ErrorAction SilentlyContinue).Source
if (-not $dumpbin) {
    $vsPath = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -all -prerelease -products * -latest -property installationPath
    if ($vsPath) {
        $dumpbin = (Get-ChildItem -Path "$vsPath\VC\Tools\MSVC" -Filter "dumpbin.exe" -Recurse -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match 'Hostx64\\x64' } | Select-Object -First 1).FullName
    }
}
if ($dumpbin -and $exes.Count -gt 0) {
    foreach ($e in $exes) {
        $out = & $dumpbin /dependents $e.FullName 2>&1
        foreach ($line in $out) {
            if ($line -match '^\s+([A-Za-z0-9_\-\.]+\.dll)\s*$') {
                $dll = $Matches[1]
                [void]$allFoundDlls.Add($dll)
                if ($allowedDlls -notcontains $dll -and $dll -notmatch '^api-ms-win-') {
                    Write-Host "[FAIL] Non-system DLL import '$dll' in $($e.Name)" -ForegroundColor Red
                    $dllFails++
                }
            }
        }
    }
}

# 3. Privacy audit
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $SourceDir "scripts\privacy_audit.ps1") -Root $SourceDir
$privExit = $LASTEXITCODE

Write-Host "IEM_AUDIT src_files=$($srcFiles.Count) lic_fails=$licFails dll_fails=$dllFails priv_exit=$privExit imports=$([string]::Join(',', $allFoundDlls))"
if ($licFails -gt 0 -or $dllFails -gt 0 -or $privExit -ne 0) { exit 1 }
exit 0
