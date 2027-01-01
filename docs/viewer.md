# Moonlight V+ for PC · View-only and web remote

[简体中文](viewer.zh-CN.md)

The Windows patch checks the official 6.6.4 x64 build, verifies a backup next to the executable, and replaces only Moonlight.exe. Use your existing shortcut, settings and pairings. Close the app before applying or restoring. Restore the original before an upstream update. The stream title ends in Moonlight V+ so the older assistant will not attach twice.

In Settings → Viewer & Web, an unpaired PC shows a four-digit code and UDP port. Open the updated web console on a phone or tablet, discover the computer and enter all four digits, including leading zeros. The code expires after two minutes, three incorrect attempts, successful pairing, regeneration or leaving the page. Existing pairings and web logins continue to work. Use HTTP only on a trusted LAN. The console uses TCP 18796 and UDP 18797 by default. The client prefers UDP 18798.

The installed Windows client imports existing web pairing details on first use. Starting with R5 it saves them and the web-control toggle in `web-remote.dat` in the user's local Moonlight application data directory. Windows protects this file for the current user. Different launchers share it, and an explicit unpair prevents importing stale settings. Portable clients retain their separate profiles.

View-only mode blocks forwarded input. It retains native title-bar actions and the F6–F11 viewer controls. The first overlay menu item toggles viewing and control. The console sends named commands. Input actions require control mode and a focused stream. Clipboard typing also requires local opt-in. The remote page never receives the client's clipboard.

Use the [GitHub Actions workflow](../.github/workflows/viewer-windows.yml) for the Windows client and manager. The job tests installation, repeated application and restoration on an official runtime copy before uploading artifacts.

Both orientations now use the moon-phase layout introduced in 6.6.3 with rounded labels and ModeSeven digits. The original compact switch selects short labels. The web console controls font size, spacing, background transparency and the Windows HDR foreground target (100–4500 nits, default 480). The HDR path requires an active HDR stream and a local HDR output. It caps the target at the reported display peak, or 480 nits if unknown. SDR streams, previews and disabled boost use the standard Qt path. The stream and system brightness stay unchanged.

R8 retains upstream remote invitations, connection tests and per-host stream locks. A local stream password is separate from the web login and device pairing PIN. Windows users can preview and skip official updates. Restore stock before installing the next official build and its matching patch.
