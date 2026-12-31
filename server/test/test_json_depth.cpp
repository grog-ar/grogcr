// Юнит-тест B47: точная глубина JSON (jsonguard::depthExceeded).
// Репро обхода из AGENTS: строка, набитая '}', маскировала вложенность
// грубым счётчиком скобок (ложный МИНУС, не только плюс).
#ifdef NDEBUG
#undef NDEBUG // тест обязан проверять и в RelWithDebInfo
#endif
#include <cassert>

#include "../JsonGuard.h"

#include <cstdio>
#include <string>

namespace {

std::string nested(int levels)
{
    std::string s;
    for (int i = 0; i < levels; ++i)
        s += '[';
    s += '0';
    for (int i = 0; i < levels; ++i)
        s += ']';
    return s;
}

} // namespace

int main()
{
    using jsonguard::depthExceeded;

    // Граница лимита: 32 проходит, 33 — нет (корневой уровень считается).
    assert(!depthExceeded(nested(32)));
    assert(depthExceeded(nested(33)));
    assert(!depthExceeded("{\"a\":{\"b\":[1,2,3]}}"));

    // Ложный плюс старого счётчика: открывающие скобки в строках — не вложенность.
    const std::string bracesInString = "{\"s\":\"" + std::string(5000, '{') + "\"}";
    assert(!depthExceeded(bracesInString));

    // B47-репро: закрывающие скобки в строке уводили счётчик в минус,
    // реальная вложенность 40 проходила предпроверку. Теперь — отклонение.
    const std::string bypass =
        "{\"s\":\"" + std::string(6000, '}') + "\",\"a\":" + nested(40) + "}";
    assert(bypass.size() <= 16 * 1024); // влезает в лимит размера B9 — размер не спасает
    assert(depthExceeded(bypass));

    // Чередование объект/массив до глубины ровно 32, внутри — строка из '}'.
    std::string mixed;
    for (int i = 0; i < 16; ++i)
        mixed += "{\"k\":[";
    mixed += "\"}}}}\"";
    for (int i = 0; i < 16; ++i)
        mixed += "]}";
    assert(!depthExceeded(mixed));
    // Тот же документ с двумя лишними уровнями — отклоняется.
    assert(depthExceeded("{\"k\":[" + mixed + "]}"));

    // Битый JSON — не наша забота: false, дальше сработает json::parse.
    assert(!depthExceeded("{"));
    assert(!depthExceeded(""));
    assert(!depthExceeded("not json"));

    std::puts("test_json_depth: OK");
    return 0;
}