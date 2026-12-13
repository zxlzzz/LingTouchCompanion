param([int]$Port = 8787, [double]$Height = 0.5, [string]$ImuPort = 'COM8')
$ErrorActionPreference = 'Stop'
python -B (Join-Path $PSScriptRoot 'live.py') --port $Port --imu-port $ImuPort --height ($Height.ToString([cultureinfo]::InvariantCulture))
if ($LASTEXITCODE -ne 0) { throw 'CS30 IMU live demo exited with an error.' }
