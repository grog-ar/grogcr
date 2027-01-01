#pragma once

// ChatModel — лента сообщений поверх LocalCache + MockFeed (волна 1, живого сервера нет).
//
// Разделение обязанностей:
//   LocalCache — хранение и поиск (источник строк, оффлайн-чтение);
//   MockFeed   — лента событий и справочники (источник мутаций);
//   ChatModel  — порядок по seq, роли для QML, непрочитанные, backfill/resync/purge.
//
// Порядок строго серверный (seq): вставка по позиции, повторный created по id —
// обновление строки, а не дубль. Клиентскому времени не доверяем.
//
// Режимы:
//   обычный — строки текущего канала по ВОЗРАСТАНИЮ seq (лента);
//   поиск   — результаты FTS по УБЫВАНИЮ seq (новые сверху), как отдаёт кэш.
//
// Класс однопоточный (GUI-поток). LocalCache и MockFeed не владеет: оба должны
// переживать модель. id/seq в QML уходят как double — на масштабе мока безопасно.

#include "LocalCache.h"
#include "MarkdownRenderer.h"
#include "MockFeed.h"

#include <QAbstractListModel>
#include <QHash>
#include <QVariantList>
#include <QVector>

namespace grogar::chat {

class ChatModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(qint64 nodeId READ nodeId WRITE setNodeId NOTIFY nodeIdChanged)
    Q_PROPERTY(qint64 myAccountId READ myAccountId WRITE setMyAccountId NOTIFY myAccountIdChanged)
    Q_PROPERTY(QString myLogin READ myLogin WRITE setMyLogin NOTIFY myLoginChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(qint64 lastSeq READ lastSeq NOTIFY lastSeqChanged)
    Q_PROPERTY(int unreadCount READ unreadCount NOTIFY unreadChanged)
    Q_PROPERTY(int mentionCount READ mentionCount NOTIFY unreadChanged)
    Q_PROPERTY(QVariantList channels READ channels NOTIFY channelsChanged)
    Q_PROPERTY(bool searchMode READ searchMode NOTIFY searchModeChanged)
    Q_PROPERTY(QString searchNote READ searchNote NOTIFY searchModeChanged)
    Q_PROPERTY(int feedPosition READ feedPosition NOTIFY feedPositionChanged)
    Q_PROPERTY(int feedTotal READ feedTotal NOTIFY feedTotalChanged)

public:
    enum Roles {
        MessageIdRole = Qt::UserRole + 1,
        NodeIdRole,
        AuthorIdRole,
        AuthorRole,
        SeqRole,
        CreatedAtRole,
        EditedAtRole,
        DeletedRole,
        BodyRole,
        BlocksRole,
        PinnedRole,
        HasAttachmentRole,
        ParentsRole,
        MineRole
    };
    Q_ENUM(Roles)

    explicit ChatModel(QObject *parent = nullptr);

    void setCache(LocalCache *cache);            // не владеет
    void setFeed(const MockFeed *feed);          // не владеет

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    qint64 nodeId() const { return nodeId_; }
    void setNodeId(qint64 nodeId);
    qint64 myAccountId() const { return myAccountId_; }
    void setMyAccountId(qint64 id);
    QString myLogin() const { return myLogin_; }
    void setMyLogin(const QString &login);
    QString error() const { return error_; }
    qint64 lastSeq() const { return lastSeq_; }
    int unreadCount() const;
    int mentionCount() const;
    QVariantList channels() const;
    bool searchMode() const { return searchMode_; }
    QString searchNote() const { return searchNote_; }
    int feedPosition() const { return feedPos_; }
    int feedTotal() const;

    // Применение одного события ленты.Presence и неизвестные ev игнорируются.
    bool applyEvent(const FeedEvent &e);

    Q_INVOKABLE void playAll();
    Q_INVOKABLE void playNext();
    Q_INVOKABLE void rewindFeed();               // только позиция ленты, кэш не откатывается

    // Мок полного backfill канала: прогон истории из ленты в кэш. Ответ history.get
    // не выдумываем — состояние восстанавливается событиями (T15).
    Q_INVOKABLE void backfill();
    Q_INVOKABLE void resync();                   // wipe + backfill текущего канала
    Q_INVOKABLE void simulateAccessLoss(qint64 nodeId); // мок отзыва доступа (ACL волны 2)
    Q_INVOKABLE void loadOlder();                // страница истории старше первой строки

    Q_INVOKABLE void markRead();
    Q_INVOKABLE void markAllRead();
    Q_INVOKABLE void search(const QString &query);
    Q_INVOKABLE void clearSearch();

    Q_INVOKABLE QVariantList previewBlocks(const QString &markdown);
    Q_INVOKABLE QVariantMap messageInfo(qint64 messageId) const;

    // Отправка ТОЛЬКО в мок: seq/createdAt назначает «сервер»-мок, не клиентское
    // время UI. Возвращает id сообщения или -1 при ошибке.
    Q_INVOKABLE qint64 sendMock(const QString &body, const QVariantList &parents = {});

signals:
    void nodeIdChanged();
    void myAccountIdChanged();
    void myLoginChanged();
    void errorChanged();
    void lastSeqChanged();
    void unreadChanged();
    void channelsChanged();
    void searchModeChanged();
    void feedPositionChanged();
    void feedTotalChanged();

private:
    static constexpr int kPageLimit = 200;   // предохранитель страницы (спека §5.4)
    static constexpr int kSearchLimit = 200;
    static constexpr qint64 kMockIdBase = 900000;

    void reloadFromCache();
    void rerunSearch();
    void setSearchMode(bool on, const QString &note);
    void upsertRow(const MessageRow &m);
    void updateFromCache(qint64 messageId);
    int findRow(qint64 messageId) const;
    void refreshUnread();
    void bumpSeq(qint64 seq);
    void setError(const QString &text);
    SearchDirectories directories() const;

    LocalCache *cache_ = nullptr;
    const MockFeed *feed_ = nullptr;
    QVector<MessageRow> rows_;
    qint64 nodeId_ = 0;
    qint64 myAccountId_ = 0;
    QString myLogin_;
    QString error_;
    qint64 lastSeq_ = 0;
    bool searchMode_ = false;
    QString searchNote_;
    QString lastQuery_;
    int feedPos_ = 0;
    qint64 mockIdCounter_ = 0;

    // Ленивый рендер: кэш блоков по id, сбрасывается при правке/удалении.
    mutable MarkdownRenderer renderer_;
    mutable QHash<qint64, QVariantList> rendered_;
};

} // namespace grogar::chat