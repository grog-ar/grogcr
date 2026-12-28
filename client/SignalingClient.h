#pragma once

#include <QObject>
#include <QString>
#include <QUrl>
#include <QWebSocket>

// Минимальный эхо-протокол поверх WebSocket/JSON:
//   клиент → сервер: {"type":"offer","sdp":…}, {"type":"candidate","candidate":…,"mlineIndex":…}
//   сервер → клиент: {"type":"answer","sdp":…}, {"type":"candidate",…}, {"type":"error","message":…}
// Неизвестные типы игнорируются — формат расширяется под комнаты/стримы.
class SignalingClient : public QObject
{
    Q_OBJECT

public:
    explicit SignalingClient(QObject *parent = nullptr);

    void connectToServer(const QUrl &url);
    void disconnectFromServer();
    bool isConnected() const;

    void sendOffer(const QString &sdp);
    void sendCandidate(const QString &candidate, uint mlineIndex);

signals:
    void connected();
    void disconnected();
    void answerReceived(const QString &sdp);
    void candidateReceived(const QString &candidate, const QString &mid, uint mlineIndex);
    void errorOccurred(const QString &message);

private:
    void onTextMessage(const QString &text);
    void sendJson(const QByteArray &payload);

    QWebSocket socket_;
};
