param(
  [string]$ToolRoot = 'D:/commandline-tools-windows-x64-26.0.0.851/command-line-tools',
  [string]$JavaHome = $env:JAVA_HOME
)

# Compile the new frontend in an isolated Stage project. This is deliberately
# separate from assembling the real application, which retains all native code.
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot -Parent
$checkRoot = Join-Path $projectRoot '.hvigor/frontend-check'
$toolNode = Join-Path $ToolRoot 'tool/node/node.exe'
$hvigorCli = Join-Path $ToolRoot 'hvigor/hvigor/bin/hvigor.js'
if (!(Test-Path -LiteralPath $toolNode) -or !(Test-Path -LiteralPath $hvigorCli)) {
  throw "Bundled Node/Hvigor not found in $ToolRoot"
}

New-Item -ItemType Directory -Force -Path $checkRoot | Out-Null
foreach ($name in @('AppScope', 'hvigor')) {
  if ($name -eq 'hvigor') {
    New-Item -ItemType Directory -Force -Path (Join-Path $checkRoot 'hvigor') | Out-Null
    Copy-Item -LiteralPath (Join-Path $projectRoot 'hvigor/hvigor-config.json5') -Destination (Join-Path $checkRoot 'hvigor/hvigor-config.json5') -Force
  } else {
    Copy-Item -LiteralPath (Join-Path $projectRoot $name) -Destination $checkRoot -Recurse -Force
  }
}
foreach ($name in @('build-profile.json5', 'hvigorfile.ts', 'oh-package.json5')) {
  Copy-Item -LiteralPath (Join-Path $projectRoot $name) -Destination $checkRoot -Force
}
$checkMain = Join-Path $checkRoot 'entry/src/main'
New-Item -ItemType Directory -Force -Path "$checkMain/ets/pages", "$checkMain/ets/entryability" | Out-Null
Copy-Item -LiteralPath (Join-Path $projectRoot 'entry/src/main/ets/frontend') -Destination "$checkMain/ets" -Recurse -Force
Copy-Item -LiteralPath (Join-Path $projectRoot 'entry/src/main/ets/pages/Home.ets') -Destination "$checkMain/ets/pages/Home.ets" -Force
Copy-Item -LiteralPath (Join-Path $projectRoot 'entry/src/main/ets/entryability/EntryAbility.ets') -Destination "$checkMain/ets/entryability/EntryAbility.ets" -Force
Copy-Item -LiteralPath (Join-Path $projectRoot 'entry/src/main/resources') -Destination $checkMain -Recurse -Force
Copy-Item -LiteralPath (Join-Path $projectRoot 'entry/src/main/module.json5') -Destination "$checkMain/module.json5" -Force
Copy-Item -LiteralPath (Join-Path $projectRoot 'entry/hvigorfile.ts') -Destination "$checkRoot/entry/hvigorfile.ts" -Force
$utf8 = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText("$checkRoot/entry/build-profile.json5", '{"apiType":"stageMode","buildOption":{},"targets":[{"name":"default"}]}', $utf8)
[IO.File]::WriteAllText("$checkRoot/entry/oh-package.json5", '{"name":"entry","version":"0.1.0","dependencies":{}}', $utf8)
[IO.File]::WriteAllText("$checkMain/resources/base/profile/main_pages.json", '{"src":["pages/Home"]}', $utf8)

$modulePath = Join-Path $projectRoot '.hvigor/frontend-tools/node_modules/@ohos'
New-Item -ItemType Directory -Force -Path $modulePath | Out-Null
foreach ($package in @('hvigor', 'hvigor-ohos-plugin')) {
  $linkPath = Join-Path $modulePath $package
  if (!(Test-Path -LiteralPath $linkPath)) {
    New-Item -ItemType Junction -Path $linkPath -Target (Join-Path $ToolRoot "hvigor/$package") | Out-Null
  }
}
$env:NODE_PATH = Split-Path $modulePath -Parent
$env:HVIGOR_USER_HOME = Join-Path $projectRoot '.hvigor/frontend-tools/user-home'
$env:DEVECO_SDK_HOME = Join-Path $ToolRoot 'sdk'
if ($JavaHome -and (Test-Path -LiteralPath (Join-Path $JavaHome 'bin/java.exe'))) {
  $env:JAVA_HOME = $JavaHome
  $env:PATH = (Join-Path $JavaHome 'bin') + ';' + $env:PATH
}
Push-Location $checkRoot
try {
  $ErrorActionPreference = 'Continue'
  & $toolNode $hvigorCli --mode module -p product=default -p module=entry@default assembleHap --no-daemon 2>&1 |
    ForEach-Object { $_.ToString() } |
    Tee-Object -FilePath (Join-Path $projectRoot '.hvigor/frontend-check.log')
  $checkExitCode = $LASTEXITCODE
} finally { $ErrorActionPreference = 'Stop'; Pop-Location }
exit $checkExitCode
