#include "grogar/db.h"
#include <sqlite3.h>
#include <utility>

namespace grogar {

static Error sqlErr(sqlite3* db, const std::string& what) {
    return makeError(ErrorCode::Internal,
                     what + ": " + (db ? sqlite3_errmsg(db) : "sqlite"));
}

// ---- Stmt ----

Stmt::~Stmt() { if (st_) sqlite3_finalize(st_); }

Stmt::Stmt(Stmt&& o) noexcept : st_(o.st_), bindRc_(o.bindRc_) {
    o.st_ = nullptr; o.bindRc_ = SQLITE_OK;
}

Stmt& Stmt::operator=(Stmt&& o) noexcept {
    if (this != &o) {
        if (st_) sqlite3_finalize(st_);
        st_ = o.st_; bindRc_ = o.bindRc_;
        o.st_ = nullptr; o.bindRc_ = SQLITE_OK;
    }
    return *this;
}

Stmt& Stmt::bindInt(int i, std::int64_t v) {
    int rc = sqlite3_bind_int64(st_, i, v);
    if (rc != SQLITE_OK && bindRc_ == SQLITE_OK) bindRc_ = rc;
    return *this;
}

Stmt& Stmt::bindText(int i, std::string_view v) {
    int rc = sqlite3_bind_text(st_, i, v.data(), static_cast<int>(v.size()),
                               SQLITE_TRANSIENT);
    if (rc != SQLITE_OK && bindRc_ == SQLITE_OK) bindRc_ = rc;
    return *this;
}

Stmt& Stmt::bindNull(int i) {
    int rc = sqlite3_bind_null(st_, i);
    if (rc != SQLITE_OK && bindRc_ == SQLITE_OK) bindRc_ = rc;
    return *this;
}

Result<bool> Stmt::step() {
    if (!st_) return makeError(ErrorCode::Internal, "Stmt пуст");
    if (bindRc_ != SQLITE_OK)
        return sqlErr(sqlite3_db_handle(st_), "привязка параметра");
    int rc = sqlite3_step(st_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    return sqlErr(sqlite3_db_handle(st_), "sqlite3_step");
}

Status Stmt::run() {
    auto r = step();
    if (!r.ok()) return std::move(r).error();
    if (r.value())
        return makeError(ErrorCode::Internal, "run(): запрос вернул строку");
    return okStatus();
}

std::int64_t Stmt::colInt(int i) const { return sqlite3_column_int64(st_, i); }

std::string Stmt::colText(int i) const {
    const unsigned char* p = sqlite3_column_text(st_, i);
    int n = sqlite3_column_bytes(st_, i);
    if (!p || n <= 0) return {};
    return std::string(reinterpret_cast<const char*>(p), static_cast<std::size_t>(n));
}

std::optional<std::int64_t> Stmt::colOptInt(int i) const {
    if (sqlite3_column_type(st_, i) == SQLITE_NULL) return std::nullopt;
    return sqlite3_column_int64(st_, i);
}

bool Stmt::colIsNull(int i) const {
    return sqlite3_column_type(st_, i) == SQLITE_NULL;
}

Status Stmt::reset() {
    bindRc_ = SQLITE_OK;
    int rc = sqlite3_reset(st_);
    sqlite3_clear_bindings(st_);
    if (rc != SQLITE_OK)
        return sqlErr(sqlite3_db_handle(st_), "sqlite3_reset");
    return okStatus();
}

// ---- Db ----

Result<Db> Db::open(const std::string& path) {
    sqlite3* raw = nullptr;
    int rc = sqlite3_open_v2(path.c_str(), &raw,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                                 SQLITE_OPEN_FULLMUTEX,
                             nullptr);
    if (rc != SQLITE_OK) {
        Error e = sqlErr(raw, "открытие БД " + path);
        if (raw) sqlite3_close(raw);
        return e;
    }
    Db db;
    db.db_ = raw;
    // Прагмы проекта: WAL, FK, бюджет кэша ~8 МиБ, без mmap (AGENT_CORE).
    Status s = db.exec(
        "PRAGMA journal_mode=WAL;"
        "PRAGMA foreign_keys=ON;"
        "PRAGMA cache_size=-8000;"
        "PRAGMA mmap_size=0;"
        "PRAGMA busy_timeout=5000;"
        "PRAGMA synchronous=NORMAL;");
    if (!s.ok()) {
        Error e = std::move(s).error();
        sqlite3_close(raw);
        db.db_ = nullptr;
        return e;
    }
    return db;
}

Db::~Db() { if (db_) sqlite3_close(db_); }

Db::Db(Db&& o) noexcept : db_(o.db_), txDepth_(o.txDepth_) {
    o.db_ = nullptr; o.txDepth_ = 0;
}

Db& Db::operator=(Db&& o) noexcept {
    if (this != &o) {
        if (db_) sqlite3_close(db_);
        db_ = o.db_; txDepth_ = o.txDepth_;
        o.db_ = nullptr; o.txDepth_ = 0;
    }
    return *this;
}

Status Db::exec(std::string_view sql) {
    std::string z(sql);
    char* msg = nullptr;
    int rc = sqlite3_exec(db_, z.c_str(), nullptr, nullptr, &msg);
    if (rc != SQLITE_OK) {
        std::string m = msg ? msg : "sqlite";
        sqlite3_free(msg);
        return makeError(ErrorCode::Internal, "exec: " + m);
    }
    return okStatus();
}

Result<Stmt> Db::prepare(std::string_view sql) {
    sqlite3_stmt* st = nullptr;
    int rc = sqlite3_prepare_v2(db_, sql.data(), static_cast<int>(sql.size()),
                                &st, nullptr);
    if (rc != SQLITE_OK) return sqlErr(db_, "prepare");
    return Stmt(st);
}

std::int64_t Db::lastInsertRowid() { return sqlite3_last_insert_rowid(db_); }
int Db::changes() { return sqlite3_changes(db_); }
std::string Db::lastError() { return sqlite3_errmsg(db_); }

// ---- Tx ----

Tx::Tx(Db& db) : db_(&db), depth_(db.txDepth_) {
    Status s = depth_ == 0
                   ? db.exec("BEGIN IMMEDIATE")
                   : db.exec("SAVEPOINT grogar_sp_" + std::to_string(depth_));
    if (!s.ok()) {
        beginFailed_ = true;
        beginErr_ = std::move(s).error();
        return;
    }
    ++db_->txDepth_;
    done_ = false;
}

Tx::~Tx() { rollback(); }

Status Tx::commit() {
    if (done_) {
        if (beginFailed_) return beginErr_;
        return okStatus();
    }
    Status s = depth_ == 0
                   ? db_->exec("COMMIT")
                   : db_->exec("RELEASE grogar_sp_" + std::to_string(depth_));
    if (!s.ok()) return s;
    --db_->txDepth_;
    done_ = true;
    return okStatus();
}

void Tx::rollback() {
    if (done_) return;
    if (depth_ == 0) {
        (void)db_->exec("ROLLBACK");
    } else {
        (void)db_->exec("ROLLBACK TO grogar_sp_" + std::to_string(depth_));
        (void)db_->exec("RELEASE grogar_sp_" + std::to_string(depth_));
    }
    --db_->txDepth_;
    done_ = true;
}

} // namespace grogar