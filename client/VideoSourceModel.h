#pragma once

#include <QAbstractListModel>
#include <QRect>
#include <QVector>
#include <gst/gst.h>

class VideoSourceModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        KindRole,
    };
    Q_ENUM(Roles)

    explicit VideoSourceModel(QObject *parent = nullptr);
    ~VideoSourceModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void refresh();

    QString nameAt(int row) const;
    GstElement *createElement(int row) const;
    // 0 — не портал; иначе маска типов ScreenCastPortal::SourceType.
    quint32 portalTypes(int row) const;
    // 0 — не окно X11; иначе id окна для отслеживания геометрии.
    quint32 x11WindowAt(int row) const;
    // 0 — не окно Windows; иначе HWND для WGC-хелпера.
    quint64 windowHandleAt(int row) const;

private:
    struct Entry
    {
        QString name;
        QString kind;
        GstDevice *device = nullptr;
        quint64 monitorHandle = 0;
        quint32 portalTypes = 0;
        QRect x11Region;
        quint32 x11WindowId = 0;
        quint64 windowHandle = 0;
    };

    void clearEntries();

    QVector<Entry> entries_;
    GstDeviceMonitor *monitor_ = nullptr;
};
