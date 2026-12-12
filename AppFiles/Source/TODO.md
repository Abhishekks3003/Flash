# Download Manager backlog

- [ ] **Auto Priority** (requested 12 December 2026). Add an Auto mode that
  chooses and adjusts each download's priority automatically. Keep the manual
  High, Normal and Low controls so users can override Auto for individual files.
  Decide the selection rules before implementation. The current default is
  Normal, and only bandwidth sharing adapts automatically.

- [ ] **Settings → Downloads → Delete behaviour** (requested 12 December 2026).
  Let users view and change the choice saved by “Remember my choice” even
  when the download list is empty. Offer “Always ask” (default), “Only delete
  entry” and “Also delete file”. Keep this setting in sync with the delete
  dialog and the right-click “Reset delete choice” action.

## Dashboard and popups

- [ ] **Toolbar and filters**. Fix the incomplete circular arrow on Re-download.
  Keep the search field, filter counts and toolbar labels fully visible at
  different window sizes and Windows display scales.
- [ ] **Download dialogs**. Carry the dashboard theme into Add URL, file info,
  progress and completion dialogs. Keep long file names and paths readable
  and align the controls and connection progress bars.
- [ ] **Scheduler**. Add a toolbar action for scheduling queue start and stop
  times. Keep paused and interrupted downloads manual unless the user
  explicitly schedules them.

## Download issues

- [ ] **Refresh expired links on Re-download across supported sites**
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
