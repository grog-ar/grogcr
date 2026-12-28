#pragma once

#include <QAbstractListModel>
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
    bool isPortalScreen(int row) const;

private:
    struct Entry
    {
        QString name;
        QString kind;
        GstDevice *device = nullptr;
        quint64 monitorHandle = 0;
        bool portalScreen = false;
    };

    void clearEntries();

    QVector<Entry> entries_;
    GstDeviceMonitor *monitor_ = nullptr;
};
