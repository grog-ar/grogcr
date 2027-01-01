// Тесты рендера: таблица кейсов md → структура блоков (спека §10, AGENT_CHAT).
// Точные сравнения — там, где поведение md4qt предсказуемо; для блочного сырого
// HTML и сносок — толерантные проверки (хвостовые переводы строк не нормируем).
#include "MarkdownRenderer.h"
#include "check.h"

#include <QCoreApplication>
#include <QDebug>
#include <QVariantMap>

using namespace grogar::chat;

namespace {

QVariantMap para(const QString &html)
{
    return {{QStringLiteral("type"), QStringLiteral("paragraph")},
            {QStringLiteral("html"), html}};
}

// Элементы списка собираем хелперами: вложенные инициализаторы с хвостом
// из 6-7 закрывающих скобок хрупки при копировании (T10).
QVariantMap listItem(const QString &text)
{
    return {{QStringLiteral("blocks"), QVariantList{para(text)}}};
}

QVariantMap taskItem(const QString &text, bool checked)
{
    return {{QStringLiteral("blocks"), QVariantList{para(text)}},
            {QStringLiteral("checked"), checked}};
}

// Консоль Windows глотает кириллицу: дампим ASCII с \uXXXX, иначе разбор
// расхождений по логу невозможен (T12). Метки дампа — ASCII намеренно.
QString asciiSafe(const QString &s)
{
    QString out;
    for (QChar c : s) {
        const uint u = c.unicode();
        if (u < 0x20 || u > 0x7E)
            out += QStringLiteral("\\u%1").arg(u, 4, 16, QLatin1Char('0'));
        else
            out += c;
    }
    return out;
}

QString dump(const QVariantList &blocks)
{
    QString s;
    QDebug(&s).noquote() << blocks;
    return asciiSafe(s);
}

int g_case = 0;

void expect(MarkdownRenderer &r, const QString &md, const QVariantList &expected, const char *name)
{
    const int n = ++g_case;
    const auto actual = r.render(md);
    if (actual != expected)
        qDebug().noquote() << "FAIL case" << n << asciiSafe(QString::fromUtf8(name))
                           << "\nMD:" << asciiSafe(md)
                           << "\nEXPECTED:" << dump(expected)
                           << "\nACTUAL:" << dump(actual);
    CHECK(actual == expected);
    qInfo() << "OK: case" << n << name;
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    MarkdownRenderer r;

    expect(r, QString(), {}, "пустой ввод");
    expect(r, QStringLiteral("Привет, мир!"),
           {para(QStringLiteral("Привет, мир!"))}, "абзац");
    expect(r, QStringLiteral("Обычный **жирный** _курсив_ ~~зачёрк~~ `код`"),
           {para(QStringLiteral("Обычный <b>жирный</b> <i>курсив</i> <s>зачёрк</s> <code>код</code>"))},
           "инлайн-стили");
    expect(r, QStringLiteral("***всё***"),
           {para(QStringLiteral("<b><i>всё</i></b>"))}, "жирный+курсив");
    expect(r, QStringLiteral("1 < 2 & 3 > 2"),
           {para(QStringLiteral("1 &lt; 2 &amp; 3 &gt; 2"))}, "экранирование");
    expect(r, QStringLiteral("`<b>`"),
           {para(QStringLiteral("<code>&lt;b&gt;</code>"))}, "код с html");
    expect(r, QStringLiteral("[Grogar](https://github.com/grog-ar/grogcr)"),
           {para(QStringLiteral("<a href=\"https://github.com/grog-ar/grogcr\">Grogar</a>"))}, "ссылка");
    expect(r, QStringLiteral("[x](javascript:alert(1))"),
           {para(QStringLiteral("x"))}, "запрещённая схема");
    expect(r, QStringLiteral("<https://example.com>"),
           {para(QStringLiteral("<a href=\"https://example.com\">https://example.com</a>"))}, "автолинк");
    expect(r, QStringLiteral("![кот](https://x/cat.png)"),
           {para(QStringLiteral("<a href=\"https://x/cat.png\">[изображение: кот]</a>"))}, "картинка-чип");
    expect(r, QStringLiteral("[![кот](https://x/cat.png)](https://example.com)"),
           {para(QStringLiteral("<a href=\"https://example.com\">[изображение: кот]</a>"))},
           "ссылка-картинка");
    expect(r, QStringLiteral("hi :smile: ok"),
           {para(QStringLiteral("hi <img src=\"image://grogar-emoji/smile\"/> ok"))}, "эмодзи-слот");
    expect(r, QStringLiteral("12:30:45"),
           {para(QStringLiteral("12:30:45"))}, "время не эмодзи");
    expect(r, QStringLiteral("a\nb"),
           {para(QStringLiteral("a<br/>b"))}, "мягкий перенос");
    expect(r, QStringLiteral("a\\\nb"),
           {para(QStringLiteral("a<br/>b"))}, "жёсткий перенос");
    expect(r, QStringLiteral("# Заголовок"),
           {QVariantMap{{QStringLiteral("type"), QStringLiteral("heading")},
                        {QStringLiteral("level"), 1},
                        {QStringLiteral("html"), QStringLiteral("Заголовок")}}}, "заголовок");
    expect(r, QStringLiteral("```cpp\nint x;\n```"),
           {QVariantMap{{QStringLiteral("type"), QStringLiteral("code")},
                        {QStringLiteral("language"), QStringLiteral("cpp")},
                        {QStringLiteral("text"), QStringLiteral("int x;")}}}, "код-блок");
    expect(r, QStringLiteral("> цитата"),
           {QVariantMap{{QStringLiteral("type"), QStringLiteral("quote")},
                        {QStringLiteral("blocks"), QVariantList{para(QStringLiteral("цитата"))}}}},
           "цитата");
    expect(r, QStringLiteral("- один\n- два"),
           {QVariantMap{
               {QStringLiteral("type"), QStringLiteral("list")},
               {QStringLiteral("ordered"), false},
               {QStringLiteral("items"), QVariantList{
                   listItem(QStringLiteral("один")),
                   listItem(QStringLiteral("два"))}}}},
           "список");
    expect(r, QStringLiteral("2. b\n3. c"),
           {QVariantMap{
               {QStringLiteral("type"), QStringLiteral("list")},
               {QStringLiteral("ordered"), true},
               {QStringLiteral("start"), 2},
               {QStringLiteral("items"), QVariantList{
                   listItem(QStringLiteral("b")),
                   listItem(QStringLiteral("c"))}}}},
           "нумерованный список");
    expect(r, QStringLiteral("- [x] готово\n- [ ] нет"),
           {QVariantMap{
               {QStringLiteral("type"), QStringLiteral("list")},
               {QStringLiteral("ordered"), false},
               {QStringLiteral("items"), QVariantList{
                   taskItem(QStringLiteral("готово"), true),
                   taskItem(QStringLiteral("нет"), false)}}}},
           "task list");
    expect(r, QStringLiteral("| a | b |\n| --- | :-: |\n| 1 | 2 |"),
           {QVariantMap{{QStringLiteral("type"), QStringLiteral("table")},
                        {QStringLiteral("align"), QStringList{QStringLiteral("left"), QStringLiteral("center")}},
                        {QStringLiteral("header"), QStringList{QStringLiteral("a"), QStringLiteral("b")}},
                        {QStringLiteral("rows"), QVariantList{QStringList{QStringLiteral("1"), QStringLiteral("2")}}}}},
           "таблица");
    {
        QVariantMap mathPara = para(QStringLiteral("<code>$a^2+b^2$</code>"));
        mathPara.insert(QStringLiteral("math"), QStringList{QStringLiteral("a^2+b^2")});
        expect(r, QStringLiteral("$a^2+b^2$"), {mathPara}, "формула-резерв");
    }
    expect(r, QStringLiteral("текст <b>не html</b>"),
           {para(QStringLiteral("текст &lt;b&gt;не html&lt;/b&gt;"))}, "сырой html инлайн");
    expect(r, QStringLiteral("a\n\n---\n\nb"),
           {para(QStringLiteral("a")),
            QVariantMap{{QStringLiteral("type"), QStringLiteral("hr")}},
            para(QStringLiteral("b"))}, "разделитель");

    // Блочный сырой HTML: литеральный текст; точный хвост не нормируем.
    {
        const QString md = QStringLiteral("<div>x</div>");
        const auto blocks = r.render(md);
        const auto m = blocks.isEmpty() ? QVariantMap{} : blocks.at(0).toMap();
        const QString html = m.value(QStringLiteral("html")).toString();
        if (blocks.size() != 1 || m.value(QStringLiteral("type")).toString() != QStringLiteral("paragraph")
            || !html.startsWith(QStringLiteral("&lt;div&gt;")))
            qDebug().noquote() << "FAIL raw-html-block\nMD:" << asciiSafe(md)
                               << "\nACTUAL:" << dump(blocks);
        CHECK(blocks.size() == 1);
        CHECK(m.value(QStringLiteral("type")).toString() == QStringLiteral("paragraph"));
        CHECK(html.startsWith(QStringLiteral("&lt;div&gt;")));
        qInfo() << "OK: сырой html блок";
    }
    // Сноска: id() у md4qt — ключ "#^1/", метку вырезает рендер (T14).
    // Определение сноски блоком не рендерим (волна 1) — проверяем только ссылку.
    {
        const QString md = QStringLiteral("текст[^1]\n\n[^1]: сноска");
        const auto blocks = r.render(md);
        const QString html = blocks.isEmpty() ? QString()
            : blocks.at(0).toMap().value(QStringLiteral("html")).toString();
        if (blocks.isEmpty() || html != QStringLiteral("текст[^1]"))
            qDebug().noquote() << "FAIL footnote\nMD:" << asciiSafe(md)
                               << "\nACTUAL:" << dump(blocks);
        CHECK(!blocks.isEmpty());
        CHECK(html == QStringLiteral("текст[^1]"));
        qInfo() << "OK: сноска";
    }

    qInfo() << "tst_markdownrenderer: все проверки прошли";
    return 0;
}