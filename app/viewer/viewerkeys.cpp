#include "viewerkeys.h"

#ifdef _WIN32
#include <windows.h>
namespace {
LRESULT CALLBACK dispatch(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_HOTKEY) {
        auto* keys = reinterpret_cast<ViewerKeys*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (keys && w >= 6 && w <= 11 && HIWORD(l) == VK_F6 + w - 6)
            keys->push(static_cast<int>(w));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
}
#endif

bool ViewerKeys::acquire()
{
    release();
#ifdef _WIN32
    WNDCLASSW cls{};
    cls.lpfnWndProc = dispatch;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"MoonlightViewerLocalShortcuts";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    HWND hwnd = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                cls.hInstance, nullptr);
    if (!hwnd)
        return false;
    m_Handle = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    bool all = true;
    for (int n = 6; n <= 11; ++n) {
        const bool ok = RegisterHotKey(hwnd, n, MOD_NOREPEAT, VK_F6 + n - 6) != 0;
        m_Registered[n - 6] = ok;
        all &= ok;
    }
    return all;
#else
    // On other platforms use foreground SDL keys only.
    return true;
#endif
}
void ViewerKeys::release()
{
#ifdef _WIN32
    if (m_Handle) {
        HWND hwnd = static_cast<HWND>(m_Handle);
        for (int n = 6; n <= 11; ++n)
            if (registered(n))
                UnregisterHotKey(hwnd, n);
        DestroyWindow(hwnd);
    }
#endif
    m_Handle = nullptr;
    m_Registered.fill(false);
    m_Events.clear();
}
bool ViewerKeys::registered(int n) const
{
    return n >= 6 && n <= 11 && m_Registered[n - 6];
}
void ViewerKeys::push(int n)
{
    if (n >= 6 && n <= 11 && m_Events.size() < 8)
        m_Events.push_back(n);
}
int ViewerKeys::take()
{
    if (m_Events.empty())
        return 0;
    int n = m_Events.front();
    m_Events.pop_front();
    return n;
}
const char* ViewerKeys::action(int n)
{
    static const char* const actions[] = { "disconnect", "display.info", "mode",
                                           "pin",        "stats",        "full" };
    return n >= 6 && n <= 11 ? actions[n - 6] : nullptr;
}
