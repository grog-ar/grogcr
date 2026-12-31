#include "grogar/schema.h"
#include "grogar/perms.h"
#include "util.h"

namespace grogar {

extern const char kSchemaSql[]; // schema_sql.cpp (генерируется из schema.sql)

namespace {

Result<bool> metaExists(Db& db) {
    auto st = db.prepare(
        "SELECT 1 FROM sqlite_master WHERE type='table' AND name='meta'");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().step();
    if (!row.ok()) return std::move(row).error();
    return row.value();
}

Result<int> schemaVersion(Db& db) {
    auto st = db.prepare("SELECT schema_version FROM meta WHERE id=1");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value())
        return makeError(ErrorCode::Internal, "meta пуста: БД повреждена");
    return static_cast<int>(st.value().colInt(0));
}

Result<std::string> metaText(Db& db, const char* col) {
    auto st = db.prepare(std::string("SELECT ") + col + " FROM meta WHERE id=1");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value())
        return makeError(ErrorCode::NotFound, "meta не инициализирована (migrate?)");
    return st.value().colText(0);
}

Status setMetaText(Db& db, const char* col, std::string_view v) {
    auto st = db.prepare(std::string("UPDATE meta SET ") + col + "=? WHERE id=1");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindText(1, v).run();
    if (!r.ok()) return r;
    if (db.changes() == 0)
        return makeError(ErrorCode::NotFound, "meta не инициализирована (migrate?)");
    return okStatus();
}

} // namespace

Status migrate(Db& db) {
    auto exists = metaExists(db);
    if (!exists.ok()) return std::move(exists).error();

    if (!exists.value()) {
        auto sid = detail::randomHex(16); // 128 бит
        if (!sid.ok()) return std::move(sid).error();
        Tx tx(db);
        if (!tx.active()) return tx.commit();
        Status s = db.exec(kSchemaSql);
        if (!s.ok()) return s;
        auto st = db.prepare(
            "INSERT INTO meta(id,schema_version,server_id) VALUES (1,?,?)");
        if (!st.ok()) return std::move(st).error();
        s = st.value().bindInt(1, kSchemaVersion).bindText(2, sid.value()).run();
        if (!s.ok()) return s;
        return tx.commit();
    }

    auto ver = schemaVersion(db);
    if (!ver.ok()) return std::move(ver).error();
    if (ver.value() > kSchemaVersion)
        return makeError(ErrorCode::Internal,
                         "схема БД новее кода (миграции назад не поддерживаются)");
    if (ver.value() == kSchemaVersion) return okStatus();
    // Миграции v1→v2… добавляются сюда массивом {версия, SQL} (additive).
    return makeError(ErrorCode::Internal, "нет пути миграции с версии " +
                                              std::to_string(ver.value()));
}

Status bootstrap(Db& db) {
    Tx tx(db);
    if (!tx.active()) return tx.commit();
    auto r1 = db.prepare(
        "INSERT OR IGNORE INTO roles(id,parent_id,position,name,global_perms,flags)"
        " VALUES (1,NULL,0,'@everyone',?,1),(2,NULL,1,'owner',?,1)");
    if (!r1.ok()) return std::move(r1).error();
    Status s = r1.value()
                   .bindInt(1, static_cast<std::int64_t>(kDefaultEveryonePerms))
                   .bindInt(2, static_cast<std::int64_t>(kAllPerms))
                   .run();
    if (!s.ok()) return s;
    auto r2 = db.prepare(
        "INSERT OR IGNORE INTO nodes(id,parent_id,type,name,position)"
        " VALUES (1,NULL,'category','Общее',0)");
    if (!r2.ok()) return std::move(r2).error();
    s = r2.value().run();
    if (!s.ok()) return s;
    return tx.commit();
}

Status initialize(Db& db) {
    Tx tx(db);
    if (!tx.active()) return tx.commit();
    Status s = migrate(db);
    if (!s.ok()) return s;
    s = bootstrap(db);
    if (!s.ok()) return s;
    return tx.commit();
}

Result<std::string> serverId(Db& db) { return metaText(db, "server_id"); }
Result<std::string> serverName(Db& db) { return metaText(db, "server_name"); }
Status setServerName(Db& db, std::string_view v) {
    if (v.empty()) return makeError(ErrorCode::InvalidArgument, "имя сервера пусто");
    return setMetaText(db, "server_name", v);
}
Result<std::string> tlsFingerprint(Db& db) { return metaText(db, "tls_fingerprint"); }
Status setTlsFingerprint(Db& db, std::string_view v) {
    return setMetaText(db, "tls_fingerprint", v);
}

} // namespace grogar