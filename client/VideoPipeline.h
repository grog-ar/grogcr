#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QTimer>
#include <QVector>
#include <gst/gst.h>

#ifdef GROGAR_HAVE_PORTAL
#include "ScreenCastPortal.h"
#endif

class VideoSourceModel;

class VideoPipeline : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QQuickItem *videoItem READ videoItem WRITE setVideoItem NOTIFY videoItemChanged)
    Q_PROPERTY(QString currentSource READ currentSource NOTIFY currentSourceChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(bool pending READ pending NOTIFY pendingChanged)
    Q_PROPERTY(bool codecEnabled READ codecEnabled WRITE setCodecEnabled NOTIFY codecEnabledChanged)
    Q_PROPERTY(QString codecChain READ codecChain NOTIFY codecChainChanged)

public:
    explicit VideoPipeline(VideoSourceModel *sources, QObject *parent = nullptr);
    ~VideoPipeline() override;

    QQuickItem *videoItem() const { return videoItem_; }
    void setVideoItem(QQuickItem *item);

    QString currentSource() const { return currentSource_; }
    QString error() const { return error_; }
    bool active() const { return pipeline_ != nullptr; }
    bool pending() const { return pending_; }
    bool codecEnabled() const { return codecEnabled_; }
    QString codecChain() const { return codecChain_; }

    Q_INVOKABLE void select(int row);
    Q_INVOKABLE void stop();

signals:
    void videoItemChanged();
    void currentSourceChanged();
    void errorChanged();
    void activeChanged();
    void pendingChanged();
    void codecEnabledChanged();
    void codecChainChanged();

private:
    void teardown();
    void pollBus();
    void setError(const QString &text);
    void setCurrentSource(const QString &text);
    void setPending(bool value);
    void setCodecEnabled(bool value);
    void setCodecChain(const QString &text);
    void startWithSource(GstElement *source, const QString &name);
    QVector<GstElement *> createCodecStages();

    VideoSourceModel *sources_ = nullptr;
    QPointer<QQuickItem> videoItem_;
    GstElement *pipeline_ = nullptr;
    QTimer busTimer_;
    QString currentSource_;
    QString error_;
    QString codecChain_;
    bool pending_ = false;
    bool codecEnabled_ = false;
    int currentRow_ = -1;

#ifdef GROGAR_HAVE_PORTAL
    ScreenCastPortal *portal_ = nullptr;
    QString pendingSourceName_;
    int portalFd_ = -1;
#endif
};
