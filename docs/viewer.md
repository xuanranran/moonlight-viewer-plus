# Moonlight V+ for PC · View-only and web remote

[简体中文](viewer.zh-CN.md)

The Windows patch checks the official 6.6.3 x64 build, verifies a backup next to the executable, and replaces only Moonlight.exe. Use your existing shortcut, settings and pairings. Close the app before applying or restoring. Restore the original before an upstream update. The stream title ends in Moonlight V+ so the older assistant will not attach twice.

In Settings → Viewer & Web, an unpaired PC shows a four-digit code and UDP port. Open the updated web console on a phone or tablet, discover the computer and enter all four digits, including leading zeros. The code expires after two minutes, three incorrect attempts, successful pairing, regeneration or leaving the page. Existing pairings and web logins continue to work. Use HTTP only on a trusted LAN. The console uses TCP 18796 and UDP 18797 by default. The client prefers UDP 18798.

The installed Windows client imports existing web pairing details on first use. Starting with R5 it saves them and the web-control toggle in `web-remote.dat` in the user's local Moonlight application data directory. Windows protects this file for the current user. Different launchers share it, and an explicit unpair prevents importing stale settings. Portable clients retain their separate profiles.

View-only mode blocks forwarded input. It retains native title-bar actions and the F6–F11 viewer controls. The first overlay menu item toggles viewing and control. The console sends named commands. Input actions require control mode and a focused stream. Clipboard typing also requires local opt-in. The remote page never receives the client's clipboard.

Use the [GitHub Actions workflow](../.github/workflows/viewer-windows.yml) for the Windows client and manager. The job tests installation, repeated application and restoration on an official runtime copy before uploading artifacts.

The compact horizontal bar retains fixed columns, the rounded labels and Windows HDR presentation. Full and vertical views use the 6.6.3 grouped layout. The web console can adjust the font size, spacing and background transparency in either layout.
