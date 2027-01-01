#include "grogar/events.h"

namespace grogar {

// Вызывается ВНУТРИ транзакции мутирующего сервиса: событие и данные коммитятся вместе.
Result<std::int64_t> appendEvent(Db& db, std::string_view kind,
                                 std::string_view payloadJson, TimeMs at) {
    auto st = db.prepare("INSERT INTO event_log(at,kind,payload_json) VALUES (?,?,?)");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, at).bindText(2, kind).bindText(3, payloadJson).run();
    if (!r.ok()) return std::move(r).error();
    return db.lastInsertRowid();
}

Result<std::int64_t> latestSeq(Db& db) {
    auto st = db.prepare("SELECT COALESCE(MAX(seq),0) FROM event_log");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().step();
    if (!row.ok()) return std::move(row).error();
    return st.value().colInt(0);
}

Result<SyncPage> readSince(Db& db, std::int64_t since, int limit) {
    if (since < 0)
        return makeError(ErrorCode::InvalidArgument, "курсор since не может быть отрицательным");
    if (limit < 1) limit = 1;
    if (limit > 1000) limit = 1000;

    SyncPage page;
    auto latest = latestSeq(db);
    if (!latest.ok()) return std::move(latest).error();
    page.latestSeq = latest.value();

    auto mn = db.prepare("SELECT COALESCE(MIN(seq),0) FROM event_log");
    if (!mn.ok()) return std::move(mn).error();
    auto mrow = mn.value().step();
    if (!mrow.ok()) return std::move(mrow).error();
    std::int64_t minSeq = mn.value().colInt(0);

    // Дыра между курсором и началом журнала (обрезка) → полный backfill (§17).
    // AUTOINCREMENT не переиспользует seq, поэтому minSeq > since+1 — именно дыра.
    if (since > page.latestSeq) {
        page.resyncRequired = true; // курсор впереди журнала: БД откатилась/заменена
        return page;
    }
    if (since > 0 && (minSeq == 0 || minSeq > since + 1)) {
        page.resyncRequired = true;
        return page;
    }

    auto st = db.prepare(
        "SELECT seq,at,kind,payload_json FROM event_log WHERE seq>? ORDER BY seq ASC LIMIT ?");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, since).bindInt(2, limit);
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        Event e;
        e.seq = st.value().colInt(0);
        e.at = st.value().colInt(1);
        e.kind = st.value().colText(2);
        e.payloadJson = st.value().colText(3);
        page.events.push_back(std::move(e));
    }
    return page;
}

Status pruneBefore(Db& db, std::int64_t seq) {
    Tx tx(db);
    if (!tx.active()) return tx.commit();
    auto st = db.prepare("DELETE FROM event_log WHERE seq<?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, seq).run();
    if (!r.ok()) return r;
    return tx.commit();
}

} // namespace grogar