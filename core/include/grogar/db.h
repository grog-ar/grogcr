#pragma once
// Тонкая RAII-обёртка над sqlite3: Db, Stmt, Tx (SAVEPOINT для вложенности).
// Потоковая модель: sqlite открыт в serialized-режиме (FULLMUTEX), но
// транзакции логически не потокобезопасны — владелец сериализует мутации.
#include "types.h"
#include <optional>
#include <string>
#include <string_view>

struct sqlite3;
struct sqlite3_stmt;

namespace grogar {

class Db;

// Подготовленный запрос. Индексы bind — 1-based, col — 0-based (как в sqlite3).
// Ошибки bind накапливаются и всплывают на step()/run().
class Stmt {
public:
    Stmt() = default;
    explicit Stmt(sqlite3_stmt* st) : st_(st) {}
    ~Stmt();
    Stmt(Stmt&& o) noexcept;
    Stmt& operator=(Stmt&& o) noexcept;
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    explicit operator bool() const noexcept { return st_ != nullptr; }

    Stmt& bindInt(int i, std::int64_t v);
    Stmt& bindText(int i, std::string_view v);
    Stmt& bindNull(int i);

    Result<bool> step();  // true = есть строка (SQLITE_ROW), false = DONE
    Status run();         // прогон до DONE; строка результата — ошибка использования

    std::int64_t colInt(int i) const;
    std::string colText(int i) const;
    std::optional<std::int64_t> colOptInt(int i) const; // NULL → nullopt
    bool colIsNull(int i) const;

    Status reset();       // sqlite3_reset + clear_bindings
private:
    sqlite3_stmt* st_ = nullptr;
    int bindRc_ = 0;      // первая ошибка bind (SQLITE_OK == 0)
};

class Db {
public:
    // path=":memory:" допустим (тесты). Прагмы: WAL, foreign_keys=ON,
    // cache_size=-8000, mmap_size=0, busy_timeout=5000, synchronous=NORMAL.
    static Result<Db> open(const std::string& path);
    ~Db();
    Db(Db&& o) noexcept;
    Db& operator=(Db&& o) noexcept;
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;

    sqlite3* handle() noexcept { return db_; }
    Status exec(std::string_view sql);          // скрипт без параметров
    Result<Stmt> prepare(std::string_view sql);
    std::int64_t lastInsertRowid();
    int changes();
    std::string lastError();
private:
    friend class Tx;
    Db() = default;
    sqlite3* db_ = nullptr;
    int txDepth_ = 0; // глубина вложенных Tx (SAVEPOINT)
};

// Транзакция: внешний уровень — BEGIN IMMEDIATE, вложенные — SAVEPOINT.
// Деструктор откатывает, если commit() не вызван. Ошибка BEGIN/SAVEPOINT
// всплывает из commit(); до этого мутации выполнять нельзя (active()==false).
class Tx {
public:
    explicit Tx(Db& db);
    ~Tx();
    Tx(const Tx&) = delete;
    Tx& operator=(const Tx&) = delete;
    bool active() const noexcept { return !done_; }
    Status commit();
    void rollback();
private:
    Db* db_;
    int depth_ = 0;
    bool done_ = true;
    Error beginErr_;
    bool beginFailed_ = false;
};

} // namespace grogar