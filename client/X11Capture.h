#pragma once

#include <QRect>
#include <QString>
#include <QVector>

struct X11WindowInfo
{
    quint32 id = 0;
    QString name;
    QRect geometry;
};

// Захват X11 без портала (XFCE и прочие окружения без ScreenCast-бэкенда):
// список окон и геометрия через xcb.
namespace X11Capture
{
QVector<X11WindowInfo> windows();
// Невалидный QRect — окно исчезло.
QRect windowGeometry(quint32 id);
}
