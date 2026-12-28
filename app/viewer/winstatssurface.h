#pragma once

#include <QImage>
#include <QPoint>
#include <memory>

// The image is supplied in physical pixels. Each stream (and each settings
// preview) owns one presentation surface and releases it on the GUI thread.
class WinStatsSurface final
{
public:
    WinStatsSurface();
    ~WinStatsSurface();
    bool present(const QImage& image, QPoint origin, bool hdr);
    bool moveTo(QPoint origin);
    void hide();

private:
    struct Surface;
    std::unique_ptr<Surface> m_Surface;
    void* m_RetryMonitor = nullptr;
    quint64 m_RetryAfter = 0;
};
