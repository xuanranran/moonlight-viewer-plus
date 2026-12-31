#include "streaming/session.h"
#include "streaming/video/overlaystatsbar.h"
#include "streaming/clipboardhelperclient.h"
#include "viewerconsole.h"
#include "viewerinput.h"
#include "backend/nvhttp.h"

#include <QFutureWatcher>
#include <QJsonObject>
#include <QSettings>
#include <QtConcurrent/QtConcurrentRun>
#ifdef Q_OS_WIN32
#include <windows.h>
#include <SDL_syswm.h>
#endif

namespace {
QString displaySetting(const QString& id)
{
    return QStringLiteral("viewer/displays/") + QString::fromLatin1(id.toUtf8().toHex());
}

bool pointerOverVideo(SDL_Window* window, const SdlInputHandler& input)
{
    if (SDL_GetMouseFocus() != window)
        return false;
    SDL_Point point{};
    int width, height;
#ifdef Q_OS_WIN32
    // SDL can retain mouse focus while the native frame is being dragged.
    // Use client coordinates so the title bar, caption buttons, resize border
    // and other windows never inherit the viewer cursor timeout.
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WINDOWS)
        return false;
    const HWND hwnd = info.info.win.window;
    RECT client{};
    POINT cursor{};
    if (!GetCursorPos(&cursor) || WindowFromPoint(cursor) != hwnd ||
        !GetClientRect(hwnd, &client) || !ScreenToClient(hwnd, &cursor) ||
        !PtInRect(&client, cursor))
        return false;
    point = { int(cursor.x), int(cursor.y) };
    width = client.right;
    height = client.bottom;
#else
    SDL_GetMouseState(&point.x, &point.y);
    SDL_GetWindowSize(window, &width, &height);
#endif
    if (width <= 0 || height <= 0)
        return false;
    const SDL_Rect video = input.getVideoRegion(width, height);
    return SDL_PointInRect(&point, &video) == SDL_TRUE;
}
}

void Session::startViewer()
{
    auto& bridge = ViewerConsole::instance();
    m_ViewerStarted = true;
    m_ViewerMetrics.store(bridge.enabled());
    bridge.attach(m_Computer->name);
    connect(&bridge, &ViewerConsole::preferencesChanged, this,
            [this] { m_ViewerLayoutDirty = true; });
    const int count = QSettings().value(displaySetting(m_Computer->uuid), 0).toInt();
    if (count >= 1 && count <= 12) {
        m_ViewerDetection = "manual";
        m_ViewerDisplayCount = count;
    } else if (bridge.enabled())
        refreshViewerDisplays();
    if (ViewerInput::watching()) {
        m_InputHandler->setCaptureActive(false);
        SDL_ShowCursor(SDL_ENABLE);
        m_ViewerMouseTicks = SDL_GetTicks();
        m_MenuPanel->updateViewing(true);
        const bool all = m_ViewerKeys.acquire();
        showStreamingToast(all ? tr("View only · F8 to resume control")
                               : tr("View only · Some shortcuts are in use. Use the overlay menu."),
                           3500);
    }
    publishViewerState();
}
void Session::stopViewer()
{
    m_ViewerStarted = false;
    m_ViewerMetrics.store(false);
    ++m_ViewerQuery;
    m_ViewerKeys.release();
    ViewerConsole::instance().detach();
    if (m_ViewerMouseHidden)
        SDL_ShowCursor(SDL_ENABLE);
}

void Session::refreshViewerDisplays()
{
    if (m_ViewerDetection == "checking" || !m_Computer || !m_ViewerStarted)
        return;
    NvAddress address;
    uint16_t port;
    QSslCertificate cert;
    QString uuid;
    {
        QReadLocker lock(&m_Computer->lock);
        address = m_Computer->activeAddress;
        port = m_Computer->activeHttpsPort;
        cert = m_Computer->serverCert;
        uuid = m_Computer->uuid;
    }
    m_ViewerLastDisplayQuery = SDL_GetTicks();
    if (address.isNull() || !port || cert.isNull()) {
        m_ViewerDetection = "fallback";
        return;
    }
    m_ViewerDetection = "checking";
    auto* watcher = new QFutureWatcher<int>(this);
    connect(watcher, &QFutureWatcher<int>::finished, this,
            [this, watcher, generation = ++m_ViewerQuery] {
                watcher->deleteLater();
                if (!m_ViewerStarted || generation != m_ViewerQuery)
                    return;
                const int count = watcher->result();
                m_ViewerDetection = count > 0 ? "found" : "fallback";
                if (count > 0)
                    m_ViewerDisplayCount = qMin(count, 12);
                if (m_ViewerShowDisplayCount) {
                    m_ViewerShowDisplayCount = false;
                    showStreamingToast(count > 0 ? tr("Remote displays · %1").arg(count)
                                                 : tr("The host did not return a display list."));
                }
                publishViewerState();
            });
    watcher->setFuture(QtConcurrent::run([address, port, cert, uuid] {
        NvHTTP http(address, port, cert, true, nullptr, uuid);
        return int(http.getDisplays().size());
    }));
}

void Session::setViewerMode(bool watch)
{
    if (!m_ViewerStarted || watch == ViewerInput::watching() || isReconnecting() ||
        m_ConnectionInterrupted)
        return;
    m_WasCapturedBeforeMenu = false;
    m_DeferCaptureRestore = false;
    if (watch) {
        m_ViewerHeldKeys.reset();
        m_ViewerHeldButtons = 0;
        m_InputHandler->prepareForViewing();
        ViewerInput::setWatching(true);
        m_PendingMicToggle = false;
        stopMicrophone();
        stopRemoteUsb();
#ifndef STEAM_LINK
        stopClipboardHelper();
#endif
        m_ViewerMouseTicks = SDL_GetTicks();
        const bool all = m_ViewerKeys.acquire();
        showStreamingToast(
            all ? tr("View only · F8 to resume control")
                : tr("View only · Some shortcuts are in use. Use the overlay menu."));
    } else {
        m_ViewerKeys.release();
        // A key held across the transition belongs to the local viewer until
        // its next release. Include queued events that SDL already pumped.
        int keyCount = 0;
        const Uint8* pressed = SDL_GetKeyboardState(&keyCount);
        for (int i = 1; i < keyCount && i < SDL_NUM_SCANCODES; ++i) {
            if (pressed[i])
                m_ViewerHeldKeys.set(i);
        }
        m_ViewerHeldButtons |= SDL_GetMouseState(nullptr, nullptr);
        // Do not pass queued input from the previous mode into the new one.
        SDL_FlushEvents(SDL_KEYDOWN, SDL_TEXTINPUT);
        SDL_FlushEvents(SDL_MOUSEMOTION, SDL_MOUSEWHEEL);
        SDL_FlushEvents(SDL_FINGERDOWN, SDL_FINGERMOTION);
        SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERBUTTONUP);
#if SDL_VERSION_ATLEAST(2, 0, 14)
        SDL_FlushEvents(SDL_CONTROLLERTOUCHPADDOWN, SDL_CONTROLLERSENSORUPDATE);
#endif
        m_ViewerMouseHidden = false;
        SDL_ShowCursor(SDL_ENABLE);
        ViewerInput::setWatching(false);
        if (m_InputHandler->hasConnectedGamepads())
            m_InputHandler->notifyHostOfConnectedGamepads();
        // Restore normal capture only for an active client window.
        if (m_MenuPanel && (m_MenuPanel->isMenuVisible() || m_MenuPanel->isClosing()))
            m_WasCapturedBeforeMenu = true;
        else if (isStreamingWindowFocused())
            m_InputHandler->setCaptureActive(true, false);
#ifndef STEAM_LINK
        if (!m_ClipboardHelper) {
            auto* helper = new ClipboardHelperClient(m_Computer, this);
            {
                std::lock_guard<std::mutex> lock(m_ClipboardHelperMutex);
                m_ClipboardHelper = helper;
            }
            helper->start();
            helper->updateHostContext();
        }
#endif
        showStreamingToast(tr("Control resumed · View-only shortcuts released"));
    }
    m_MenuPanel->updateViewing(watch);
    updateRemoteUsbMenuState();
    publishViewerState();
}

void Session::publishViewerState()
{
    if (!m_ViewerStarted)
        return;
    const auto mouseMode = m_InputHandler->getMouseMode();
    const bool absolute = StreamingPreferences::isAbsoluteMouseMode(mouseMode);
    QJsonArray direct{
        "window.minimize", "window.restore",   "audio.mute",      "menu.toggle",
        "stats.compact",   "mouse.mode",       "cursor.toggle",   "mouse.capture",
        "pointer.lock",    "keyboard.capture", "clipboard.paste", "disconnect.exit"
    };
    ViewerConsole::instance().update(
        { { "watch", ViewerInput::watching() },
          { "top", m_ViewerPinned },
          { "fullscreen", isStreamingWindowFullscreen() },
          { "stats", m_PerfStatsBarRequested.load() },
          { "hdrActiveNits", m_PerfStatsBar ? m_PerfStatsBar->activeHdrNits() : 0 },
          { "count", m_ViewerDisplayCount },
          { "last", 0 },
          { "detection", m_ViewerDetection },
          { "direct", direct },
          { "focused", isStreamingWindowFocused() },
          { "mouseCaptured", m_InputHandler->isCaptureActive() },
          { "absoluteMouse", absolute },
          { "localCursor", mouseMode == StreamingPreferences::MM_ABSOLUTE_LOCAL },
          { "pointerLocked", absolute && m_InputHandler->pointerRegionLocked() },
          { "keyboardCaptured", m_InputHandler->isSystemKeyCaptureActive() },
          { "pasteAllowed", ViewerConsole::instance().allowPaste() },
          { "viewSwitch", false },
          { "muted", m_AudioMuted.load() },
          { "minimized", isStreamingWindowMinimized() } });
}
bool Session::viewerCommand(const QString& action, int value)
{
    if (!m_ViewerStarted || !m_Window || !m_InputHandler || isReconnecting() ||
        m_ConnectionInterrupted || m_ViewerDisconnect)
        return false;
    if (action == "mode")
        setViewerMode(!ViewerInput::watching());
    else if (action == "full") {
        const bool before = isStreamingWindowFullscreen();
        toggleFullscreen();
        if (before == isStreamingWindowFullscreen())
            return false;
    } else if (action == "stats") {
        togglePerfStatsOverlay();
        if (m_PerfStatsBarRequested.load() && !isStreamingWindowFocused()) {
            if (isStreamingWindowMinimized())
                SDL_RestoreWindow(m_Window);
            SDL_RaiseWindow(m_Window);
        }
    } else if (action == "stats.compact")
        dispatchQtMenuAction(OverlayMenuPanel::MenuAction::ToggleStatsCompact);
    else if (action == "disconnect" || action == "disconnect.exit") {
        m_ViewerDisconnect = true;
        SDL_Event quit = {};
        quit.type = SDL_QUIT;
        if (SDL_PushEvent(&quit) != 1) {
            m_ViewerDisconnect = false;
            return false;
        }
        // Exiting the viewer must not request termination of the host app.
        if (action == "disconnect.exit")
            setShouldExit(false);
    } else if (action == "pin") {
#if SDL_VERSION_ATLEAST(2, 0, 16)
        SDL_SetWindowAlwaysOnTop(m_Window, m_ViewerPinned ? SDL_FALSE : SDL_TRUE);
        bool pinned = (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_ALWAYS_ON_TOP) != 0;
        if (pinned == m_ViewerPinned)
            return false;
        m_ViewerPinned = pinned;
#else
        return false;
#endif
    } else if (action == "display.info") {
        // Sunshine's keyboard-based switch is unsafe in a watched session.
        // F7 refreshes the native list only. No host key or reconnect is sent.
        if (m_ViewerDetection == "manual") {
            showStreamingToast(
                tr("Remote displays · Manually set to %1").arg(m_ViewerDisplayCount));
        } else {
            refreshViewerDisplays();
            m_ViewerShowDisplayCount = m_ViewerDetection == "checking";
            showStreamingToast(m_ViewerShowDisplayCount
                                   ? tr("Checking remote displays…")
                                   : tr("The host did not return a display list."));
        }
    } else if (action == "count") {
        if (value < 0 || value > 12)
            return false;
        QSettings().setValue(displaySetting(m_Computer->uuid), value);
        if (value > 0) {
            ++m_ViewerQuery;
            m_ViewerShowDisplayCount = false;
            m_ViewerDetection = "manual";
            m_ViewerDisplayCount = value;
        } else
            refreshViewerDisplays();
    } else if (action == "window.minimize")
        minimizeStreamingWindow();
    else if (action == "window.restore") {
        SDL_RestoreWindow(m_Window);
        SDL_RaiseWindow(m_Window);
    } else if (action == "audio.mute")
        setAudioMuted(!m_AudioMuted.load());
    else if (action == "menu.toggle") {
        if (!m_MenuPanel ||
            m_Preferences->overlayMenuPosition == StreamingPreferences::OMP_DISABLED)
            return false;
        toggleQtOverlayMenu();
    } else if (ViewerInput::watching() || !isStreamingWindowFocused() ||
               isStreamingWindowMinimized() ||
               (m_MenuPanel && (m_MenuPanel->isMenuVisible() || m_MenuPanel->isClosing()))) {
        return false;
    } else if (action == "mouse.capture") {
        const bool before = m_InputHandler->isCaptureActive();
        m_InputHandler->performSpecialKeyCombo(SdlInputHandler::KeyComboUngrabInput);
        if (before == m_InputHandler->isCaptureActive())
            return false;
    } else if (action == "mouse.mode")
        m_InputHandler->performSpecialKeyCombo(SdlInputHandler::KeyComboToggleMouseMode);
    else if (action == "cursor.toggle" &&
             StreamingPreferences::isAbsoluteMouseMode(m_InputHandler->getMouseMode()))
        m_InputHandler->performSpecialKeyCombo(SdlInputHandler::KeyComboToggleCursorHide);
    else if (action == "pointer.lock" &&
             StreamingPreferences::isAbsoluteMouseMode(m_InputHandler->getMouseMode()) &&
             m_InputHandler->isCaptureActive())
        m_InputHandler->performSpecialKeyCombo(SdlInputHandler::KeyComboTogglePointerRegionLock);
    else if (action == "keyboard.capture" && m_InputHandler->isCaptureActive()) {
        const bool before = m_InputHandler->isSystemKeyCaptureActive();
        m_InputHandler->performSpecialKeyCombo(SdlInputHandler::KeyComboToggleKeyboardGrab);
        if (before == m_InputHandler->isSystemKeyCaptureActive())
            return false;
    } else if (action == "clipboard.paste" && ViewerConsole::instance().allowPaste()) {
        // The web console never receives clipboard contents or a free-form input channel.
        return m_InputHandler->pasteClipboardText();
    } else
        return false;
    publishViewerState();
    return true;
}
void Session::pollViewer()
{
    auto& bridge = ViewerConsole::instance();
    const auto now = SDL_GetTicks();
    if ((bridge.enabled() || m_ViewerDetection == "checking") && now - m_ViewerLastPump >= 32) {
        m_ViewerLastPump = now;
        publishViewerState();
        processQtOverlayEvents();
    }
    while (int n = m_ViewerKeys.take()) {
        if (ViewerInput::watching()) {
            if (n == 8)
                m_ViewerHeldKeys.set(SDL_SCANCODE_F8);
            // An already enabled bar disappears when the stream is behind
            // another app. A physical F10 should reveal it in that case.
            // The remote toggle always follows its reported on/off state.
            if (n == 10 && !isStreamingWindowFocused() && m_PerfStatsBarRequested.load()) {
                viewerCommand("window.restore");
                continue;
            }
            viewerCommand(QString::fromLatin1(ViewerKeys::action(n)));
        }
    }
    if (bridge.pending()) {
        publishViewerState();
        bridge.dispatch(
            [this](const QString& action, int value) { return viewerCommand(action, value); });
    }
    if (m_ViewerLayoutDirty) {
        m_ViewerLayoutDirty = false;
        applyPerfStatsPreferences();
    }
    if (bridge.enabled() && m_ViewerDetection != "manual" &&
        now - m_ViewerLastDisplayQuery >= 60000 && !isReconnecting())
        refreshViewerDisplays();
    if (ViewerInput::watching()) {
        const bool hide = bridge.delay() > 0 && !m_MenuPanel->isMenuVisible() &&
                          SDL_GetTicks() - m_ViewerMouseTicks >= Uint32(bridge.delay()) * 1000 &&
                          pointerOverVideo(m_Window, *m_InputHandler);
        if (hide != m_ViewerMouseHidden) {
            SDL_ShowCursor(hide ? SDL_DISABLE : SDL_ENABLE);
            m_ViewerMouseHidden = hide;
        }
    }
}

bool Session::handleViewerEvent(SDL_Event& event)
{
    const bool watching = ViewerInput::watching();
    if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
        const int code = int(event.key.keysym.scancode);
        if (code > 0 && code < SDL_NUM_SCANCODES) {
            if (watching) {
                m_ViewerHeldKeys.set(code, event.type == SDL_KEYDOWN);
            } else if (m_ViewerHeldKeys.test(code)) {
                if (event.key.repeat)
                    return true;
                m_ViewerHeldKeys.reset(code);
                if (event.type == SDL_KEYUP)
                    return true;
            }
        }
        if (!watching && m_ViewerHeldKeys.any()) {
            // SDL includes modifiers even if their key-down was filtered.
            static const SDL_Keymod mods[] = { KMOD_LCTRL, KMOD_LSHIFT, KMOD_LALT, KMOD_LGUI,
                                               KMOD_RCTRL, KMOD_RSHIFT, KMOD_RALT, KMOD_RGUI };
            for (int i = 0; i < 8; ++i)
                if (m_ViewerHeldKeys.test(SDL_SCANCODE_LCTRL + i))
                    event.key.keysym.mod &= ~mods[i];
        }
    }
    if ((event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) &&
        event.button.button >= 1 && event.button.button <= 32) {
        const Uint32 mask = Uint32(1) << (event.button.button - 1);
        const bool held = (m_ViewerHeldButtons & mask) != 0;
        m_ViewerHeldButtons &= ~mask;
        if (watching && event.type == SDL_MOUSEBUTTONDOWN)
            m_ViewerHeldButtons |= mask;
        if (!watching && held && event.type == SDL_MOUSEBUTTONUP)
            return true;
    }
    if (!watching)
        return false;
    switch (event.type) {
    case SDL_KEYDOWN:
    case SDL_KEYUP: {
        const int n = int(event.key.keysym.scancode) - int(SDL_SCANCODE_F6) + 6;
        if (event.type == SDL_KEYDOWN && !event.key.repeat) {
            if (n >= 6 && n <= 11 && !m_ViewerKeys.registered(n) &&
                !(event.key.keysym.mod & (KMOD_CTRL | KMOD_SHIFT | KMOD_ALT | KMOD_GUI)))
                m_ViewerKeys.push(n);
            if (event.key.keysym.scancode == SDL_SCANCODE_O && (event.key.keysym.mod & KMOD_CTRL) &&
                (event.key.keysym.mod & KMOD_SHIFT) && (event.key.keysym.mod & KMOD_ALT))
                toggleQtOverlayMenu();
        }
        // Leave local navigation to the existing menu handler.
        return !(m_MenuPanel && m_MenuPanel->isMenuVisible() &&
                 (event.key.keysym.sym == SDLK_ESCAPE || event.key.keysym.sym == SDLK_BACKSPACE ||
                  event.key.keysym.sym == SDLK_RETURN || event.key.keysym.sym == SDLK_KP_ENTER ||
                  event.key.keysym.sym == SDLK_UP || event.key.keysym.sym == SDLK_DOWN ||
                  event.key.keysym.sym == SDLK_LEFT || event.key.keysym.sym == SDLK_RIGHT));
    }
    case SDL_WINDOWEVENT:
        // Leave all system window actions to SDL and the operating system.
        if (event.window.windowID != SDL_GetWindowID(m_Window))
            return false;
        if (event.window.event == SDL_WINDOWEVENT_CLOSE)
            m_ViewerDisconnect = true;
        if (event.window.event != SDL_WINDOWEVENT_ENTER &&
            event.window.event != SDL_WINDOWEVENT_LEAVE &&
            event.window.event != SDL_WINDOWEVENT_FOCUS_LOST &&
            event.window.event != SDL_WINDOWEVENT_MINIMIZED &&
            event.window.event != SDL_WINDOWEVENT_RESTORED &&
            event.window.event != SDL_WINDOWEVENT_MAXIMIZED &&
            event.window.event != SDL_WINDOWEVENT_SIZE_CHANGED &&
            event.window.event != SDL_WINDOWEVENT_MOVED)
            return false;
        [[fallthrough]];
    case SDL_MOUSEMOTION:
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        m_ViewerMouseTicks = SDL_GetTicks();
        if (m_ViewerMouseHidden) {
            SDL_ShowCursor(SDL_ENABLE);
            m_ViewerMouseHidden = false;
        }
        return false; // Local hover targets still need to work.
    case SDL_TEXTINPUT:
    case SDL_TEXTEDITING:
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP:
    case SDL_CONTROLLERAXISMOTION:
    case SDL_FINGERDOWN:
    case SDL_FINGERUP:
    case SDL_FINGERMOTION:
    case SDL_MOUSEWHEEL:
#if SDL_VERSION_ATLEAST(2, 0, 14)
    case SDL_CONTROLLERSENSORUPDATE:
    case SDL_CONTROLLERTOUCHPADDOWN:
    case SDL_CONTROLLERTOUCHPADMOTION:
    case SDL_CONTROLLERTOUCHPADUP:
#endif
        return true;
    default:
        return false;
    }
}
