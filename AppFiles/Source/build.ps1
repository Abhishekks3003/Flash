$ErrorActionPreference = 'Stop'
Push-Location -LiteralPath (Resolve-Path -LiteralPath "$PSScriptRoot\..\..").Path
try {
    $resource = Join-Path $env:TEMP ("dm-" + [Guid]::NewGuid().ToString("N") + ".res")
    windres AppFiles/Source/download_info.rc -O coff -o $resource
    if ($LASTEXITCODE -ne 0) { throw 'Resource compilation failed.' }
    g++ -std=gnu++14 -O2 -DDOWNLOAD_GUI AppFiles/Source/download.cpp AppFiles/Source/gui.cpp $resource -mwindows -o AppFiles/DownloadManager.exe -lwininet -lcomctl32 -lcomdlg32 -lole32 -loleaut32 -static
    if ($LASTEXITCODE -ne 0) { throw 'Download Manager build failed.' }
    g++ -std=gnu++14 -O2 AppFiles/Source/video_bridge.cpp -o AppFiles/VideoBridge.exe -static -lshell32
    if ($LASTEXITCODE -ne 0) { throw 'Browser bridge build failed.' }
    Write-Output 'Built AppFiles\DownloadManager.exe and AppFiles\VideoBridge.exe for staging'
} finally {
    if ($resource -and (Test-Path -LiteralPath $resource)) { Remove-Item -LiteralPath $resource }
    Pop-Location
}
