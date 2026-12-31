#pragma once
// B47: точная проверка вложенности JSON через SAX (nlohmann), без грубого
// счётчика скобок. Скобки внутри строк глубину не меняют; закрывающие скобки
// в строках больше не маскируют реальную вложенность (обход B9-depth из AGENTS).
// Синтаксические ошибки здесь не диагностируются: их, как и раньше, ловит
// json::parse вызывающего — порядок ошибок B9 сохранён.

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>

namespace jsonguard {

inline constexpr int kMaxDepth = 32;

class DepthCounter : public nlohmann::json_sax<nlohmann::json>
{
public:
    explicit DepthCounter(int maxDepth) : maxDepth_(maxDepth) {}

    bool exceeded() const { return exceeded_; }

    bool null() override { return true; }
    bool boolean(bool) override { return true; }
    bool number_integer(number_integer_t) override { return true; }
    bool number_unsigned(number_unsigned_t) override { return true; }
    bool number_float(number_float_t, const string_t &) override { return true; }
    bool string(string_t &) override { return true; }
    bool binary(binary_t &) override { return true; }
    bool key(string_t &) override { return true; }
    bool start_object(std::size_t) override { return enter(); }
    bool start_array(std::size_t) override { return enter(); }
    bool end_object() override { --depth_; return true; }
    bool end_array() override { --depth_; return true; }
    bool parse_error(std::size_t, const std::string &,
                     const nlohmann::detail::exception &) override { return false; }

private:
    bool enter()
    {
        if (++depth_ > maxDepth_) {
            exceeded_ = true;
            return false; // обход прекращается на первом превышении
        }
        return true;
    }

    int maxDepth_;
    int depth_ = 0;
    bool exceeded_ = false;
};

// true — реальная вложенность превысила maxDepth (соединение рвать).
// false — вложенность в пределах лимита ЛИБО JSON синтаксически битый
// (битый JSON отклонит json::parse вызывающего, как и до B47).
// Двойной разбор (SAX + parse) сознателен: при фрейме ≤16 КиБ (v1) / ≤1 МиБ (v2)
// цена мала, зато не зависим от внутренних detail-парсеров nlohmann.
inline bool depthExceeded(const std::string &text, int maxDepth = kMaxDepth)
{
    DepthCounter sax(maxDepth);
    static_cast<void>(nlohmann::json::sax_parse(text, &sax));
    return sax.exceeded();
}

} // namespace jsonguard