#include "SignalingClient.h"

#include <QJsonDocument>
#include <QJsonObject>

SignalingClient::SignalingClient(QObject *parent)
    : QObject(parent)
{
    connect(&socket_, &QWebSocket::connected, this, &SignalingClient::connected);
    connect(&socket_, &QWebSocket::disconnected, this, &SignalingClient::disconnected);
    connect(&socket_, &QWebSocket::textMessageReceived, this, &SignalingClient::onTextMessage);
    connect(&socket_, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        emit errorOccurred(socket_.errorString());
    });
}

void SignalingClient::connectToServer(const QUrl &url)
{
    socket_.open(url);
}

void SignalingClient::disconnectFromServer()
{
    socket_.close();
}

bool SignalingClient::isConnected() const
{
    return socket_.state() == QAbstractSocket::ConnectedState;
}

void SignalingClient::sendOffer(const QString &sdp)
{
    sendJson(QJsonDocument(QJsonObject{
        { QStringLiteral("type"), QStringLiteral("offer") },
        { QStringLiteral("sdp"), sdp },
    }).toJson(QJsonDocument::Compact));
}

void SignalingClient::sendCandidate(const QString &candidate, uint mlineIndex)
{
    sendJson(QJsonDocument(QJsonObject{
        { QStringLiteral("type"), QStringLiteral("candidate") },
        { QStringLiteral("candidate"), candidate },
        { QStringLiteral("mlineIndex"), static_cast<qint64>(mlineIndex) },
    }).toJson(QJsonDocument::Compact));
}

void SignalingClient::sendJson(const QByteArray &payload)
{
    socket_.sendTextMessage(QString::fromUtf8(payload));
}

void SignalingClient::onTextMessage(const QString &text)
{
    const QJsonObject msg = QJsonDocument::fromJson(text.toUtf8()).object();
    const QString type = msg.value(QStringLiteral("type")).toString();

    if (type == QLatin1StringView("answer")) {
        emit answerReceived(msg.value(QStringLiteral("sdp")).toString());
    } else if (type == QLatin1StringView("candidate")) {
        emit candidateReceived(msg.value(QStringLiteral("candidate")).toString(),
                               msg.value(QStringLiteral("mid")).toString(),
                               static_cast<uint>(msg.value(QStringLiteral("mlineIndex")).toInt()));
    } else if (type == QLatin1StringView("error")) {
        emit errorOccurred(msg.value(QStringLiteral("message")).toString());
    }
}
