# Test 10: ChronoIEM-Monitor-v2.2.0.apk Artifact, Signature, NEEDED & classes.dex Purity Audit
param(
    [string]$SourceDir = (Split-Path -Parent $PSScriptRoot),
    [string]$SdkDir = "C:\dev\Android\sdk",
    [string]$JdkDir = "C:\dev\Android\jdk-21",
    [string]$Version = "2.3.0"
)
$ErrorActionPreference = "Stop"

$env:JAVA_HOME = $JdkDir
$env:PATH = "$JdkDir\bin;$env:PATH"

$apkPath = Join-Path $SourceDir "dist\ChronoIEM-Monitor-v$Version.apk"
if (-not (Test-Path $apkPath)) {
    Write-Error "FAIL: APK not found at $apkPath"
    exit 1
}

$apkBytes = (Get-Item $apkPath).Length
if ($apkBytes -gt 512000) {
    Write-Error "FAIL: APK size $apkBytes bytes exceeds 500 KiB limit!"
    exit 1
}

$buildTools = (Get-ChildItem "$SdkDir\build-tools" -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
$ndkBin     = (Get-ChildItem "$SdkDir\ndk" -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName + "\toolchains\llvm\prebuilt\windows-x86_64\bin"

# 1. Verify APK Signature (v2/v3)
& "$buildTools\apksigner.bat" verify $apkPath
if ($LASTEXITCODE -ne 0) { Write-Error "FAIL: apksigner verify failed"; exit 1 }

# 2. Extract to temp folder to inspect native .so NEEDED and classes.dex
$tmp = Join-Path $SourceDir "build\apk_purity_check"
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
New-Item -ItemType Directory -Force $tmp | Out-Null

Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::ExtractToDirectory($apkPath, $tmp)

$arm64So = Join-Path $tmp "lib\arm64-v8a\libchrono_iem_jni.so"
$x64So   = Join-Path $tmp "lib\x86_64\libchrono_iem_jni.so"
$dexPath = Join-Path $tmp "classes.dex"
if (-not (Test-Path $arm64So) -or -not (Test-Path $x64So) -or -not (Test-Path $dexPath)) {
    Write-Error "FAIL: Missing arm64-v8a .so, x86_64 .so, or classes.dex inside APK"
    exit 1
}

# 3. Verify NEEDED libs are strictly official Android system libraries
$allowed = @("libaaudio.so", "libc.so", "libm.so", "libdl.so", "liblog.so")
$neededOut = & "$ndkBin\llvm-readobj.exe" --needed-libs $arm64So
$neededLibs = @()
foreach ($line in $neededOut) {
    if ($line -match '^\s+(\S+\.so)\s*$') {
        $lib = $Matches[1]
        $neededLibs += $lib
        if ($allowed -notcontains $lib) {
            Write-Error "FAIL: Disallowed NEEDED library in libchrono_iem_jni.so: $lib"
            exit 1
        }
    }
}

# 4. Verify classes.dex contains ONLY org.lanvid.chronoiem.* classes (0 third-party JARs/AARs!)
$dexOut = & "$buildTools\dexdump.exe" -f $dexPath | Select-String "Class descriptor"
$classCount = 0
foreach ($m in $dexOut) {
    $line = $m.Line
    if ($line -match "'(L[^;]+;)'") {
        $desc = $Matches[1]
        $classCount++
        if ($desc -notlike "Lorg/lanvid/chronoiem/*") {
            Write-Error "FAIL: Unexpected third-party class in classes.dex: $desc"
            exit 1
        }
    }
}
if ($classCount -lt 3) {
    Write-Error "FAIL: Expected at least 3 classes in classes.dex, found $classCount"
    exit 1
}

Remove-Item -Recurse -Force $tmp
Write-Host "[PASS] test_iem_apk_artifact_and_dex_purity: apk=$apkBytes B (<500KiB) sig=OK needed=$($neededLibs -join ',') dex_classes=$classCount (100% org.lanvid.chronoiem)" -ForegroundColor Green
exit 0
