#pragma once
// Мини-харнесс тестов: assert-макросы + временная БД. Без фреймворков (COMMON).
#include "grogar/types.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "ПРОВАЛ %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                    \
        }                                                                    \
    } while (0)

#define CHECK_OK(expr)                                                       \
    do {                                                                     \
        auto&& _r = (expr);                                                  \
        if (!_r.ok()) {                                                      \
            std::fprintf(stderr, "ПРОВАЛ %s:%d: %s → %s: %s\n", __FILE__, __LINE__, \
                         #expr, grogar::codeName(_r.error().code),           \
                         _r.error().message.c_str());                        \
            std::exit(1);                                                    \
        }                                                                    \
    } while (0)

namespace grogar_test {

// Уникальный путь во временном каталоге (файл удаляется; sqlite создаст заново).
inline std::string tempDbPath() {
    char tpl[] = "/tmp/grogar-core-test-XXXXXX";
    int fd = ::mkstemp(tpl);
    if (fd < 0) { std::perror("mkstemp"); std::exit(1); }
    ::close(fd);
    ::unlink(tpl);
    return std::string(tpl);
}

struct TempDbFiles {
    std::string path;
    explicit TempDbFiles(std::string p) : path(std::move(p)) {}
    ~TempDbFiles() {
        ::unlink(path.c_str());
        ::unlink((path + "-wal").c_str());
        ::unlink((path + "-shm").c_str());
    }
};

} // namespace grogar_test