#pragma once
// Схема БД (спека §18 дословно), миграции через meta.schema_version, bootstrap.
#include "db.h"

namespace grogar {

inline constexpr int kSchemaVersion = 1;

// Применяет миграции до kSchemaVersion. Свежая БД: создаёт все таблицы и meta.
// Идемпотентна: повторный вызов на актуальной схеме — no-op.
Status migrate(Db& db);

// Системные записи (идемпотентно): роли @everyone (id=1) и owner (id=2),
// корневая категория «Общее» (id=1, неудаляемая). Вызывается после migrate().
Status bootstrap(Db& db);

// migrate + bootstrap одной транзакцией.
Status initialize(Db& db);

Result<std::string> serverId(Db& db);          // случайный id при первой миграции
Result<std::string> serverName(Db& db);
Status setServerName(Db& db, std::string_view name);
Result<std::string> tlsFingerprint(Db& db);
Status setTlsFingerprint(Db& db, std::string_view fp);

} // namespace grogar