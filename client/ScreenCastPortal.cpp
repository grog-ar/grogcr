#include "ScreenCastPortal.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>

#include <unistd.h>

namespace {

constexpr auto kService = "org.freedesktop.portal.Desktop";
constexpr auto kDesktopPath = "/org/freedesktop/portal/desktop";
constexpr auto kScreenCast = "org.freedesktop.portal.ScreenCast";
constexpr auto kRequest = "org.freedesktop.portal.Request";
constexpr auto kSession = "org.freedesktop.portal.Session";

// Путь Request предсказывается до вызова метода: ответ может прийти раньше,
// чем вернётся сам вызов. В пути имя отправителя ":1.42" записывается как "1_42".
QString senderToken()
{
    QString name = QDBusConnection::sessionBus().baseService();
    name.remove(QLatin1Char(':'));
    return name.replace(QLatin1Char('.'), QLatin1Char('_'));
}

} // namespace

ScreenCastPortal::ScreenCastPortal(QObject *parent)
    : QObject(parent)
{
}

ScreenCastPortal::~ScreenCastPortal()
{
    close();
}

QString ScreenCastPortal::nextToken()
{
    return QStringLiteral("grogar_%1").arg(++tokenCounter_);
}

QString ScreenCastPortal::requestPath(const QString &token) const
{
    return QStringLiteral("%1/request/%2/%3")
        .arg(QLatin1StringView(kDesktopPath), senderToken(), token);
}

void ScreenCastPortal::connectRequest(const QString &token)
{
    currentRequest_ = requestPath(token);

    // Разворачивает ли moc QVariantMap в QMap<QString,QVariant>, зависит от версии Qt,
    // а подписка сверяется со строкой сигнатуры — пробуем обе формы.
    // Имя slots занято макросом Qt (ключевое слово signals/slots).
    static const QByteArray slotSignatures[] = {
        QByteArrayLiteral("1onResponse(uint,QVariantMap)"),
        QByteArrayLiteral("1onResponse(uint,QMap<QString,QVariant>)"),
    };

    for (const QByteArray &slot : slotSignatures) {
        if (QDBusConnection::sessionBus().connect(
                QLatin1StringView(kService), currentRequest_, QLatin1StringView(kRequest),
                QStringLiteral("Response"), this, slot.constData())) {
            requestSlot_ = slot;
            return;
        }
    }

    fail(QStringLiteral("Не удалось подписаться на ответ портала"));
}

void ScreenCastPortal::disconnectRequest()
{
    if (currentRequest_.isEmpty() || requestSlot_.isEmpty())
        return;
    QDBusConnection::sessionBus().disconnect(
        QLatin1StringView(kService), currentRequest_, QLatin1StringView(kRequest),
        QStringLiteral("Response"), this, requestSlot_.constData());
    currentRequest_.clear();
    requestSlot_.clear();
}

void ScreenCastPortal::invoke(const QString &method, const QList<QVariant> &args)
{
    QDBusMessage message = QDBusMessage::createMethodCall(
        QLatin1StringView(kService), QLatin1StringView(kDesktopPath),
        QLatin1StringView(kScreenCast), method);
    message.setArguments(args);

    const Step step = step_;
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, method, step](QDBusPendingCallWatcher *call) {
        watcher->deleteLater();
        if (step_ != step)
            return;
        const QDBusPendingReply<> reply = *call;
        if (reply.isError()) {
            const QDBusError error = reply.error();
            // Бэкенд портала не реализует ScreenCast (например, стоит только
            // xdg-desktop-portal-gtk). Сырой текст D-Bus не говорит, что делать.
            if (error.name() == QLatin1StringView("org.freedesktop.DBus.Error.UnknownInterface")
                || error.message().contains(QLatin1StringView("No such interface"))) {
                fail(QStringLiteral(
                    "ScreenCast недоступен: бэкенд портала не реализует захват экрана. "
                    "Установите бэкенд под своё окружение (GNOME — xdg-desktop-portal-gnome, "
                    "KDE — xdg-desktop-portal-kde, sway/wlroots — xdg-desktop-portal-wlr; "
                    "xdg-desktop-portal-gtk не подходит) и перезапустите портал: "
                    "systemctl --user restart xdg-desktop-portal"));
                return;
            }
            fail(QStringLiteral("%1: %2").arg(method, error.message()));
        }
    });
}

void ScreenCastPortal::start(quint32 sourceTypes)
{
    if (step_ != Step::Idle)
        return;

    if (!QDBusConnection::sessionBus().isConnected()) {
        fail(QStringLiteral("Сессионная шина D-Bus недоступна"));
        return;
    }

    sourceTypes_ = sourceTypes;

    step_ = Step::CreateSession;
    const QString handle = nextToken();
    connectRequest(handle);
    if (step_ != Step::CreateSession)
        return;

    const QVariantMap options{
        { QStringLiteral("handle_token"), handle },
        { QStringLiteral("session_handle_token"), nextToken() },
    };
    invoke(QStringLiteral("CreateSession"), { QVariant::fromValue(options) });
}

void ScreenCastPortal::selectSources()
{
    step_ = Step::SelectSources;
    const QString handle = nextToken();
    connectRequest(handle);
    if (step_ != Step::SelectSources)
        return;

    const QVariantMap options{
        { QStringLiteral("handle_token"), handle },
        { QStringLiteral("types"), QVariant::fromValue(sourceTypes_) },
        { QStringLiteral("multiple"), false },
    };
    invoke(QStringLiteral("SelectSources"),
           { QVariant::fromValue(QDBusObjectPath(sessionPath_)), QVariant::fromValue(options) });
}

void ScreenCastPortal::startSession()
{
    step_ = Step::Start;
    const QString handle = nextToken();
    connectRequest(handle);
    if (step_ != Step::Start)
        return;

    const QVariantMap options{ { QStringLiteral("handle_token"), handle } };
    invoke(QStringLiteral("Start"),
           { QVariant::fromValue(QDBusObjectPath(sessionPath_)), QString(), QVariant::fromValue(options) });
}

void ScreenCastPortal::openRemote()
{
    step_ = Step::Remote;

    QDBusMessage message = QDBusMessage::createMethodCall(
        QLatin1StringView(kService), QLatin1StringView(kDesktopPath),
        QLatin1StringView(kScreenCast), QStringLiteral("OpenPipeWireRemote"));
    message.setArguments({ QVariant::fromValue(QDBusObjectPath(sessionPath_)), QVariantMap{} });

    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher](QDBusPendingCallWatcher *call) {
        watcher->deleteLater();
        if (step_ != Step::Remote)
            return;

        QDBusPendingReply<QDBusUnixFileDescriptor> reply = *call;
        if (reply.isError()) {
            fail(QStringLiteral("OpenPipeWireRemote: %1").arg(reply.error().message()));
            return;
        }

        remoteFd_ = reply.argumentAt<0>();
        if (!remoteFd_.isValid()) {
            fail(QStringLiteral("Портал не вернул дескриптор PipeWire"));
            return;
        }

        const int fd = ::dup(remoteFd_.fileDescriptor());
        if (fd < 0) {
            fail(QStringLiteral("Не удалось продублировать дескриптор PipeWire"));
            return;
        }

        step_ = Step::Active;
        emit ready(nodeId_, fd);
    });
}

void ScreenCastPortal::onResponse(uint result, const QVariantMap &results)
{
    if (step_ != Step::CreateSession && step_ != Step::SelectSources && step_ != Step::Start)
        return;

    disconnectRequest();

    if (result != 0) {
        close();
        if (result == 1)
            emit cancelled();
        else
            emit failed(QStringLiteral("Портал отклонил запрос (код %1)").arg(result));
        return;
    }

    switch (step_) {
    case Step::CreateSession:
        sessionPath_ = results.value(QStringLiteral("session_handle")).toString();
        if (sessionPath_.isEmpty()) {
            fail(QStringLiteral("Портал не вернул session_handle"));
            return;
        }
        selectSources();
        break;

    case Step::SelectSources:
        startSession();
        break;

    case Step::Start: {
        const QVariant value = results.value(QStringLiteral("streams"));
        if (!value.isValid()) {
            fail(QStringLiteral("Портал не вернул список потоков"));
            return;
        }

        const QDBusArgument streams = value.value<QDBusArgument>();
        quint32 node = 0;
        streams.beginArray();
        if (!streams.atEnd()) {
            streams.beginStructure();
            QVariantMap properties;
            streams >> node >> properties;
            streams.endStructure();
        }
        streams.endArray();

        if (node == 0) {
            fail(QStringLiteral("Портал не вернул поток PipeWire"));
            return;
        }
        nodeId_ = node;
        openRemote();
        break;
    }

    default:
        break;
    }
}

void ScreenCastPortal::close()
{
    disconnectRequest();

    if (!sessionPath_.isEmpty()) {
        const QDBusMessage message = QDBusMessage::createMethodCall(
            QLatin1StringView(kService), sessionPath_, QLatin1StringView(kSession),
            QStringLiteral("Close"));
        QDBusConnection::sessionBus().asyncCall(message);
        sessionPath_.clear();
    }

    // close() у QDBusUnixFileDescriptor нет: забираем дескриптор и закрываем сами.
    ::close(remoteFd_.takeFileDescriptor());
    nodeId_ = 0;
    step_ = Step::Idle;
}

void ScreenCastPortal::fail(const QString &message)
{
    close();
    emit failed(message);
}
