# Download Manager backlog

- [x] **Auto Priority**. Opt in under Priority. With competing transfers,
  boost files with at most 8 MiB or 5% remaining and lower priority at
  256 MiB remaining or more. Use Normal for unknown or estimated totals.
  Manual High, Normal and Low override Auto. New downloads default to Normal.

- [x] **Downloads → Settings → Delete behaviour** (requested 12 December 2026).
  Let users view and change the choice saved by “Remember my choice” even
  when the download list is empty. Offer “Always ask” (default), “Only delete
  entry” and “Also delete file”. Keep this setting in sync with the delete
  dialog and the right-click “Reset delete choice” action.

## Dashboard and popups

- [ ] **Polish Desktop V2 and improve responsiveness.** Keep the approved
  layout. Check scrolling, resizing, hover, selection and popup transitions
  while several transfers update. Profile repaint delays and flicker, then
  refine spacing, typography, icons, focus states and high-DPI rendering.

- [x] **Toolbar and filters**. Fix the incomplete circular arrow on Re-download.
  Keep the search field, filter counts and toolbar labels fully visible at
  different window sizes and Windows display scales.
- [x] **Download dialogs**. Carry the dashboard theme into Add URL, file info,
  progress and completion dialogs. Keep long file names and paths readable
  and align the controls and connection progress bars.
- [x] **Scheduler**. The Scheduler toolbar button sets a daily local time
  window for the Manual queue, including overnight windows. Manually paused
  jobs and interrupted transfers remain paused after restart.
- [x] **Batch and scheduled queue controls**. Right-click a batch member to
  pause or resume its group. Remember batch membership and waiting jobs on
  restart, recheck local time on wake, and skip duplicate links by default.
- [ ] Check both themes, long paths and scaled controls visually at
  100%, 125% and 150%. Check actual scheduled start and stop in the UI.

## Download engine

- [x] **Native video extraction engine**. The extension resolves HTML5
  sources and matching JSON-LD video and audio variants on supported pages.
  Site-specific extraction still uses yt-dlp.
- [x] **Native audio-video muxing**. Combine compatible fragmented MP4
  AVC and AAC tracks by decode time. Other layouts use FFmpeg.
- [x] **HTTP/2 connection management**. Share a WinINet session across
  workers per transfer and request HTTP/2. WinINet handles negotiation,
  connection reuse, multiplexing and fallback.
- [ ] Confirm negotiated HTTP/2 and stream concurrency against a live
  HTTP/2 endpoint. The local transfer tests use HTTP/1.x.
- [x] **Adaptive connection optimization**. Adjust the number of active
  connections using measured throughput, latency and error rates.
- [ ] **Per-connection speed monitoring**. Show each connection's current
  transfer rate in the download details table.
- [x] **Dynamic workload balancing**. Size pending byte ranges by recent
  worker throughput. Let free workers fetch more native media segments
  while earlier pieces finish, then append them in order.
- [x] **Slow connection recovery**. Reopen validated ranges at the next
  byte when other workers are healthy. For native media without a byte
  validator, retry only the incomplete piece before ordered append.
- [x] **Intelligent segment splitting**. Extend end-of-download splitting
  to let faster connections take over unfinished ranges from slow ones
  earlier in the transfer, without gaps or duplicate writes.
- [x] **Automatic network recovery**. Retry native transfers after temporary
  network outages with backoff. Verify the source before resuming. Keep
  manual pauses and transfers interrupted by a PC restart on manual resume.

## Download issues

- [x] **Refresh expired links on Re-download across supported sites**
  (reported 12 December 2026). Cover files and media, including the Instagram
  Story that failed at 0 B with “Instagram media unavailable”. The exact
  cause of that failure is unconfirmed.
  - Keep the original source page or stable link, item ID and selected
    quality separately from the temporary download URL when available.
  - Reuse working direct links. If a temporary link expires, request a fresh
    link for the same item and quality from the original source and retry once.
  - If the item or quality cannot be matched, ask the user to reopen the
    source or provide a new link. Never silently substitute a different file.
    Distinguish sign-in requirements, removed content and expired links when
    the site provides enough information.
- [x] Local Re-download fixtures cover a redirect, an expired media URL
  with a replacement signature, a missing source and partial-file guards.
- [ ] Test Instagram Story photo and video downloads in Brave. Check that the
  button appears, the correct Story downloads and the saved file opens.
- [ ] Re-test the reported Instagram Story re-download failure and Refresh
  link UI with an expired media URL.
