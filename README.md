<p align="center">
  <img src="extension/icons/flash-128.png" width="88" height="88" alt="Flash lightning bolt">
</p>

<h1 align="center">Flash Download Manager</h1>

<p align="center">
  A Windows download manager for files and video, with a native C++ transfer engine and a Chromium extension.
</p>

<p align="center">
  <a href="https://github.com/Abhishekks3003/download-manager/archive/refs/tags/build-2.zip"><strong>Download Build 2 (ZIP)</strong></a>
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

1. Extract the **entire ZIP** to a permanent folder on Windows. Keep `DownloadManager.exe`, `AppFiles` and `extension` together.
2. Run **DownloadManager.exe**. Choose **Add URL** and paste a direct file link.
3. Pick a destination and choose **Start download**. Use **Show details** to inspect individual connections.

Closing the main window sends Flash to the system tray. Use the tray menu to exit. After restarting Flash, select an interrupted download and choose **Resume**.

## What you can do

| Feature | How it works |
| --- | --- |
| Adaptive transfers | Flash measures throughput and retries, adds parallel requests when speed improves and backs off when the extra work stops helping. |
| Bandwidth control | Run up to 10 downloads at once. Set a speed limit per file, choose High, Normal or Low priority, or let Auto prioritize files close to completion. |
| Pause and recovery | Keep partial data on pause. Flash retries temporary network failures and checks the source before resuming supported transfers. |
| Video capture | Drag or dismiss the **Download video** button on supported players. Select a resolution and check the file size when available. |
| Scheduled downloads | Put files in the Manual queue and set a daily start and stop time, including overnight windows. |
| Library management | Search, filter by status, select multiple entries, move or rename a file, open its folder or re-download it. Switch between light and dark themes. |
| Expiring links | When a supported link expires, Flash can look up the same file or video quality again using its original page. Use **Refresh link** if it needs help. |

### Connection settings

Open **Downloads → Settings → Maximum connections per download**. Leave **Auto** selected or choose a ceiling of **1, 2, 4, 8, 16 or 32**. Changes apply on start or resume.

Eligible native transfers start with up to four workers. Auto can scale to 32 on large files. Smaller files, competing downloads, server range support and media format can lower that limit. A worker handles a request, and several requests can share one HTTP/2 connection.

## Browser integration

The optional extension can hand eligible browser downloads to Flash and display a movable quality picker on supported videos.

1. Run [register-video.cmd](AppFiles/Browser/register-video.cmd) from the extracted `AppFiles\Browser` folder. It registers the native bridge for the current Windows user.
2. Open `brave://extensions`, `chrome://extensions` or `edge://extensions`.
3. Enable **Developer mode**, choose **Load unpacked** and select the extracted **extension** folder.
4. Refresh any open video tabs. On a supported player, use **Download video** to choose a quality and save location.

The extension requests access to HTTP and HTTPS pages, network request metadata, downloads, storage and native messaging. Incognito downloads stay in the browser. Flash stores download history under `%LOCALAPPDATA%\DownloadManager`. Keep history files private because source links can contain temporary access tokens.

### Troubleshooting

| Symptom | What to check |
| --- | --- |
| The desktop dialog does not open | If you moved the folder, rerun the registration script. Reload the extension and refresh the page. |
| A resolution says **Unverified** | The player advertised that quality. Flash is still checking whether a matching stream is downloadable. Availability varies by site and session. |
| A video needs an external tool | Flash uses bundled yt-dlp for site-specific extraction. Some sources also need Node.js or FFmpeg on your Windows PATH. Restart Flash after installing them. |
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

The suite uses local fixtures for range requests, restart recovery, media playback checks, link refresh and quality selection. Live site compatibility and network performance vary. See the [test backlog and planned improvements](AppFiles/Source/TODO.md).
