param([string]$JavaHome = 'D:/DevEco Studio/jbr',
      [string]$CompilerJavaHome = 'C:/Users/Hsinlung/.jdks/semeru-1.8.0_462',
      [string]$GradleLib = 'C:/Users/Hsinlung/.gradle/wrapper/dists/gradle-8.14.3-bin/cv11ve7ro1n3o1j4so8xd9n66/gradle-8.14.3/lib',
      [string]$Node = 'D:/commandline-tools-windows-x64-26.0.0.851/command-line-tools/tool/node/node.exe')
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../..'))
$out = Join-Path $root 'apps/android/build/find-tests'
New-Item -ItemType Directory -Force $out | Out-Null
$source = Join-Path $root 'apps/android/app/src/main/java/com/lingtouch/companion'
& $Node (Join-Path $PSScriptRoot 'export-harmony-vectors.cjs') (Join-Path $out 'harmony-frames.tsv')
if ($LASTEXITCODE) { throw 'Harmony vector export failed' }
$files = @('NewBoardFrame.java','FindConfig.java','FindDetection.java') | ForEach-Object { Join-Path $source $_ }
& (Join-Path $JavaHome 'bin/javac.exe') -source 8 -target 8 -Xlint:-options -encoding UTF-8 -d $out @files
if ($LASTEXITCODE) { throw 'Production Java compilation failed' }
$stdlib = Join-Path $out 'kotlin-stdlib-2.0.21.jar'
Copy-Item -LiteralPath (Join-Path $GradleLib 'kotlin-stdlib-2.0.21.jar') -Destination $stdlib -Force
# JBR 25 ZipFS cannot resolve jar paths inside this sandbox; expose stdlib as loose classes.
& 'D:/anaconda/envs/LING/python.exe' -B -c 'import sys,zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' $stdlib $out
if ($LASTEXITCODE) { throw 'Cannot unpack Kotlin standard library' }
$runtime = Join-Path $CompilerJavaHome 'jre/lib/rt.jar'
& (Join-Path $CompilerJavaHome 'bin/java.exe') -cp (Join-Path $GradleLib '*') org.jetbrains.kotlin.cli.jvm.K2JVMCompiler -no-jdk -no-stdlib -no-reflect -classpath "$runtime;$stdlib;$out" -jvm-target 17 -d $out (Join-Path $source 'FindSession.kt') (Join-Path $source 'SpeechGate.kt') (Join-Path $PSScriptRoot 'FindSessionTest.kt')
if ($LASTEXITCODE) { throw 'Production Kotlin session compilation failed' }
$log = & (Join-Path $JavaHome 'bin/java.exe') -cp $out com.lingtouch.companion.FindSessionTest (Join-Path $root 'core/config/lingtouch_defaults.conf') (Join-Path $out 'harmony-frames.tsv')
if ($LASTEXITCODE) { throw 'Session tests failed' }
$evidence = Join-Path $root 'experiment_runs/find_android'
New-Item -ItemType Directory -Force $evidence | Out-Null
$log | Tee-Object -FilePath (Join-Path $evidence 'session-tests.log')
