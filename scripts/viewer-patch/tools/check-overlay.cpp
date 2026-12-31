#include "streaming/video/overlaystatsbar.h"
#include "viewer/statscolor.h"
#include <QGuiApplication>
#include <QScreen>
#include <cstdio>

// No server or profile is opened. Run with --display only on an HDR desktop.
class Probe final : public OverlayStatsBar
{
public:
    Probe() : OverlayStatsBar(nullptr, OverlayWindowMode::Detached) {}

    QImage frame()
    {
        QImage image(size() * devicePixelRatio(), QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(devicePixelRatio());
        QPainter painter(&image);
        paintOverlay(painter);
        painter.end();
        return image;
    }
};

#define REQUIRE(x) do { if (!(x)) { std::fprintf(stderr, "Check failed at %d: %s\n", __LINE__, #x); return 1; } } while (false)

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);
    const bool display = app.arguments().contains("--display");
    REQUIRE(StatsColor::effectiveNits(4500, 2200) == 2200);
    REQUIRE(StatsColor::effectiveNits(4500, 5000) == 4500);
    REQUIRE(StatsColor::effectiveNits(4500, 0) == 480);
    REQUIRE(StatsColor::effectiveNits(100, 2200) == 100);
    QImage panel(4, 1, QImage::Format_ARGB32_Premultiplied);
    QImage ink(4, 1, QImage::Format_ARGB32_Premultiplied);
    panel.fill(QColor(10, 17, 27, 181));
    ink.fill(Qt::transparent);
    ink.setPixelColor(1, 0, Qt::white);
    ink.setPixelColor(2, 0, QColor(255, 135, 123));
    ink.setPixelColor(3, 0, QColor(255, 255, 255, 128));
    QVector<qfloat16> low, high;
    StatsColor::composite(panel, ink, 100, 200.f, low);
    StatsColor::composite(panel, ink, 4500, 200.f, high);
    for (int c = 0; c < 4; ++c)
        REQUIRE(low[c] == high[c]);
    REQUIRE(float(high[4]) == 56.25f && float(low[4]) == 1.25f);
    REQUIRE(float(high[8]) > float(high[9]) && float(high[9]) > float(high[10]));
    REQUIRE(float(high[12]) > 28.f && float(high[12]) < 29.f && low[15] == high[15]);
    std::puts("PASS scRGB 100-4500 nits, display cap, warning colors, panel and alpha invariance");

    Probe bar;
    PerfStatsBarConfig config;
    config.language = QStringLiteral("zh-CN");
    config.compact = true;
    config.fieldGap = 24;
    config.transparency = 7;
    PerfStatsSample s;
    s.hasVideo = s.processingStatsValid = s.networkStatsValid = true;
    s.bandwidthValid = s.rttValid = s.decodeMsValid = s.renderMsValid = s.encodeValid = true;
    s.videoWidth = 2560;
    s.videoHeight = 1440;
    s.totalFps = s.decodedFps = s.receivedFps = s.renderedFps = 60;
    s.codec = QStringLiteral("HEVC 10-bit HDR");
    s.rtt = 5;
    s.bandwidthMbps = 28.64;
    const auto* screen = app.primaryScreen();
    const auto bounds = screen->availableGeometry();
    const QRect native(bounds.topLeft(), bounds.size() * screen->devicePixelRatio());
    bar.updateGeometry(bounds.x(), bounds.y(), bounds.width(), bounds.height(), native);
    bar.setDisplayed(true);
    for (const char* orientation : { "horizontal", "vertical" }) {
        config.layout = QString::fromLatin1(orientation);
        for (bool compact : { true, false }) {
            config.compact = compact;
            config.hdrBoost = false;
            config.hdrNits = 100;
            bar.setConfig(config);
            bar.pushSample(s);
            const auto normal = bar.frame();
            REQUIRE(!normal.isNull() && bar.activeHdrNits() == 0);
            config.hdrBoost = true;
            config.hdrNits = 4500;
            bar.setConfig(config);
            REQUIRE(bar.activeHdrNits() == 0 && normal == bar.frame());
            s.hdrVideo = true;
            bar.pushSample(s);
            if (display) {
                REQUIRE(bar.activeHdrNits() > 0 && bar.activeHdrNits() <= 4500 && !bar.isVisible());
                std::printf("PASS %s compact=%d, HDR target at 4500 = %d nits\n",
                            orientation, int(compact), bar.activeHdrNits());
                config.hdrNits = 100;
                bar.setConfig(config);
                REQUIRE(bar.activeHdrNits() == 100);
                config.hdrNits = 480;
                bar.setConfig(config);
                REQUIRE(bar.activeHdrNits() > 0 && bar.activeHdrNits() <= 480);
            } else {
                REQUIRE(bar.activeHdrNits() == 0 && normal == bar.frame());
            }
            config.hdrBoost = false;
            bar.setConfig(config);
            REQUIRE(bar.activeHdrNits() == 0 && normal == bar.frame());
            config.hdrBoost = true;
            bar.setConfig(config);
            s.hdrVideo = false;
            bar.pushSample(s);
            REQUIRE(bar.activeHdrNits() == 0 && normal == bar.frame());
        }
    }
    bar.setDisplayed(false);
    REQUIRE(bar.activeHdrNits() == 0 && !bar.isVisible());
    std::puts("PASS both layouts, compact and full, HDR opt-out, pixel-identical SDR and clean hide");
    return 0;
}
