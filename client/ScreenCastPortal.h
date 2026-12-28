#pragma once

#include <QByteArray>
#include <QDBusUnixFileDescriptor>
#include <QObject>
#include <QString>
#include <QVariantMap>

// Сессия org.freedesktop.portal.ScreenCast: GStreamer 1.26 не умеет говорить
// с порталом, поэтому node-id и fd для pipewiresrc добываем сами.
class ScreenCastPortal : public QObject
{
    Q_OBJECT

public:
    explicit ScreenCastPortal(QObject *parent = nullptr);
    ~ScreenCastPortal() override;

    void start();
    void close();

signals:
    // fd — дубликат, владение переходит к получателю
    void ready(quint32 nodeId, int fd);
    void failed(const QString &message);
    void cancelled();

private slots:
    void onResponse(uint result, const QVariantMap &results);

private:
    enum class Step { Idle, CreateSession, SelectSources, Start, Remote, Active };

    void fail(const QString &message);
    void invoke(const QString &method, const QList<QVariant> &args);
    void connectRequest(const QString &token);
    void disconnectRequest();
    void selectSources();
    void startSession();
    void openRemote();
    QString requestPath(const QString &token) const;
    QString nextToken();

    Step step_ = Step::Idle;
    QString sessionPath_;
    QString currentRequest_;
    QByteArray requestSlot_;
    quint32 nodeId_ = 0;
    int tokenCounter_ = 0;
    QDBusUnixFileDescriptor remoteFd_;
};
