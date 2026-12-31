#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "winstatssurface.h"
#include "statscolor.h"
#include <QVector>
#include <qfloat16.h>

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {
bool hdrOutput(IDXGIOutput6* output, DXGI_OUTPUT_DESC1& desc)
{
    return output && SUCCEEDED(output->GetDesc1(&desc)) &&
           desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
}

} // namespace

struct WinStatsSurface::Surface
{
    HWND hwnd = nullptr;
    HMONITOR display = nullptr;
    QSize size;
    ComPtr<IDXGIOutput6> output;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<IDCompositionDevice> compositor;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    QVector<qfloat16> pixels;

    ~Surface()
    {
        if (hwnd)
            DestroyWindow(hwnd);
    }

    bool createWindow()
    {
        const DWORD flags = WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
                            WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP;
        hwnd = CreateWindowExW(flags, L"STATIC", L"Moonlight V+ Stats", WS_POPUP | WS_DISABLED,
                               0, 0, size.width(), size.height(), nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
        return hwnd != nullptr;
    }

    bool initHdr()
    {
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
            return false;
        for (UINT i = 0; !device; ++i) {
            ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(factory->EnumAdapters1(i, &adapter)))
                return false;
            for (UINT j = 0;; ++j) {
                ComPtr<IDXGIOutput> port;
                if (FAILED(adapter->EnumOutputs(j, &port)))
                    break;
                DXGI_OUTPUT_DESC desc{};
                if (FAILED(port->GetDesc(&desc)) || desc.Monitor != display)
                    continue;
                DXGI_OUTPUT_DESC1 info{};
                if (FAILED(port.As(&output)) || !hdrOutput(output.Get(), info))
                    return false;
                if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                             D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                             D3D11_SDK_VERSION, &device, nullptr, &context)))
                    return false;
                break;
            }
        }
        DXGI_SWAP_CHAIN_DESC1 config{};
        config.Width = size.width();
        config.Height = size.height();
        config.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        config.SampleDesc.Count = 1;
        config.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        config.BufferCount = 2;
        config.Scaling = DXGI_SCALING_STRETCH;
        config.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        config.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        ComPtr<IDXGISwapChain3> colorChain;
        ComPtr<IDXGIDevice> dxgi;
        if (FAILED(
                factory->CreateSwapChainForComposition(device.Get(), &config, nullptr, &chain)) ||
            FAILED(chain.As(&colorChain)) ||
            FAILED(colorChain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709)) ||
            FAILED(device.As(&dxgi)) ||
            FAILED(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&compositor))) ||
            !createWindow() || !SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA))
            return false;
        return SUCCEEDED(compositor->CreateTargetForHwnd(hwnd, TRUE, &target)) &&
               SUCCEEDED(compositor->CreateVisual(&visual)) &&
               SUCCEEDED(visual->SetContent(chain.Get())) &&
               SUCCEEDED(target->SetRoot(visual.Get())) && SUCCEEDED(compositor->Commit());
    }

    int draw(const QImage& panel, const QImage& foreground, QPoint origin, int requested,
             float whiteNits)
    {
        DXGI_OUTPUT_DESC1 info{};
        if (!hdrOutput(output.Get(), info))
            return 0;
        const int targetNits = StatsColor::effectiveNits(requested, info.MaxLuminance);
        StatsColor::composite(panel, foreground, targetNits, whiteNits, pixels);
        ComPtr<ID3D11Texture2D> back;
        if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))))
            return 0;
        context->UpdateSubresource(back.Get(), 0, nullptr, pixels.constData(), size.width() * 8, 0);
        if (FAILED(chain->Present(0, 0)))
            return 0;
        RECT old{};
        if (!IsWindowVisible(hwnd) || !GetWindowRect(hwnd, &old) || old.left != origin.x() ||
            old.top != origin.y()) {
            if (!SetWindowPos(hwnd, HWND_TOPMOST, origin.x(), origin.y(), size.width(),
                              size.height(), SWP_SHOWWINDOW | SWP_NOACTIVATE))
                return 0;
        }
        return targetNits;
    }
};

WinStatsSurface::WinStatsSurface() = default;
WinStatsSurface::~WinStatsSurface() = default;

void WinStatsSurface::hide()
{
    if (m_Surface && m_Surface->hwnd && IsWindowVisible(m_Surface->hwnd))
        ShowWindow(m_Surface->hwnd, SW_HIDE);
}

bool WinStatsSurface::moveTo(QPoint origin)
{
    if (!m_Surface || !m_Surface->hwnd || !IsWindowVisible(m_Surface->hwnd))
        return false;
    const POINT middle{ origin.x() + m_Surface->size.width() / 2,
                        origin.y() + m_Surface->size.height() / 2 };
    if (MonitorFromPoint(middle, MONITOR_DEFAULTTONEAREST) != m_Surface->display)
        return false;
    return SetWindowPos(m_Surface->hwnd, nullptr, origin.x(), origin.y(), 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE) != FALSE;
}

int WinStatsSurface::present(const QImage& panel, const QImage& foreground, QPoint origin,
                             int targetNits, float sdrWhiteNits)
{
    if (panel.isNull() || panel.size() != foreground.size() ||
        panel.format() != QImage::Format_ARGB32_Premultiplied ||
        foreground.format() != QImage::Format_ARGB32_Premultiplied) {
        hide();
        return 0;
    }
    const POINT middle{ origin.x() + panel.width() / 2, origin.y() + panel.height() / 2 };
    HMONITOR monitor = MonitorFromPoint(middle, MONITOR_DEFAULTTONEAREST);
    const auto now = GetTickCount64();
    if (!monitor || (m_RetryMonitor == monitor && now < m_RetryAfter)) {
        hide();
        return 0;
    }
    if (!m_Surface || m_Surface->size != panel.size() || m_Surface->display != monitor) {
        auto next = std::make_unique<Surface>();
        next->size = panel.size();
        next->display = monitor;
        if (!next->initHdr()) {
            m_Surface.reset();
            m_RetryMonitor = monitor;
            m_RetryAfter = now + 3000;
            return 0;
        }
        m_Surface = std::move(next);
    }
    const int applied = m_Surface->draw(panel, foreground, origin, targetNits, sdrWhiteNits);
    if (applied <= 0) {
        m_Surface.reset();
        m_RetryMonitor = monitor;
        m_RetryAfter = now + 3000;
    } else {
        m_RetryMonitor = nullptr;
        m_RetryAfter = 0;
    }
    return applied;
}
