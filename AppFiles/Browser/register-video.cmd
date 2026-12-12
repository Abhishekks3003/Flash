@echo off
setlocal
for %%K in ("Google\Chrome" "Microsoft\Edge" "BraveSoftware\Brave-Browser") do (
  reg add "HKCU\Software\%%~K\NativeMessagingHosts\local.download_manager.video" /ve /t REG_SZ /d "%~dp0video-host.json" /f || exit /b 1
)

