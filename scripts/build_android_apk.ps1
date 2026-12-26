# Deterministic Offline Pure-MIT Android APK Builder for ChronoIEM-Monitor-v2.2.0.apk
# Uses ONLY official Android SDK (aapt2, d8, zipalign, apksigner), JDK javac/keytool & NDK clang++.
# ZERO Maven/Gradle downloads, ZERO third-party JARs/AARs!
param(
    [string]$Root = (Split-Path -Parent $PSScriptRoot),
    [string]$SdkDir = "C:\dev\Android\sdk",
    [string]$JdkDir = "C:\dev\Android\jdk-21",
    [string]$Version = "2.3.0"
)
$ErrorActionPreference = "Stop"

$env:JAVA_HOME = $JdkDir
$env:PATH = "$JdkDir\bin;$env:PATH"

$buildTools = (Get-ChildItem "$SdkDir\build-tools" -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
$platformJar = (Get-ChildItem "$SdkDir\platforms" -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName + "\android.jar"
$ndkBin = (Get-ChildItem "$SdkDir\ndk" -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName + "\toolchains\llvm\prebuilt\windows-x86_64\bin"

$javac     = "$JdkDir\bin\javac.exe"
$keytool   = "$JdkDir\bin\keytool.exe"
$aapt2     = "$buildTools\aapt2.exe"
$d8        = "$buildTools\d8.bat"
$zipalign  = "$buildTools\zipalign.exe"
$apksigner = "$buildTools\apksigner.bat"

$stage = Join-Path $Root "build\apk_stage"
$dist  = Join-Path $Root "dist"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force "$stage\classes", "$stage\dex", "$stage\apk_tree\lib\arm64-v8a", "$stage\apk_tree\lib\x86_64", $dist | Out-Null

# 1. Cross-compile libchrono_iem_jni.so (arm64-v8a + x86_64, -static-libstdc++, 0 third-party .so!)
Write-Host "[1/5] Compiling native libchrono_iem_jni.so (arm64-v8a + x86_64)..."
& "$ndkBin\aarch64-linux-android31-clang++.cmd" -std=c++20 -O3 -s -shared -fPIC -Wall -Wextra -Werror -static-libstdc++ `
    -I"$Root\include" -I"$Root\src" `
    "$Root\src\iem_client.cpp" "$Root\mobile\android\app\src\main\cpp\iem_android_jni.cpp" `
    -laaudio -llog -ldl -o "$stage\apk_tree\lib\arm64-v8a\libchrono_iem_jni.so"
if ($LASTEXITCODE -ne 0) { exit 1 }

& "$ndkBin\x86_64-linux-android31-clang++.cmd" -std=c++20 -O3 -s -shared -fPIC -Wall -Wextra -Werror -static-libstdc++ `
    -I"$Root\include" -I"$Root\src" `
    "$Root\src\iem_client.cpp" "$Root\mobile\android\app\src\main\cpp\iem_android_jni.cpp" `
    -laaudio -llog -ldl -o "$stage\apk_tree\lib\x86_64\libchrono_iem_jni.so"
if ($LASTEXITCODE -ne 0) { exit 1 }

# 2. Compile pure Java sources against official android.jar ONLY (0 external JARs!)
Write-Host "[2/5] Compiling pure Android SDK Java classes (0 third-party deps)..."
$javaSrcs = Get-ChildItem "$Root\mobile\android\app\src\main\java" -Filter "*.java" -Recurse | ForEach-Object { $_.FullName }
& $javac --release 11 -classpath $platformJar -d "$stage\classes" @javaSrcs
if ($LASTEXITCODE -ne 0) { exit 1 }

# 3. Convert .class -> classes.dex via d8
Write-Host "[3/5] Dexing with d8..."
$classFiles = Get-ChildItem "$stage\classes" -Filter "*.class" -Recurse | ForEach-Object { $_.FullName }
& $d8 --min-api 29 --lib $platformJar --output "$stage\dex" @classFiles
if ($LASTEXITCODE -ne 0) { exit 1 }

# 4. Link AndroidManifest.xml with aapt2 & pack classes.dex + lib/* into APK
Write-Host "[4/5] Packaging APK with aapt2 + zipalign..."
$baseApk = "$stage\base.apk"
& $aapt2 link -I $platformJar --manifest "$Root\mobile\android\app\src\main\AndroidManifest.xml" -o $baseApk
if ($LASTEXITCODE -ne 0) { exit 1 }

# Add classes.dex and lib/arm64-v8a + lib/x86_64 into APK using jar uf
Copy-Item "$stage\dex\classes.dex" "$stage\apk_tree\classes.dex" -Force
& "$JdkDir\bin\jar.exe" uf $baseApk -C "$stage\apk_tree" classes.dex -C "$stage\apk_tree" lib
if ($LASTEXITCODE -ne 0) { exit 1 }

$alignedApk = "$stage\aligned.apk"
& $zipalign -f -p 4 $baseApk $alignedApk
if ($LASTEXITCODE -ne 0) { exit 1 }

# 5. Generate ephemeral test signing keystore in gitignored build/ & sign v2/v3 with apksigner
Write-Host "[5/5] Signing ChronoIEM-Monitor-v$Version.apk (APK Signature Scheme v2/v3)..."
$keystore = Join-Path $Root "build\chronoiem_dev.jks"
if (-not (Test-Path $keystore)) {
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    & $keytool -genkeypair -keystore $keystore -alias chronoiem -keyalg RSA -keysize 2048 -validity 3650 `
        -storepass chronoiem123 -keypass chronoiem123 -dname "CN=ChronoIEM, O=LanVid, L=Studio, C=UA" 2>&1 | Out-Null
    $ErrorActionPreference = $prevEap
    if ($LASTEXITCODE -ne 0) { exit 1 }
}
$outApk = Join-Path $dist "ChronoIEM-Monitor-v$Version.apk"
& $apksigner sign --ks $keystore --ks-key-alias chronoiem --ks-pass pass:chronoiem123 --key-pass pass:chronoiem123 --out $outApk $alignedApk
if ($LASTEXITCODE -ne 0) { exit 1 }

& $apksigner verify --verbose $outApk
if ($LASTEXITCODE -ne 0) { exit 1 }

$sz = (Get-Item $outApk).Length
Write-Host "[PASS] Built & verified $outApk ($sz bytes)" -ForegroundColor Green
