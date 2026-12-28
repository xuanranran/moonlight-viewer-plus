# Viewer+ for Windows

[简体中文](viewer.zh-CN.md)

Viewer+ is based on Moonlight V+ 6.6.2. The portable Windows x64 client uses its own settings and pairings. Extract the whole folder into a writable location, start `MoonlightViewerPlus.exe` and pair with your Sunshine host. The web console is optional.

## Watch a stream

Open **Settings → Viewer & Web**. New streams start in view-only mode by default. Right-click an app to set an override for its host.

The client blocks forwarding keyboard, mouse, touch, stylus and controller input and pauses clipboard, microphone and USB forwarding. When leaving control mode, it releases held input. The Windows title bar still handles moving, resizing, minimizing, maximizing, restoring and closing the window. Closing a watched stream does not request that the host application quit. The pointer hides after 10 idle seconds over video and reappears on movement. Set the timeout to zero to keep it visible.

| Shortcut while watching | Action |
| --- | --- |
| F6 | Disconnect this stream |
| F7 | Check the remote display count or show the manual count |
| F8 | Resume control and release F6–F11 |
| F9 | Toggle always-on-top |
| F10 | Toggle statistics or bring the window forward if statistics are already enabled in the background |
| F11 | Switch between fullscreen and windowed mode |

Windows global shortcuts are registered during viewing only. If another program owns a shortcut, the client can use it only when the window receives the corresponding key event. After resuming control, the upstream shortcuts work as usual. The first item in the overlay menu switches between **View only** and **Resume control**. Quick Actions and the web console also retain their existing controls.

The horizontal statistics strip uses fixed columns, rounded labels and mint values. The default compact Chinese layout measures 1034 × 36 physical pixels and shrinks proportionally in narrow windows. On Windows, the strip uses bright scRGB text when both the current stream and the display are in HDR mode. The settings preview follows the font size, spacing and background transparency chosen in the web console.

## Connect a console

1. Start Moonlight Web Console in normal mode and sign in. Generate a single-use pairing code under device management.
2. In **Settings → Viewer & Web**, enter the console address and pairing code. For a local test, use `http://127.0.0.1:18796`. To use a phone, bind the console to the chosen private IPv4 address and use that address on both devices.
3. Select **Pair** and add the client from the discovery list in your browser. Discovery uses UDP 18797 when available. The client shows the bound port.
4. Choose the computer and stream. You can switch modes, pin, minimize or restore the window, change fullscreen, audio and statistics, or disconnect. Font size, spacing, background transparency and pointer delay are saved on the client.

The client polls the console for named commands. Each stream has a fresh session ID. The console can restore control. Use HTTP only on a trusted network and keep it off the public internet. Windows protects the stored device credential with DPAPI for the current user. Disable web control to pause, or unpair to remove the local credential.

Each client instance supports one live session. The display count depends on host support and can be set manually from 1 to 12. Select a display before starting a stream. Viewer+ does not simulate keys to switch monitors. Upstream auto-updates are disabled to keep them from replacing this build.

## Build

Use an x64 Visual Studio 2022 developer PowerShell with the Windows SDK, Python and the upstream Qt 6.12.1 MSVC x64 kit. Prefer paths without spaces. Adjust the Qt location as needed.

```powershell
git submodule update --init --recursive
.\setup-deps.ps1 -Architecture x64
.\scripts\build-viewer.ps1 -QtDir C:\Qt\6.12.1\msvc2022_64
```

The default output is `build/portable-viewer-x64/MoonlightViewerPlus.exe`. Use `-OutputDir` for a fresh output folder. Keep private settings and credentials out of shared builds. Viewer+ uses English source strings. After editing the Simplified or Traditional Chinese Qt translation files in `app/languages`, regenerate their matching `.qm` resources with `lrelease`.
