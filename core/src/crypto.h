#pragma once
// Внутренняя криптография: SHA-256 (свой, без OpenSSL) + Argon2id (libargon2).
#include "grogar/types.h"

namespace grogar {
namespace detail {

std::string sha256Hex(std::string_view data);
Result<std::string> hashPassword(std::string_view pw); // encoded Argon2id
Result<bool> verifyPassword(std::string_view pw, std::string_view encoded);

} // namespace detail
} // namespace grogar