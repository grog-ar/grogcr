#pragma once
// Базовые типы ядра grogar: идентификаторы, время, ошибки, Result.
// Без Qt и сокетов (CONTRACTS §4). Совместимо с C++17, собирается как C++23.
#include <cassert>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace grogar {

using Id = std::int64_t;
using TimeMs = std::int64_t; // Unix epoch, миллисекунды; 0 = «нет значения».

inline TimeMs nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Коды ошибок совпадают с кодами протокола v2 (CONTRACTS §2).
enum class ErrorCode {
    InvalidArgument, // INVALID_ARGUMENT
    Unauthenticated, // UNAUTHENTICATED
    Forbidden,       // FORBIDDEN (perm — имя права)
    NotFound,        // NOT_FOUND
    Conflict,        // CONFLICT
    RateLimited,     // RATE_LIMITED
    ResyncRequired,  // RESYNC_REQUIRED (курсор event_log слишком стар)
    Internal,        // INTERNAL
};

inline const char* codeName(ErrorCode c) noexcept {
    switch (c) {
    case ErrorCode::InvalidArgument: return "INVALID_ARGUMENT";
    case ErrorCode::Unauthenticated: return "UNAUTHENTICATED";
    case ErrorCode::Forbidden:       return "FORBIDDEN";
    case ErrorCode::NotFound:        return "NOT_FOUND";
    case ErrorCode::Conflict:        return "CONFLICT";
    case ErrorCode::RateLimited:     return "RATE_LIMITED";
    case ErrorCode::ResyncRequired:  return "RESYNC_REQUIRED";
    case ErrorCode::Internal:        return "INTERNAL";
    }
    return "INTERNAL";
}

struct Error {
    ErrorCode code = ErrorCode::Internal;
    std::string message; // русское сообщение (журнал/UI)
    std::string perm;    // имя права для FORBIDDEN, иначе пусто
};

inline Error makeError(ErrorCode c, std::string msg) {
    Error e; e.code = c; e.message = std::move(msg); return e;
}
inline Error forbidden(std::string perm, std::string msg) {
    Error e; e.code = ErrorCode::Forbidden; e.message = std::move(msg);
    e.perm = std::move(perm); return e;
}

// Result<T>: либо значение, либо Error. Без исключений через границу API.
template <class T>
class Result {
public:
    Result(T v) : data_(std::move(v)) {}
    Result(Error e) : data_(std::move(e)) {}
    bool ok() const noexcept { return std::holds_alternative<T>(data_); }
    explicit operator bool() const noexcept { return ok(); }
    T& value() & { assert(ok()); return std::get<T>(data_); }
    const T& value() const& { assert(ok()); return std::get<T>(data_); }
    T&& value() && { assert(ok()); return std::get<T>(std::move(data_)); }
    const Error& error() const& { assert(!ok()); return std::get<Error>(data_); }
    Error&& error() && { assert(!ok()); return std::get<Error>(std::move(data_)); }
private:
    std::variant<T, Error> data_;
};

template <>
class Result<void> {
public:
    Result() = default;
    Result(Error e) : err_(std::move(e)) {}
    bool ok() const noexcept { return !err_.has_value(); }
    explicit operator bool() const noexcept { return ok(); }
    const Error& error() const& { assert(!ok()); return *err_; }
    Error&& error() && { assert(!ok()); return std::move(*err_); }
private:
    std::optional<Error> err_;
};

using Status = Result<void>;

inline Status okStatus() { return Status(); }

} // namespace grogar