#pragma once

#include "overlayrasterwindow.h"
#include "overlaywindowpolicy.h"
#include "perfstatssample.h"
#include "viewer/statsstrip.h"
#ifdef Q_OS_WIN32
#include "viewer/winstatssurface.h"
#endif

#include <QFont>
#include <QJsonObject>
#include <QMutex>
#include <QRect>
#include <QStringList>

// 统计条窗口的样式配置。字段顺序、显隐、名称覆盖都来自用户偏好；
// anchor 是六处固定位置，layout 是水平/垂直排列。
struct PerfStatsBarConfig
{
    int fontPixels = 15;
    int fieldGap = 24;
    int transparency = 7;
    bool enabled = false;
    bool compact = false;
    QString language = QStringLiteral("en");
    QString anchor = QStringLiteral("tc");
    QString layout = QStringLiteral("horizontal");
    QStringList order;
    QStringList hidden;
    QJsonObject overrides;
};

// Native statistics, sized from the current viewer preferences.
class OverlayStatsBar : public OverlayRasterWindow
{
    Q_OBJECT
public:
    OverlayStatsBar(QWindow* parent, OverlayWindowMode windowMode);

    // 解码线程调用：暂存最新采样并排队一次主线程重绘。
    void pushSample(const PerfStatsSample& sample);

    // SDL 主循环查询：已请求但尚未真正绘制的重绘。为 true 时循环要继续泵 Qt 事件，
    // 否则 update() 排队的重绘要等下一个 SDL 事件才会被处理。
    bool needsEventProcessing() const { return m_RepaintPending; }
    bool displayingStats() const { return m_Displayed && m_HasSample; }

    // 主线程调用。
    void setConfig(const PerfStatsBarConfig& config);
    void updateGeometry(int parentX, int parentY, int parentW, int parentH,
                        const QRect& nativeBounds = {});
    void setDisplayed(bool displayed);

signals:
    // 首个采样到达后发一次。Session 用它关掉旧文字覆盖层，避免两条叠在一起。
    void sampleReceived();

protected:
    void paintOverlay(QPainter& painter) override;
    void hideEvent(QHideEvent* event) override;

private slots:
    void applyPendingSample();

private:
    using Field = StatsStrip::Field;

    // 一段同字体的文字，gap 是它和下一段之间的距离
    struct Run
    {
        QFont font;
        QString text;
        int gap = 0;
        int reserve = 0;
    };

    QList<Field> buildFields() const;
    QList<Run> fieldRuns(const Field& field) const;
    QString labelFor(const QString& id) const;
    QString resolveAnchor() const;
    void relayout();
    void requestRepaint();

    PerfStatsBarConfig m_Config;
    PerfStatsSample m_Sample;      // 解码线程写入
    PerfStatsSample m_PaintSample; // 主线程绘制用的副本
    QMutex m_SampleMutex;
    QList<QList<Run>> m_Lines;
    bool m_HasSample = false;
    bool m_Displayed = false;
    bool m_RepaintPending = false; // 仅主线程：update() 已排队，paintOverlay 尚未执行

    int m_ParentX = 0, m_ParentY = 0, m_ParentW = 0, m_ParentH = 0;
    QRect m_NativeBounds;
    QImage m_Strip;
#ifdef Q_OS_WIN32
    WinStatsSurface m_Surface;
#endif
    QPoint m_AnchorOffset;
    QPoint m_NativeAnchor;
    QFont m_ValueFont;
    QFont m_BoldFont;   // 延迟、码率、耗时：旧版的 **粗体**
    QFont m_MediumFont; // Mbps：旧版的 {16}
};
