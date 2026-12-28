#pragma once

#include <QFont>
#include <QImage>
#include <QList>
#include <QString>

// The companion's grid is expressed in physical pixels. Keep font metrics
// independent from Qt's window-coordinate scale and Windows text scaling.
namespace StatsStrip {
struct Field
{
    QString id, label, value, unit;
};

QImage render(const QList<Field>& fields, const QFont& digits, int width, int height,
              int fontPixels, int fieldGap, int transparency);
}
