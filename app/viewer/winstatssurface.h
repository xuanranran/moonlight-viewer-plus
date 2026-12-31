#pragma once

#include <QImage>
#include <QPoint>
#include <memory>

// Only used for HDR streams on Windows. The standard Qt window presents SDR.
class WinStatsSurface final
{
public:
    WinStatsSurface();
    ~WinStatsSurface();
    // Returns the applied target in nits, or 0 when Qt should present SDR.
    int present(const QImage& panel, const QImage& foreground, QPoint origin, int targetNits,
                float sdrWhiteNits);
    bool moveTo(QPoint origin);
    void hide();

private:
    struct Surface;
    std::unique_ptr<Surface> m_Surface;
    void* m_RetryMonitor = nullptr;
    quint64 m_RetryAfter = 0;
};
