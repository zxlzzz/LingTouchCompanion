param([string]$SdkRoot = '', [string]$JavaHome = '', [switch]$Offline)
$ErrorActionPreference = 'Stop'
$android = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$root = [IO.Path]::GetFullPath((Join-Path $android '../..'))
# Gradle 8.11.1 / Kotlin 2.0.21 require a supported JDK; the installed DevEco JBR is 25.
if (-not $JavaHome) {
    $jdkRoot = Join-Path $android '.jdk'
    $installed = if (Test-Path -LiteralPath $jdkRoot) { Get-ChildItem -LiteralPath $jdkRoot -Directory | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'bin/java.exe') } | Select-Object -First 1 }
    if (-not $installed) {
        if ($Offline) { throw 'Offline: JDK 21 is missing; first run this script without -Offline' }
        New-Item -ItemType Directory -Force $jdkRoot | Out-Null
        $zip = Join-Path $jdkRoot 'temurin21.zip'
        Invoke-WebRequest -UseBasicParsing 'https://api.adoptium.net/v3/binary/latest/21/ga/windows/x64/jdk/hotspot/normal/eclipse' -OutFile $zip
        Expand-Archive -LiteralPath $zip -DestinationPath $jdkRoot
        $installed = Get-ChildItem -LiteralPath $jdkRoot -Directory | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'bin/java.exe') } | Select-Object -First 1
    }
    if (-not $installed) { throw 'Downloaded JDK archive did not contain bin/java.exe' }
    $JavaHome = $installed.FullName
}
$env:JAVA_HOME = $JavaHome
if (-not (Test-Path -LiteralPath (Join-Path $env:JAVA_HOME 'bin/java.exe'))) { throw 'JavaHome must point to a JDK 17 or 21' }
if (-not $SdkRoot) {
    if ($env:ANDROID_HOME) { $SdkRoot = $env:ANDROID_HOME }
    elseif ($env:ANDROID_SDK_ROOT) { $SdkRoot = $env:ANDROID_SDK_ROOT }
    else { $SdkRoot = Join-Path $android '.sdk' }
}
$SdkRoot = [IO.Path]::GetFullPath($SdkRoot)
New-Item -ItemType Directory -Force $SdkRoot | Out-Null
$manager = Join-Path $SdkRoot 'cmdline-tools/latest/bin/sdkmanager.bat'
if (-not (Test-Path -LiteralPath $manager)) {
    if ($Offline) { throw "Offline: SDK command-line tools missing at $manager" }
    $setup = Join-Path $android ('build/sdk-setup-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Force $setup | Out-Null
    $zip = Join-Path $setup 'commandlinetools.zip'
    Invoke-WebRequest -UseBasicParsing 'https://dl.google.com/android/repository/commandlinetools-win-11076708_latest.zip' -OutFile $zip
    Expand-Archive -LiteralPath $zip -DestinationPath $setup
    $latest = Join-Path $SdkRoot 'cmdline-tools/latest'
    New-Item -ItemType Directory -Force $latest | Out-Null
    Copy-Item -Path (Join-Path $setup 'cmdline-tools/*') -Destination $latest -Recurse
}
$env:ANDROID_HOME = $SdkRoot
$env:ANDROID_SDK_ROOT = $SdkRoot
# Android tooling must not fall back to C:\.android under the sandbox account.
$env:ANDROID_USER_HOME = Join-Path $android '.android-find-home'
New-Item -ItemType Directory -Force $env:ANDROID_USER_HOME | Out-Null
$existingDebugKey = 'C:/Users/Hsinlung/.android/debug.keystore'
$projectDebugKey = Join-Path $env:ANDROID_USER_HOME 'debug.keystore'
if (-not (Test-Path -LiteralPath $projectDebugKey) -and (Test-Path -LiteralPath $existingDebugKey)) {
    Copy-Item -LiteralPath $existingDebugKey -Destination $projectDebugKey
}
# Use a task-local cache to avoid the inaccessible native-platform.dll in the existing user cache.
$env:GRADLE_USER_HOME = Join-Path $android '.gradle-find-home'
if (-not $Offline) {
    1..100 | ForEach-Object { 'y' } | & $manager "--sdk_root=$SdkRoot" --licenses
    if ($LASTEXITCODE) { throw 'Android SDK license acceptance failed' }
    & $manager "--sdk_root=$SdkRoot" 'platform-tools' 'platforms;android-35' 'build-tools;35.0.0' 'ndk;27.0.12077973' 'cmake;3.22.1'
    if ($LASTEXITCODE) { throw 'Android SDK installation failed' }
}
# Repeat the exact APK model runner on Windows with the same published ORT version.
$runtimeDir = Join-Path $android 'build/find-runtime'
New-Item -ItemType Directory -Force $runtimeDir | Out-Null
$ortJar = Join-Path $runtimeDir 'onnxruntime-1.20.0.jar'
if (-not (Test-Path -LiteralPath $ortJar)) {
    if ($Offline) { throw "Offline: missing $ortJar" }
    Invoke-WebRequest -UseBasicParsing 'https://repo.maven.apache.org/maven2/com/microsoft/onnxruntime/onnxruntime/1.20.0/onnxruntime-1.20.0.jar' -OutFile $ortJar
}
& (Join-Path $PSScriptRoot 'test-find.ps1') -JavaHome $JavaHome
if ($LASTEXITCODE) { throw 'Session equivalence failed' }
foreach ($case in @(@('20261112_001823','cup'), @('20261111_224657','banana'))) {
    & 'D:/anaconda/envs/LING/python.exe' -B (Join-Path $PSScriptRoot 'evaluate-android.py') --capture $case[0] --target $case[1] --ort-jar $ortJar --java-home $JavaHome
    if ($LASTEXITCODE) { throw 'Same-version production model replay failed' }
}
Push-Location $android
try {
    $options = @('--no-daemon',':app:assembleDebug')
    if ($Offline) { $options = @('--offline') + $options }
    & (Join-Path $android 'gradlew.bat') @options
    if ($LASTEXITCODE) { throw 'APK build failed; see the original Gradle error above' }
    $apk = Join-Path $android 'app/build/outputs/apk/debug/app-debug.apk'
    & 'D:/anaconda/envs/LING/python.exe' -B (Join-Path $PSScriptRoot 'verify-apk.py') $apk
    if ($LASTEXITCODE) { throw 'APK model/native-library validation failed' }
    Get-Item -LiteralPath $apk | Select-Object FullName,Length
    Get-FileHash -Algorithm SHA256 -LiteralPath $apk
} finally { Pop-Location }
