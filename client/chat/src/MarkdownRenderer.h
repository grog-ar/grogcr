#pragma once

// MarkdownRenderer — md4qt AST → структура блоков для QML-делегатов (спека §10).
// Исходник Markdown хранится отдельно (LocalCache), здесь только рендер-структура.
// Сырой HTML из источника НЕ интерпретируется: экранируется в текст.
//
// Блоки (QVariantMap, ключ "type"):
//  paragraph {html, math?}   — StyledText из белого списка тегов;
//                              math — зарезервированные $...$ (НЕ рендерятся)
//  heading   {level, html, math?}
//  code      {language, text} — моноширинный + «копировать» в QML
//  quote     {blocks}
//  list      {ordered, start?, items:[{blocks, checked?}]} — checked только у task
//  table     {align, header, rows, math?}
//  hr        {}
//  math      {tex}           — блочный резерв $...$ (НЕ рендерится)
//
// Белый список инлайн-тегов: b, i, s, code, br,
//   a href (только http/https/mailto/grogar), img (только image://grogar-emoji/<name>).
// Подчёркивания нет: md4qt TextOption = bold/italic/strikethrough.
// Мягкий перенос строки → <br/> (чат, не документ) — осознанное решение.

#include <QString>
#include <QVariantList>

#include <md4qt/parser.h>

namespace grogar::chat {

class MarkdownRenderer {
public:
    MarkdownRenderer();

    // md4qt по умолчанию: CommonMark + GFM (таблицы, зачёркивание, task lists,
    // автолинки) + инлайн-формулы $...$ — проверено по parser.cpp тега 5.1.3.
    QVariantList render(const QString &markdown);

private:
    MD::Parser parser_;
};

} // namespace grogar::chat