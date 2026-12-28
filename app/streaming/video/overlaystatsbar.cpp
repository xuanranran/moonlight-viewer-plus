#include "overlaystatsbar.h"
#include "perfstatscatalog.h"
#include "uifont.h"

#include <QFontMetricsF>
#include <QFontDatabase>
#include <QHideEvent>
#include <QGuiApplication>
#include <QScreen>
#include <QPainter>
#include <QThread>

namespace {

const QColor kText(0xBD, 0xF9, 0xE7);

const int kPadding = 4;

const int kRowGap = 2;    // 垂直布局的行距
const int kValuePx = 18;  // 旧版覆盖层 {18}：名字、数值、单位
const int kMediumPx = 16; // 旧版覆盖层 {16}：Mbps

// 旧文字覆盖层用的 ModeSeven.ttf。文件内部的 family 名并不是 "ModeSeven"，
// 以 Qt 注册后返回的 family 为准；没有中文字形，交给系统字体回退。
QString overlayFontFamily()
{
    static QString family;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/data/ModeSeven.ttf"));
        if (id >= 0) {
            const QStringList families = QFontDatabase::applicationFontFamilies(id);
            if (!families.isEmpty()) {
                family = families.first();
            }
        }
    }
    return family;
}

} // namespace

OverlayStatsBar::OverlayStatsBar(QWindow* parent, OverlayWindowMode windowMode)
    : OverlayRasterWindow(parent, windowMode)
{
    setFlags(OverlayWindowPolicy::flags(windowMode, true));

    QSurfaceFormat fmt;
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);

    // 与串流文字覆盖层同一套字体（ModeSeven），中文等缺字交给系统字体回退。
    QStringList families;
#ifdef Q_OS_WIN32
    families << QStringLiteral("Arial Rounded MT Bold") << QStringLiteral("FZCuYuan-M03")
             << QStringLiteral("YouYuan");
#endif
    families << overlayFontFamily() << UiFont::systemHanFallbackFamilies();
    families.removeAll(QString());
    m_ValueFont.setFamilies(families);
    m_ValueFont.setPixelSize(kValuePx);
    m_ValueFont.setStyleHint(QFont::SansSerif);
    m_BoldFont = m_ValueFont;
    m_BoldFont.setBold(true);
    m_MediumFont = m_ValueFont;
    m_MediumFont.setPixelSize(kMediumPx);
}

void OverlayStatsBar::pushSample(const PerfStatsSample& sample)
{
    {
        QMutexLocker locker(&m_SampleMutex);
        m_Sample = sample;
    }
    // Session already dispatches decoder samples to the Qt thread. Apply them
    // directly there so the SDL loop does not need a second queued wake after
    // it has drained the Session event. Preview updates are also on this thread.
    if (QThread::currentThread() == thread()) {
        applyPendingSample();
    } else {
        QMetaObject::invokeMethod(this, "applyPendingSample", Qt::QueuedConnection);
    }
}

void OverlayStatsBar::applyPendingSample()
{
    {
        // 解码线程在写 m_Sample，主线程只读副本
        QMutexLocker locker(&m_SampleMutex);
        m_PaintSample = m_Sample;
    }
    const bool firstSample = !m_HasSample;
    m_HasSample = true;
    if (firstSample) {
        emit sampleReceived();
    }
    if (!m_Displayed) {
        return;
    }
    relayout();
}

void OverlayStatsBar::setConfig(const PerfStatsBarConfig& config)
{
    m_Config = config;
    m_ValueFont.setPixelSize(qBound(10, config.fontPixels, 24));
    m_BoldFont.setPixelSize(m_ValueFont.pixelSize());
    m_MediumFont.setPixelSize(m_ValueFont.pixelSize());
    relayout();
}

void OverlayStatsBar::updateGeometry(int parentX, int parentY, int parentW, int parentH,
                                     const QRect& nativeBounds)
{
    if (m_ParentX == parentX && m_ParentY == parentY && m_ParentW == parentW &&
        m_ParentH == parentH && m_NativeBounds == nativeBounds)
        return;
#ifdef Q_OS_WIN32
    // The layered SDR/scRGB surface is independent of the Qt fallback window.
    // Move it in native client pixels without rebuilding glyphs on every WM_MOVE.
    if (displayingStats() && nativeBounds.isValid() &&
        nativeBounds.size() == m_NativeBounds.size() &&
        m_Surface.moveTo(nativeBounds.topLeft() + m_NativeAnchor)) {
        m_ParentX = parentX;
        m_ParentY = parentY;
        m_ParentW = parentW;
        m_ParentH = parentH;
        m_NativeBounds = nativeBounds;
        return;
    }
#endif
    m_NativeBounds = nativeBounds;
    // A pure translation preserves the anchor and all text metrics.
    if (isVisible() && parentW == m_ParentW && parentH == m_ParentH) {
        m_ParentX = parentX;
        m_ParentY = parentY;
        const QPoint target = QPoint(parentX, parentY) + m_AnchorOffset;
        if (position() != target) {
            setPosition(target);
        }
        return;
    }

    m_ParentX = parentX;
    m_ParentY = parentY;
    m_ParentW = parentW;
    m_ParentH = parentH;
    relayout();
}

void OverlayStatsBar::setDisplayed(bool displayed)
{
    if (m_Displayed == displayed) {
        return;
    }
    m_Displayed = displayed;
    if (displayed) {
        relayout();
    } else {
#ifdef Q_OS_WIN32
        m_Surface.hide();
#endif
        hide();
        m_RepaintPending = false;
    }
}

QString OverlayStatsBar::labelFor(const QString& id) const
{
    return PerfStatsCatalog::resolveLabel(id, m_Config.language, m_Config.compact,
                                          m_Config.overrides);
}

QString OverlayStatsBar::resolveAnchor() const
{
    const QStringList valid = { QStringLiteral("tl"), QStringLiteral("tc"), QStringLiteral("tr"),
                                QStringLiteral("bl"), QStringLiteral("bc"), QStringLiteral("br") };
    return valid.contains(m_Config.anchor) ? m_Config.anchor : QStringLiteral("tc");
}

// 字段序列按用户顺序与显隐过滤，数值条件沿用现有覆盖层的现状逻辑：
// 规格与编解码格式要求解码器就绪；解码/渲染帧率要求有处理统计，解码/渲染
// 耗时各自要求有有效采样（PyroWave surface 模式量到的是 GPU 提交，不算解码
// 耗时）；网络组要有网络统计；视频增强只在增强启用时出现；编码耗时要有主机
// 延迟采样；RTT 无数据显示 N/A。
QList<OverlayStatsBar::Field> OverlayStatsBar::buildFields() const
{
    QList<Field> fields;
    if (!m_HasSample) {
        return fields;
    }

    const QStringList order =
        !m_Config.order.isEmpty() ? m_Config.order : PerfStatsCatalog::defaultOrder();

    for (const QString& id : order) {
        if (m_Config.hidden.contains(id)) {
            continue;
        }

        Field field;
        field.id = id;
        field.label = labelFor(id);

        if (id == QLatin1String("rx")) {
            if (!m_PaintSample.hasVideo)
                continue;
            field.value = QString::number(m_PaintSample.receivedFps, 'f', 1);
            field.unit = QStringLiteral("FPS");
        } else if (id == QLatin1String("rtt")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.networkStatsValid)
                continue;
            if (!m_PaintSample.rttValid) {
                field.value = QStringLiteral("N/A");
            } else {
                field.value = QString::number(m_PaintSample.rtt);
                field.unit = QStringLiteral("± %1ms").arg(m_PaintSample.rttVariance);
            }
        } else if (id == QLatin1String("loss")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.networkStatsValid)
                continue;
            field.value = QString::number(m_PaintSample.lossPct, 'f', 2);
            field.unit = QStringLiteral("%");
        } else if (id == QLatin1String("bitrate")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.networkStatsValid)
                continue;
            if (!m_PaintSample.bandwidthValid) {
                field.value = QStringLiteral("N/A");
            } else {
                field.value = QString::number(m_PaintSample.bandwidthMbps, 'f', 2);
                field.unit = QStringLiteral("Mbps");
            }
        } else if (id == QLatin1String("decodeFps")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.processingStatsValid)
                continue;
            field.value = QString::number(m_PaintSample.decodedFps, 'f', 1);
            field.unit = QStringLiteral("FPS");
        } else if (id == QLatin1String("renderFps")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.processingStatsValid)
                continue;
            field.value = QString::number(m_PaintSample.renderedFps, 'f', 1);
            field.unit = QStringLiteral("FPS");
        } else if (id == QLatin1String("spec")) {
            if (!m_PaintSample.hasVideo)
                continue;
            field.value = QStringLiteral("%1x%2@%3")
                              .arg(m_PaintSample.videoWidth)
                              .arg(m_PaintSample.videoHeight)
                              .arg(m_PaintSample.totalFps, 0, 'f', 0);
        } else if (id == QLatin1String("codec")) {
            if (!m_PaintSample.hasVideo)
                continue;
            field.value = m_PaintSample.codec;
        } else if (id == QLatin1String("enhance")) {
            // 现状逻辑：增强关闭时整个字段不出现，而不是显示"关闭"。
            if (!m_PaintSample.enhancement)
                continue;
            field.value = QStringLiteral("AI-Enhanced");
        } else if (id == QLatin1String("decodeMs")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.decodeMsValid)
                continue;
            field.value = QString::number(m_PaintSample.decodeMs, 'f', 2);
            field.unit = QStringLiteral("ms");
        } else if (id == QLatin1String("renderMs")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.renderMsValid)
                continue;
            field.value = QString::number(m_PaintSample.renderMs, 'f', 2);
            field.unit = QStringLiteral("ms");
        } else if (id == QLatin1String("hostMs")) {
            if (!m_PaintSample.encodeValid)
                continue;
            field.value = QString::number(m_PaintSample.encodeMs, 'f', 1);
            field.unit = QStringLiteral("ms");
        } else {
            continue;
        }

        fields.append(field);
    }

    return fields;
}

// Keep a stable slot for each numeric field so neighbouring metrics don't move.
QList<OverlayStatsBar::Run> OverlayStatsBar::fieldRuns(const Field& field) const
{
    QList<Run> runs;
    const bool boldValue =
        field.id == QLatin1String("rtt") || field.id == QLatin1String("bitrate") ||
        field.id == QLatin1String("renderMs") || field.id == QLatin1String("decodeMs") ||
        field.id == QLatin1String("hostMs");

    // 名字被覆盖成空串时只显示数值，不再拼上前导空格。
    if (!field.label.isEmpty()) {
        Run label;
        label.font = m_ValueFont;
        label.text = field.label + QLatin1Char(' ');
        runs.append(label);
    }

    Run value;
    value.font = boldValue ? m_BoldFont : m_ValueFont;
    value.text = field.value;
    QString prototype;
    if (field.id == "rx" || field.id == "decodeFps" || field.id == "renderFps")
        prototype = "888.8";
    else if (field.id == "loss" || field.id == "bitrate")
        prototype = "888.88";
    else if (field.id == "rtt")
        prototype = "888";
    else if (field.id.endsWith("Ms"))
        prototype = "88.88";
    else if (field.id == "spec")
        prototype = "8888x8888@888";
    if (!prototype.isEmpty())
        value.reserve =
            qCeil(QFontMetricsF(value.font).horizontalAdvance(prototype + QLatin1Char(' ')));
    runs.append(value);

    if (!field.unit.isEmpty()) {
        runs.last().text += QLatin1Char(' ');
        Run unit;
        unit.font = field.id == QLatin1String("bitrate") ? m_MediumFont : m_ValueFont;
        unit.text = field.unit;
        if (field.id == "rtt")
            unit.reserve =
                qCeil(QFontMetricsF(unit.font).horizontalAdvance(QStringLiteral("± 88ms")));
        runs.append(unit);
    }

    runs.last().gap = m_Config.fieldGap;
    return runs;
}

void OverlayStatsBar::relayout()
{
    if (!m_Displayed || !m_HasSample || m_ParentW <= 0 || m_ParentH <= 0) {
        return;
    }

    const QFontMetricsF valueMetrics(m_ValueFont);
    const QFontMetricsF boldMetrics(m_BoldFont);
    const int lineH = qMax(qRound(valueMetrics.height()), qRound(boldMetrics.height()));

    const QList<Field> fields = buildFields();
    const bool vertical = m_Config.layout == QLatin1String("vertical");
    const QString anchor = resolveAnchor();
    m_Strip = {};
    if (fields.isEmpty()) {
        m_Lines.clear();
#ifdef Q_OS_WIN32
        m_Surface.hide();
#endif
        hide();
        m_RepaintPending = false;
        return;
    }

    if (!vertical) {
        QRect logical(m_ParentX, m_ParentY, m_ParentW, m_ParentH);
        QScreen* monitor = QGuiApplication::screenAt(logical.center());
        if (!monitor)
            monitor = screen();
        const qreal ratio = monitor ? monitor->devicePixelRatio() : devicePixelRatio();
        const QPoint origin = monitor ? monitor->geometry().topLeft() : QPoint();
        const QRect pixels =
            m_NativeBounds.isValid()
                ? m_NativeBounds
                : QRect(origin + (logical.topLeft() - origin) * ratio, logical.size() * ratio);
        QFont digits;
        if (!overlayFontFamily().isEmpty())
            digits.setFamily(overlayFontFamily());
        m_Strip = StatsStrip::render(fields, digits, pixels.width(), pixels.height(),
                                     m_Config.fontPixels, m_Config.fieldGap, m_Config.transparency);
#ifdef Q_OS_WIN32
        if (QGuiApplication::platformName() == QStringLiteral("windows") && !m_Strip.isNull()) {
            QPoint pos = pixels.topLeft();
            const int left = pixels.width() - m_Strip.width();
            if (anchor.endsWith(QLatin1Char('c')))
                pos.rx() += left / 2;
            else if (anchor.endsWith(QLatin1Char('r')))
                pos.rx() += left;
            if (anchor.startsWith(QLatin1Char('b')))
                pos.ry() += pixels.height() - m_Strip.height();
            if (m_Surface.present(m_Strip, pos, m_PaintSample.hdrVideo)) {
                m_NativeAnchor = pos - pixels.topLeft();
                // A native surface and the QRasterWindow must never overlap.
                if (isVisible())
                    hide();
                m_RepaintPending = false;
                return;
            }
        }
#endif
        if (!m_Strip.isNull())
            m_Strip.setDevicePixelRatio(ratio);
    }
#ifdef Q_OS_WIN32
    m_Surface.hide();
#endif

    QList<QList<Run>> lines;
    if (vertical) {
        for (const Field& field : fields) {
            lines.append(fieldRuns(field));
        }
    } else {
        QList<Run> line;
        for (const Field& field : fields) {
            line += fieldRuns(field);
        }
        lines.append(line);
    }

    int maxLineWidth = 0;
    for (const QList<Run>& line : lines) {
        int w = 0;
        for (const Run& run : line) {
            w += qMax(run.reserve, qCeil(QFontMetricsF(run.font).horizontalAdvance(run.text))) +
                 run.gap;
        }
        if (!line.isEmpty()) {
            w -= line.last().gap;
        }
        maxLineWidth = qMax(maxLineWidth, w);
    }
    const int contentH = lines.size() * lineH + (lines.size() - 1) * kRowGap;

    // 位置按锚点贴宿主边缘，同旧文字覆盖层（顶部居中、紧贴上沿）。
    const int marginY = 0;
    const int marginX = 0;
    const int winW = qMin(m_Strip.isNull() ? kPadding * 2 + maxLineWidth
                                           : qCeil(m_Strip.width() / m_Strip.devicePixelRatio()),
                          m_ParentW);
    const int winH = qMin(m_Strip.isNull() ? kPadding * 2 + contentH
                                           : qCeil(m_Strip.height() / m_Strip.devicePixelRatio()),
                          m_ParentH);
    int x = m_ParentX + marginX;
    int y = m_ParentY + marginY;
    if (anchor.contains(QLatin1Char('c'))) {
        x = m_ParentX + (m_ParentW - winW) / 2;
    } else if (anchor.endsWith(QLatin1String("r"))) {
        x = m_ParentX + m_ParentW - marginX - winW;
    }
    if (anchor.startsWith(QLatin1String("b"))) {
        y = m_ParentY + m_ParentH - marginY - winH;
    }
    x = qBound(m_ParentX + marginX, x, m_ParentX + m_ParentW - marginX - winW);
    y = qBound(m_ParentY + marginY, y, m_ParentY + m_ParentH - marginY - winH);

    m_Lines = lines;
    m_AnchorOffset = QPoint(x - m_ParentX, y - m_ParentY);
    setGeometry(QRect(x, y, winW, winH));
    requestRepaint();
    if (!isVisible()) {
        show();
        raise();
    }
}

void OverlayStatsBar::requestRepaint()
{
    // update() 只是排队一次异步重绘。记下待重绘状态，让 SDL 主循环在
    // paintOverlay() 真正执行前继续泵 Qt 事件，否则统计条会滞后一个采样，
    // 最后一个采样也可能一直画不出来。
    // 首个采样到达前窗口还藏着，排了也画不出来，别让 SDL 循环为此空转。
    if (m_HasSample) {
        m_RepaintPending = true;
    }
    update();
}

void OverlayStatsBar::hideEvent(QHideEvent* event)
{
    // 隐藏之后排队中的重绘不会再执行，别让 SDL 循环为此一直泵事件。
    m_RepaintPending = false;
    QRasterWindow::hideEvent(event);
}

void OverlayStatsBar::paintOverlay(QPainter& painter)
{
    m_RepaintPending = false;
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(0, 0, width(), height(), Qt::transparent);
    if (!m_Strip.isNull()) {
        painter.drawImage(QPoint(0, 0), m_Strip);
        return;
    }
    if (m_Lines.isEmpty())
        return;
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

    painter.fillRect(QRect(0, 0, width(), height()),
                     QColor(10, 17, 24, (100 - qBound(0, m_Config.transparency, 100)) * 255 / 100));
    painter.setPen(kText);

    const QFontMetricsF valueMetrics(m_ValueFont);
    const QFontMetricsF boldMetrics(m_BoldFont);
    const int lineH = qMax(qRound(valueMetrics.height()), qRound(boldMetrics.height()));

    // 各段按基线对齐，同 OverlayManager 的 AlignBottom（基线对齐）
    int lineTop = kPadding;
    for (const QList<Run>& line : m_Lines) {
        const qreal baseline = lineTop + valueMetrics.ascent();
        qreal x = kPadding;
        for (const Run& run : line) {
            painter.setFont(run.font);
            const auto advance = QFontMetricsF(run.font).horizontalAdvance(run.text);
            const int slot = qMax(run.reserve, qCeil(advance));
            painter.drawText(QPointF(x + (run.reserve ? slot - advance : 0), baseline), run.text);
            x += slot + run.gap;
            if (run.gap > 0 && &run != &line.last()) {
                painter.setPen(QColor(145, 196, 207, 110));
                painter.drawLine(QPointF(x - run.gap * 0.5, lineTop + 2),
                                 QPointF(x - run.gap * 0.5, lineTop + lineH - 2));
                painter.setPen(kText);
            }
        }
        lineTop += lineH + kRowGap;
    }
}
