param([switch]$Benchmark)
# Headless checks only. No browser, startup registration or desktop instance.
$ErrorActionPreference = 'Stop'
Push-Location -LiteralPath (Resolve-Path -LiteralPath "$PSScriptRoot\..\..").Path
$driver = Join-Path $env:TEMP ("dm-check-" + [guid]::NewGuid().ToString("N") + ".exe")
$probe = Join-Path $env:TEMP ("flash-probe-" + [guid]::NewGuid().ToString("N") + ".exe")
try {
    g++ -std=gnu++14 -O1 -DDOWNLOAD_GUI AppFiles/Source/download.cpp AppFiles/Tests/engine_check.cpp -o $driver -lgdi32 -lwininet -lcomctl32 -lcomdlg32 -lole32 -loleaut32 -static
    if ($LASTEXITCODE -ne 0) { throw 'Test build failed.' }
    node AppFiles/Tests/sources_check.js
    if ($LASTEXITCODE -ne 0) { throw 'Source extraction tests failed.' }
    node AppFiles/Tests/quality_probe.js
    if ($LASTEXITCODE -ne 0) { throw 'Quality tests failed.' }
    python AppFiles/Tests/engine_check.py $driver
    if ($LASTEXITCODE -ne 0) { throw 'Transfer tests failed.' }
    g++ -std=gnu++14 -O1 AppFiles/Tests/transfer_probe.cpp -o $probe -static -lwininet -lshell32
    if ($LASTEXITCODE -ne 0) { throw 'Transfer probe build failed.' }
    python AppFiles/Tests/transfer_probe.py $probe
    if ($LASTEXITCODE -ne 0) { throw 'Transfer probe failed.' }
    if ($Benchmark) {
        python AppFiles/Tests/speed_check.py $probe
        if ($LASTEXITCODE -ne 0) { throw 'Speed benchmark failed.' }
    }
} finally {
    if (Test-Path -LiteralPath $probe) { Remove-Item -LiteralPath $probe }
    if (Test-Path -LiteralPath $driver) { Remove-Item -LiteralPath $driver }
    Pop-Location
}
