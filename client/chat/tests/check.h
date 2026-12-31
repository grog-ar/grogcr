#pragma once

// Проверки на assert + CTest (COMMON: без новых фреймворков).
// NDEBUG снимаем принудительно, чтобы assert жил и в RelWithDebInfo.
// Макрос однострочный: backslash-переносы ломались при копировании файла.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstdlib>

namespace grogar::chat::test {

inline void check(bool ok, const char *file, int line, const char *expr)
{
    if (!ok) {
        std::fprintf(stderr, "ПРОВАЛ %s:%d: %s\n", file, line, expr);
        std::fflush(stderr);
        assert(ok);
        std::abort(); // страховка, если assert вдруг собран выключенным
    }
}

} // namespace grogar::chat::test

#define CHECK(cond) ::grogar::chat::test::check(static_cast<bool>(cond), __FILE__, __LINE__, #cond)