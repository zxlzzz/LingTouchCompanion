param(
  [string]$ToolRoot = 'D:/commandline-tools-windows-x64-26.0.0.851/command-line-tools',
  [string]$SdkHome = 'D:/DevEco Studio/sdk',
  [string]$JavaHome = 'D:/DevEco Studio/jbr',
  [switch]$CompileOnly
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot -Parent
$supportRoot = Join-Path $projectRoot '.hvigor/find-tools'
$moduleRoot = Join-Path $supportRoot 'node_modules/@ohos'
New-Item -ItemType Directory -Force -Path $moduleRoot | Out-Null
foreach ($package in @('hvigor','hvigor-ohos-plugin')) {
  $link = Join-Path $moduleRoot $package
  if (!(Test-Path -LiteralPath $link)) {
    New-Item -ItemType Junction -Path $link -Target (Join-Path $ToolRoot "hvigor/$package") | Out-Null
  }
}
$env:NODE_PATH = Split-Path $moduleRoot -Parent
$env:DEVECO_SDK_HOME = $SdkHome
$env:JAVA_HOME = $JavaHome
$env:PATH = (Join-Path $JavaHome 'bin') + ';' + $env:PATH
$env:HVIGOR_USER_HOME = Join-Path $supportRoot 'user-home'
$tasks = @('assembleHap')
$log = '.hvigor/find-build.log'
if ($CompileOnly) {
  $tasks = @('default@BuildNativeWithNinja', 'default@CompileArkTS')
  $log = '.hvigor/find-compile.log'
}
Push-Location $projectRoot
try {
  $ErrorActionPreference = 'Continue'
  & (Join-Path $ToolRoot 'tool/node/node.exe') (Join-Path $ToolRoot 'hvigor/hvigor/bin/hvigor.js') `
    --mode module -p product=default -p module=entry@default @tasks --no-daemon 2>&1 |
    ForEach-Object { $_.ToString() } | Tee-Object -FilePath $log
  $buildExitCode = $LASTEXITCODE
} finally { Pop-Location }
exit $buildExitCode
