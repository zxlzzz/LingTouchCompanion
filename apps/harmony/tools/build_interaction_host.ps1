param(
    [string]$Root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../..')),
    [string]$CoreBuild = '.build/interaction-verified',
    [string]$Zig = '.build/zig-validation-20261125/ziglang/zig.exe',
    [string]$NodeHeaders = (Join-Path $env:TEMP 'lingtouch-platform-headers'),
    [switch]$OhosSemantics
)
$ErrorActionPreference = 'Stop'
Push-Location -LiteralPath $Root
try {
    $destination = Join-Path $Root $CoreBuild
    $compiler = [IO.Path]::GetFullPath((Join-Path $Root $Zig))
    if (-not (Test-Path -LiteralPath $compiler)) { throw 'Specify the local Zig compiler using -Zig.' }
    if (-not (Test-Path -LiteralPath (Join-Path $NodeHeaders 'node_api.h'))) { throw 'Specify Node C headers using -NodeHeaders.' }
    $names = foreach ($header in @('node_api.h', 'js_native_api.h')) {
        [regex]::Matches((Get-Content -LiteralPath (Join-Path $NodeHeaders $header) -Raw), '\b(napi_[a-z0-9_]+)\s*\(') |
            ForEach-Object { $_.Groups[1].Value }
    }
    $definition = Join-Path $destination 'interaction-node.def'
    Set-Content -LiteralPath $definition -Encoding ascii -Value ("LIBRARY node.exe`nEXPORTS`n" + (($names | Sort-Object -Unique) -join "`n"))
    $importLibrary = Join-Path $destination 'interaction-libnode.a'
    & $compiler dlltool -d $definition -l $importLibrary -m i386:x86-64
    if ($LASTEXITCODE -ne 0) { throw 'Node import library build failed.' }
    $shim = Join-Path $destination 'napi-shim/napi'
    New-Item -ItemType Directory -Path $shim -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $shim 'native_api.h') -Encoding ascii -Value "#pragma once`n#include <node_api.h>"
    $include = if ($OhosSemantics) { 'apps/harmony/tools/ohos_napi_shim' } else { Join-Path $destination 'napi-shim' }
    $output = Join-Path $destination $(if ($OhosSemantics) { 'entry-ohos.node' } else { 'entry.node' })
    $arguments = @('c++', '-std=c++17', '-O2', '-shared', '-ffp-contract=off', '-fno-fast-math',
        "-I$include", "-I$NodeHeaders", '-Icore/include', '-Iagent/native/include', '-Iperception/native/include',
        '-Iperception/native/third_party/libusb/libusb')
    if ($OhosSemantics) { $arguments += '-D__OHOS__' }
    $arguments += @('apps/harmony/entry/src/main/cpp/napi_init.cpp',
        'apps/harmony/entry/src/main/cpp/camera_napi.cpp', 'apps/harmony/entry/src/main/cpp/interaction_napi.cpp',
        'apps/harmony/entry/src/main/cpp/cs30_sensor_adapter.cpp',
        'apps/harmony/entry/src/main/cpp/harmony_usb_transport.cpp',
        'apps/harmony/entry/src/main/cpp/harmony_fd_usb_transport.cpp', 'apps/harmony/tools/fd_libusb_host_stub.cpp',
        "$destination/liblingtouch_engine.a", "$destination/perception/liblingtouch_perception.a",
        "$destination/agent/liblingtouch_agent.a", "$destination/liblingtouch_base.a", $importLibrary, '-o', $output)
    & $compiler @arguments
    if ($LASTEXITCODE -ne 0) { throw 'Host addon build failed.' }
    Write-Output $output
} finally { Pop-Location }
