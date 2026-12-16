<p align="center">
  <img src="docs/screenshots/flash.png" width="100%" alt="Flash Download Manager">
</p>

<p align="center">
  Download files and videos on Windows. Pause a transfer, pick up where you left off, or schedule a whole batch for tonight.
</p>

<h2 align="center"><a href="https://github.com/Abhishekks3003/Flash/releases/download/build-4/Flash-Windows-x64.zip">Download Flash for Windows x64 ↓</a></h2>

<p align="center">
  Windows 10 &amp; 11 · Portable ZIP · 126 MB ·
  <a href="https://github.com/Abhishekks3003/Flash/releases/tag/build-4">Build 4</a> ·
  <a href="https://github.com/Abhishekks3003/Flash/releases/download/build-4/Flash-Windows-x64.zip.sha256">SHA-256</a>
</p>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/downloads-dark.svg">
  <img src="docs/screenshots/downloads-light.svg" width="100%" alt="Flash Downloads dashboard with two active transfers, one paused archive and a PDF waiting in the manual queue.">
</picture>

<p align="center"><sub>Dashboard preview with sample downloads · <a href="docs/screenshots/downloads-light.svg">Light</a> / <a href="docs/screenshots/downloads-dark.svg">Dark</a></sub></p>

**Updating to Build 4?** The playlist detection fix is in extension **1.8.1**. Open **… → Browser setup** in the new copy of Flash, load its `extension` folder in your browser and refresh the video tab. Start a new download so Flash can pick up the current playlist.

## Get started

1. Download **Flash-Windows-x64.zip** from the link above. Choose **Extract All** and keep `DownloadManager.exe`, `AppFiles` and `extension` together in a permanent folder.
2. Open **DownloadManager.exe** and select **Add URL**.
3. Paste a direct file link, choose where to save it and select **Start download**.

The portable ZIP includes yt-dlp, Node.js, FFmpeg and FFprobe. If you see several files on GitHub, the **Source code** archives are for developers. The tiny `.sha256` file lets you verify the ZIP.

> [!IMPORTANT]
> Flash and its browser bridge are unsigned. Windows Smart App Control may block them. Keep security protections enabled if that happens.

## Manage your downloads

| When you want to… | In Flash |
| --- | --- |
| Download several files at once | Run up to **10 downloads** at a time. Filter by status or file type to find a transfer. |
| Finish one file first | Right-click the file and set **Priority → High**. Choose **Auto** to favor transfers close to completion. |
| Leave bandwidth for a call | Open the transfer's **Speed limit** tab and enter the maximum rate in KiB/s. |
| Stop and continue later | Choose **Pause** to keep partial data. After restarting Flash, choose **Resume**. Resuming from the same byte depends on the server. |
| Check a slow transfer | Open **Show details**. Flash adjusts parallel requests as speeds change and can reassign unfinished ranges to faster connections. |
| Recover an expired link | Use **Refresh link** to help Flash find a fresh address for the same file or video quality. |

## Schedule an overnight batch

Choose **… → Batch download**, paste one link per line and select a destination. Leave **Skip links already in Downloads** checked to avoid duplicates. Choose **Add to manual queue**.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/schedule-dark.svg">
  <img src="docs/screenshots/schedule-light.svg" width="100%" alt="Example batch and scheduler dialogs. Three links are queued for 23:00 to 06:00, Monday through Friday.">
</picture>

In **… → Scheduler**, enable the manual queue and choose your days and times. In this example, Flash starts at 23:00 on weeknights and returns unfinished files to the queue at 06:00 the next morning. Files you pause yourself stay paused.

Keep the PC awake and Flash running. Closing the main window leaves Flash in the system tray. To pause or resume an entire batch, right-click any file in it.

## Connect your browser

The optional extension can send eligible file downloads to Flash. On supported video players, use the movable **Download video** button to choose a resolution and see the estimated size when available.

1. In Flash, choose **… → Browser setup** and confirm the connection for your Windows account.
2. Open `brave://extensions`, `chrome://extensions` or `edge://extensions` in your browser.
3. Enable **Developer mode**, choose **Load unpacked** and select the extracted **extension** folder containing `manifest.json`.
4. Refresh open tabs. Download only content you have permission to save.

<details>
<summary><strong>Browser permissions, privacy and removal</strong></summary>

The extension can access HTTP and HTTPS pages, network request metadata, downloads, storage and native messaging. Incognito downloads stay in the browser. Flash stores history under `%LOCALAPPDATA%\DownloadManager`. Keep these files private because links can contain temporary access tokens.

To disconnect, choose **… → Help → Disconnect browsers** in Flash, then remove the extension from your browser.

</details>

## Common questions

<details>
<summary><strong>How do I update Flash or move it to another folder?</strong></summary>

Exit the old copy from the tray, extract the new ZIP into its own folder and open the new copy. Repeat **Browser setup** and load the extension from the new folder. Refresh any open video tabs.

</details>

<details>
<summary><strong>Why does a quality say Unverified?</strong></summary>

The player lists that resolution, but Flash has yet to confirm a matching downloadable stream. Available formats depend on the site and your session.

</details>

<details>
<summary><strong>Why is Flash using only one connection?</strong></summary>

One request may already fill the available bandwidth. Some servers also lack reliable byte-range support. In **Settings → Maximum connections per download**, choose **Auto** or a ceiling of 1, 2, 4, 8, 16 or 32. Changes apply on start or resume. Multiple requests can share a single HTTP/2 connection.

</details>

<details>
<summary><strong>How do I check the ZIP?</strong></summary>

In PowerShell, open the folder containing the ZIP and run

```powershell
Get-FileHash -Algorithm SHA256 .\Flash-Windows-x64.zip
```

Compare the result with the [Build 4 checksum](https://github.com/Abhishekks3003/Flash/releases/download/build-4/Flash-Windows-x64.zip.sha256). A match confirms that your copy matches the release file. It does not verify the publisher's identity.

</details>

<details>
<summary><strong>Build Flash from source and run the tests</strong></summary>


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

</details>
