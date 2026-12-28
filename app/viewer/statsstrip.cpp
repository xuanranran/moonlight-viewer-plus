#include "statsstrip.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QtMath>

namespace {
const QColor caption(190, 210, 222);
const QColor number(184, 246, 235);
const QColor separator(56, 77, 90);

struct Column
{
    qreal width;
    qreal label;
};

Column measure(const StatsStrip::Field& field, const QFontMetricsF& labelMetrics)
{
    // Nominal columns at 15 px and a 24 px gutter. The standard seven fields
    // occupy exactly 1034 px, including both half-gutters at the edges.
    int width = 132;
    int captionWidth = 34;
    if (field.id == "spec") {
        width = 198;
        captionWidth = 51;
    } else if (field.id == "codec") {
        width = 154;
        captionWidth = 0;
    } else if (field.id == "rtt") {
        width = 144;
    } else if (field.id == "loss") {
        width = 118;
    } else if (field.id == "bitrate") {
        width = 156;
    } else if (field.id == "enhance") {
        width = 151;
        captionWidth = 0;
    }
    const qreal labelWidth =
        field.label.isEmpty() ? 0 : qCeil(labelMetrics.horizontalAdvance(field.label));
    // Allow wider translated or custom labels without resizing as numbers change.
    const qreal extra = qMax<qreal>(0, labelWidth - captionWidth - 1);
    return { width - 24 + extra + (captionWidth == 0 && labelWidth > 0 ? 6 : 0),
             labelWidth > 0 ? labelWidth + 6 : 0 };
}

enum class Align
{
    Left,
    Center,
    Right
};

// Center the ink, not the em box. Han labels, the original ModeSeven digits
// and rounded Latin units have noticeably different ascenders.
void text(QPainter& p, const QString& content, const QFont& font, const QColor& color, qreal left,
          qreal right, qreal mid, Align align, qreal maxHeight)
{
    if (content.isEmpty() || right <= left)
        return;
    QFontMetricsF fm(font);
    const QRectF ink = fm.tightBoundingRect(content);
    if (ink.width() <= 0 || ink.height() <= 0)
        return;
    const qreal sx = qMin<qreal>(1, (right - left) / ink.width());
    const qreal sy = qMin<qreal>(1, maxHeight / ink.height());
    const qreal width = ink.width() * sx;
    const qreal x = align == Align::Right    ? right - width
                    : align == Align::Center ? (left + right - width) / 2
                                             : left;
    p.save();
    p.translate(x, mid);
    p.scale(sx, sy);
    p.setFont(font);
    p.setPen(color);
    p.drawText(QPointF(-ink.left(), -ink.center().y()), content);
    p.restore();
}
}

QImage StatsStrip::render(const QList<Field>& fields, const QFont& digits, int width, int height,
                          int fontPixels, int fieldGap, int transparency)
{
    if (fields.isEmpty() || width <= 0 || height <= 0)
        return {};
    const qreal factor = qBound(10, fontPixels, 24) / 15.0;
    const qreal gap = qBound(8, fieldGap, 48) / factor;
    QFont label;
    label.setFamilies({ QStringLiteral("方正粗圆_GBK"), QStringLiteral("FZCuYuan-M03"),
                        QStringLiteral("YouYuan"), QStringLiteral("Microsoft YaHei UI"),
                        QStringLiteral("Arial Rounded MT Bold") });
    label.setPixelSize(17);
    QFont unit;
    unit.setFamilies(
        { QStringLiteral("Arial Rounded MT Bold"), QStringLiteral("Segoe UI Semibold") });
    unit.setPixelSize(15);
    QFont value = digits;
    value.setPixelSize(17);
    QFont bold = value;
    bold.setBold(true);
    for (auto f : { &label, &unit, &value, &bold }) {
        f->setHintingPreference(QFont::PreferNoHinting);
        f->setStyleStrategy(QFont::PreferAntialias);
    }

    const QFontMetricsF lm(label), um(unit);
    QList<Column> columns;
    qreal span = 0;
    for (const auto& f : fields) {
        auto col = measure(f, lm);
        columns.append(col);
        span += col.width + gap;
    }
    const qreal scale = qMin(factor, qMin(qMax(1, width - 32) / span, height / 36.0));
    const QSize dim(qMax(1, qRound(span * scale)), qMax(1, qRound(36 * scale)));
    QImage result(dim, QImage::Format_ARGB32_Premultiplied);
    if (result.isNull())
        return {};
    result.fill(QColor(10, 17, 24, (100 - qBound(0, transparency, 100)) * 255 / 100));
    QPainter p(&result);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(scale, scale);
    qreal x = 0;
    for (int i = 0; i < fields.size(); ++i) {
        const auto& f = fields[i];
        auto col = columns[i];
        if (i > 0) {
            p.save();
            p.resetTransform();
            p.fillRect(qRound(x * scale), dim.height() / 4, 1,
                       dim.height() - 2 * (dim.height() / 4), separator);
            p.restore();
        }
        const qreal left = x + gap / 2;
        qreal right = left + col.width;
        if (!f.label.isEmpty())
            text(p, f.label, label, caption, left, left + col.label - 6, 18, Align::Left, 17);
        const qreal start = left + col.label;
        if (f.id == "rtt") {
            // Treat latency and jitter as one centered reading with a bold RTT.
            const qreal a = QFontMetricsF(bold).tightBoundingRect(f.value).width();
            const qreal b = QFontMetricsF(value).tightBoundingRect(f.unit).width();
            const qreal space = f.unit.isEmpty() ? 0 : 5;
            const qreal fit = qMin<qreal>(1, (right - start) / qMax<qreal>(1, a + space + b));
            const qreal first = start + (right - start - (a + space + b) * fit) / 2;
            text(p, f.value, bold, number, first, first + a * fit, 18, Align::Left, 14);
            text(p, f.unit, value, number, first + (a + space) * fit, right, 18, Align::Left, 14);
        } else {
            if (!f.unit.isEmpty()) {
                const qreal endWidth = um.tightBoundingRect(f.unit).width();
                text(p, f.unit, unit, caption, right - endWidth, right, 18, Align::Right, 14);
                right -= endWidth + 5;
            }
            const bool strong = f.id == "bitrate" || f.id.endsWith("Ms");
            text(p, f.value, strong ? bold : value, number, start, right, 18,
                 f.id == "codec" || f.label.isEmpty() ? Align::Center : Align::Right, 14);
        }
        x += col.width + gap;
    }
    p.end();
    return result;
}
