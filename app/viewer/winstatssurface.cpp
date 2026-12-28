#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "winstatssurface.h"
#include <QVector>
#include <qfloat16.h>

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace {
bool hdrOutput(IDXGIOutput6* output, DXGI_OUTPUT_DESC1& desc)
{
    return output && SUCCEEDED(output->GetDesc1(&desc)) &&
           desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
}

const std::array<float, 256>& linearValues()
{
    static const auto table = [] {
        std::array<float, 256> values{};
        for (int i = 0; i < 256; ++i) {
            const float s = i / 255.f;
            values[i] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    return table;
}

// Convert the premultiplied sRGB strip, not the stream itself. In scRGB 1.0
// represents 80 nits. The panel stays dark while the text receives a boost.
void convertStrip(const QImage& image, float peak, QVector<qfloat16>& out)
{
    const auto& lut = linearValues();
    out.resize(image.width() * image.height() * 4);
    auto* dest = out.data();
    for (int y = 0; y < image.height(); ++y) {
        const uchar* src = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x, src += 4) {
            const int alpha = src[3];
            if (!alpha) {
                for (int c = 0; c < 4; ++c)
                    *dest++ = qfloat16(0.f);
                continue;
            }
            const float opacity = alpha / 255.f;
            const float gain = (src[1] * 255 > alpha * 64 ? peak / 80.f : 2.5f) * opacity;
            for (int c = 2; c >= 0; --c) {
                const int channel = qMin(255, (src[c] * 255 + alpha / 2) / alpha);
                *dest++ = qfloat16(lut[channel] * gain);
            }
            *dest++ = qfloat16(opacity);
        }
    }
}
}

struct WinStatsSurface::Surface
{
    HWND hwnd = nullptr;
    HMONITOR display = nullptr;
    QSize size;
    bool hdr = false;
    HDC canvas = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ original = nullptr;
    void* bits = nullptr;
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
        if (canvas && original && original != HGDI_ERROR)
            SelectObject(canvas, original);
        if (dib)
            DeleteObject(dib);
        if (canvas)
            DeleteDC(canvas);
    }

    bool createWindow()
    {
        DWORD flags =
            WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_TOPMOST;
        if (hdr)
            flags |= WS_EX_NOREDIRECTIONBITMAP;
        hwnd = CreateWindowExW(flags, L"STATIC", L"Moonlight V+ Stats", WS_POPUP | WS_DISABLED,
                               0, 0, size.width(), size.height(), nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
        return hwnd != nullptr;
    }

    bool initSdr()
    {
        if (!createWindow())
            return false;
        canvas = CreateCompatibleDC(nullptr);
        if (!canvas)
            return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size.width();
        info.bmiHeader.biHeight = -size.height();
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        dib = CreateDIBSection(canvas, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits)
            return false;
        original = SelectObject(canvas, dib);
        return original && original != HGDI_ERROR;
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

    bool draw(const QImage& image, QPoint origin)
    {
        if (hdr) {
            DXGI_OUTPUT_DESC1 info{};
            if (!hdrOutput(output.Get(), info))
                return false;
            const float peak = info.MaxLuminance > 0 ? qMin(info.MaxLuminance, 480.f) : 480.f;
            convertStrip(image, peak, pixels);
            ComPtr<ID3D11Texture2D> back;
            if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))))
                return false;
            context->UpdateSubresource(back.Get(), 0, nullptr, pixels.constData(), size.width() * 8,
                                       0);
            if (FAILED(chain->Present(0, 0)))
                return false;
        } else {
            for (int y = 0; y < size.height(); ++y)
                std::memcpy(static_cast<uchar*>(bits) + y * size.width() * 4,
                            image.constScanLine(y), size.width() * 4);
            POINT offset{}, position{ origin.x(), origin.y() };
            SIZE dim{ size.width(), size.height() };
            BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            if (!UpdateLayeredWindow(hwnd, nullptr, &position, &dim, canvas, &offset, 0, &blend,
                                     ULW_ALPHA))
                return false;
        }
        RECT old{};
        if (!IsWindowVisible(hwnd) || !GetWindowRect(hwnd, &old) || old.left != origin.x() ||
            old.top != origin.y())
            return SetWindowPos(hwnd, HWND_TOPMOST, origin.x(), origin.y(), size.width(),
                                size.height(), SWP_SHOWWINDOW | SWP_NOACTIVATE) != FALSE;
        return true;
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

bool WinStatsSurface::present(const QImage& image, QPoint origin, bool hdr)
{
    if (image.isNull() || image.format() != QImage::Format_ARGB32_Premultiplied ||
        image.width() > 16384 || image.height() > 512) {
        hide();
        return false;
    }
    const POINT middle{ origin.x() + image.width() / 2, origin.y() + image.height() / 2 };
    HMONITOR monitor = MonitorFromPoint(middle, MONITOR_DEFAULTTONEAREST);
    const auto now = GetTickCount64();
    bool useHdr = hdr && monitor && (m_RetryMonitor != monitor || now >= m_RetryAfter);
    for (;;) {
        // Keep a working SDR window visible when probing HDR on an SDR monitor.
        const bool create = !m_Surface || m_Surface->size != image.size() ||
                            m_Surface->hdr != useHdr || m_Surface->display != monitor;
        if (create) {
            auto next = std::make_unique<Surface>();
            next->size = image.size();
            next->display = monitor;
            next->hdr = useHdr;
            if (useHdr ? next->initHdr() : next->initSdr())
                m_Surface = std::move(next);
        }
        if (m_Surface && m_Surface->hdr == useHdr && m_Surface->size == image.size() &&
            (!useHdr || m_Surface->display == monitor) && m_Surface->draw(image, origin))
            return true;
        if (!useHdr) {
            m_Surface.reset();
            return false;
        }
        m_RetryMonitor = monitor;
        m_RetryAfter = now + 5000;
        useHdr = false;
    }
}
