param([string]$GradleCache = $env:GRADLE_USER_HOME, [string]$JavaHome = $env:JAVA_HOME,
      [string]$AndroidJar)
$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
if (-not $GradleCache) { $GradleCache = Join-Path $repoRoot '.build/android-tools/gradle-home' }
if (-not $JavaHome) { $JavaHome = Join-Path $repoRoot '.build/android-tools/openjdk/jdk-21.0.2' }
if (-not $AndroidJar) { $AndroidJar = Join-Path $repoRoot '.build/android-tools/sdk/platforms/android-35/android.jar' }
$java = Join-Path $JavaHome 'bin/java.exe'
$cache = Join-Path $GradleCache 'caches/modules-2/files-2.1'
function Find-Jar([string]$name) {
    $item = Get-ChildItem -LiteralPath $cache -Recurse -Filter $name | Select-Object -First 1
    if (-not $item) { throw "Missing cached $name. Run the Android Gradle build first." }
    return $item.FullName
}
$stdlib = Find-Jar 'kotlin-stdlib-2.0.21.jar'
$annotations = Find-Jar 'annotations-13.0.jar'
$compilerJars = @(
    (Find-Jar 'kotlin-compiler-embeddable-2.0.21.jar'), $stdlib, $annotations,
    (Find-Jar 'kotlin-script-runtime-2.0.21.jar'),
    (Find-Jar 'kotlin-daemon-embeddable-2.0.21.jar'),
    (Find-Jar 'trove4j-1.0.20200330.jar'),
    (Find-Jar 'kotlinx-coroutines-core-jvm-1.6.4.jar')
)
$outJar = Join-Path $repoRoot '.build/android-voice-host.jar'
$sources = @((Join-Path $repoRoot 'apps/android/app/src/main/java/com/lingtouch/companion/VoiceController.kt'))
$sources += @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'voice-host') -Filter '*.kt' | ForEach-Object { $_.FullName })
& $java -cp ($compilerJars -join ';') org.jetbrains.kotlin.cli.jvm.K2JVMCompiler `
    -no-stdlib -no-reflect -nowarn -classpath "$stdlib;$annotations;$AndroidJar" -jvm-target 17 -d $outJar @sources
if ($LASTEXITCODE -ne 0) { throw 'Voice test compilation failed' }
# Test classes precede Android stub classes. Real recording/model methods are not used.
& $java -ea -cp "$outJar;$stdlib;$AndroidJar" com.lingtouch.companion.VoiceControllerHostTestKt
if ($LASTEXITCODE -ne 0) { throw 'Voice lifecycle test failed' }
