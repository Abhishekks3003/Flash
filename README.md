<p align="center">
  <img src="extension/icons/flash-128.png" width="88" height="88" alt="Flash lightning bolt">
</p>

<h1 align="center">Flash Download Manager</h1>

<p align="center">
  A Windows download manager for files and video, with a native C++ transfer engine and a Chromium extension.
</p>

<p align="center">
  <a href="https://github.com/Abhishekks3003/Flash/releases/download/build-3/Flash-Windows-x64.zip"><strong>Download Build 3 for Windows x64 (ZIP)</strong></a>
  &nbsp; · &nbsp; <a href="https://github.com/Abhishekks3003/Flash/releases/download/build-3/Flash-Windows-x64.zip.sha256">SHA-256</a>
  &nbsp; · &nbsp; <a href="#quick-start">Quick start</a>
  &nbsp; · &nbsp; <a href="#browser-integration">Browser setup</a>
  &nbsp; · &nbsp; <a href="AppFiles/Source/TODO.md">Roadmap</a>
</p>

<p align="center">
  <img src="docs/screenshots/quality.png" height="280" alt="Flash video quality menu showing player resolutions while download availability is checked">
  &nbsp;
  <img src="docs/screenshots/transfer.png" height="280" alt="Flash dark mode showing a paused 1080p download at 20 percent with Resume and Show details controls">
</p>

## Quick start

1. Download **Flash-Windows-x64.zip** from [Build 3](https://github.com/Abhishekks3003/Flash/releases/tag/build-3) for Windows 10 or 11 x64. Exit any older copy from the tray. Extract the entire ZIP to a permanent folder. Keep `DownloadManager.exe`, `AppFiles` and `extension` together.
2. Run **DownloadManager.exe**. Choose **Add URL** and paste a direct file link.
3. Pick a destination and choose **Start download**. Use **Show details** to inspect individual connections.

Closing the main window sends Flash to the system tray. Use the tray menu to exit. After restarting Flash, select an interrupted download and choose **Resume**.

The portable release bundles Node.js, FFmpeg, FFprobe and yt-dlp. GitHub's automatic source archives omit several of these tools. Flash and its browser bridge are unsigned. Windows Smart App Control may block them. Keep security protections enabled.

## What you can do

| Feature | How it works |
| --- | --- |
| Adaptive transfers | Flash measures throughput and retries, adds parallel requests when speed improves and backs off when the extra work stops helping. |
| Bandwidth control | Run up to 10 downloads at once. Set a speed limit per file, choose High, Normal or Low priority, or let Auto prioritize files close to completion. |
| Pause and recovery | Keep partial data on pause. Flash retries temporary network failures and checks the source before resuming supported transfers. |
| Video capture | Drag or dismiss the **Download video** button on supported players. Select a resolution and check the file size when available. |
| Batch downloads | Choose **… → Batch download** to add multiple links, skip duplicates and set a destination. Right-click a batch member to pause or resume its group. |
| Scheduled downloads | Choose days and a time window for the Manual queue, including overnight windows. Keep Flash running in the tray for the schedule to run. |
| Library management | Search, filter by status, select multiple entries, move or rename a file, open its folder or re-download it. Switch between light and dark themes. |
| Expiring links | When a supported link expires, Flash can look up the same file or video quality again using its original page. Use **Refresh link** if it needs help. |

### Connection settings

Open **Downloads → Settings → Maximum connections per download**. Leave **Auto** selected or choose a ceiling of **1, 2, 4, 8, 16 or 32**. Changes apply on start or resume.

Eligible native transfers start with up to four workers. Auto can scale to 32 on large files. Smaller files, competing downloads, server range support and media format can lower that limit. A worker handles a request, and several requests can share one HTTP/2 connection.

## Browser integration

The optional extension can hand eligible browser downloads to Flash and display a movable quality picker on supported videos.

1. In Flash choose **… → Browser setup**. Confirm to connect this copy of Flash to your browsers for the current Windows user. To disconnect it later, choose **… → Help → Disconnect browsers** and remove the extension from your browser.
2. Open `brave://extensions`, `chrome://extensions` or `edge://extensions`.
3. Enable **Developer mode**, choose **Load unpacked** and select the extracted **extension** folder.
4. Refresh any open video tabs. On a supported player, use **Download video** to choose a quality and save location.

The extension requests access to HTTP and HTTPS pages, network request metadata, downloads, storage and native messaging. Incognito downloads stay in the browser. Flash stores download history under `%LOCALAPPDATA%\DownloadManager`. Keep history files private because source links can contain temporary access tokens.

### Troubleshooting

| Symptom | What to check |
| --- | --- |
| The desktop dialog does not open | If you moved the folder, repeat Browser setup, load the extension from the new folder and refresh the page. |
| A resolution says **Unverified** | The player advertised that quality. Flash is still checking whether a matching stream is downloadable. Availability varies by site and session. |
| A video needs an external tool | Check that the portable ZIP was fully extracted. Source builds can use Node.js, FFmpeg and FFprobe on PATH. |
| A file uses one connection | The server may lack reliable byte-range support. A single request can also be enough to fill the available bandwidth. |

## Development

The [Windows client](AppFiles/Source/gui.cpp) uses Win32 and WinINet. The [range engine](AppFiles/Source/range_engine.h) handles direct files. The [stream engine](AppFiles/Source/native_stream.h) handles supported HLS and DASH playlists, including native merging of compatible fragmented MP4 AVC and AAC tracks.

From the repository root in PowerShell, with MinGW-w64 `g++` and `windres` on PATH, run

```powershell
.\AppFiles\Source\build.ps1
```

The script stages both executables in `AppFiles`. Exit Flash before replacing the root `DownloadManager.exe` and `AppFiles\Browser\VideoBridge.exe` with their staged versions.

The headless checks also require Python 3, Node.js, FFmpeg and FFprobe.

```powershell
.\AppFiles\Tests\check.ps1
```

To reproduce the portable release after building both executables, use Python 3.11+, Node.js 24.16.0 and the Gyan FFmpeg 8.0 essentials distribution on PATH. Keep the FFmpeg license and README in the parent of its `bin` folder. The packaging script reads the staged executables and writes the ZIP and checksum to `AppFiles\Releases`.

```powershell
python AppFiles/Source/share.py
python AppFiles/Tests/portable_check.py
```

The suite uses local fixtures for range requests, restart recovery, media playback checks, link refresh and quality selection. Live site compatibility and network performance vary. See the [test backlog and planned improvements](AppFiles/Source/TODO.md).
