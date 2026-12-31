#include "MarkdownRenderer.h"

#include <QIODevice> // QIODevice::ReadOnly: QTextStream тянет лишь forward-declaration
#include <QRegularExpression>
#include <QStringList>
#include <QTextStream>
#include <QUrl>
#include <QVariantMap>

#include <md4qt/doc.h>

namespace grogar::chat {

namespace {

QString esc(const QString &s)
{
    return s.toHtmlEscaped();
}

bool allowedUrl(const QString &url)
{
    const QString scheme = QUrl(url).scheme().toLower();
    return scheme == QStringLiteral("http") || scheme == QStringLiteral("https")
        || scheme == QStringLiteral("mailto") || scheme == QStringLiteral("grogar");
}

// Слот кастомного эмодзи :name: → заглушка-картинка через image-провайдер QML.
// Границы обязательны: время 12:30:45 не превращается в эмодзи.
QString emojiSlots(const QString &escaped)
{
    static const QRegularExpression re(QStringLiteral(
        "(?<![A-Za-z0-9_]):([A-Za-z0-9_+\\-]{1,64}):(?![A-Za-z0-9_])"));
    QString out = escaped;
    out.replace(re, QStringLiteral("<img src=\"image://grogar-emoji/\\1\"/>"));
    return out;
}

QString wrapStyle(int opts, const QString &html)
{
    QString out = html;
    if (opts & MD::StrikethroughText)
        out = QStringLiteral("<s>") + out + QStringLiteral("</s>");
    if (opts & MD::ItalicText)
        out = QStringLiteral("<i>") + out + QStringLiteral("</i>");
    if (opts & MD::BoldText)
        out = QStringLiteral("<b>") + out + QStringLiteral("</b>");
    return out;
}

QString plainText(const MD::Block::Items &items)
{
    QString out;
    for (const auto &item : items) {
        switch (item->type()) {
        case MD::ItemType::Text:
            out += static_cast<const MD::Text *>(item.data())->text();
            break;
        case MD::ItemType::LineBreak:
            out += QLatin1Char(' ');
            break;
        case MD::ItemType::Code:
            out += static_cast<const MD::Code *>(item.data())->text();
            break;
        case MD::ItemType::Math:
            out += QLatin1Char('$') + static_cast<const MD::Math *>(item.data())->expr()
                 + QLatin1Char('$');
            break;
        case MD::ItemType::Link: {
            const auto *l = static_cast<const MD::Link *>(item.data());
            out += l->p() ? plainText(l->p()->items()) : l->text();
            break;
        }
        case MD::ItemType::Image: {
            const auto *img = static_cast<const MD::Image *>(item.data());
            out += img->p() ? plainText(img->p()->items()) : img->text();
            break;
        }
        default: {
            if (const auto *b = dynamic_cast<const MD::Block *>(item.data()))
                out += plainText(b->items());
            break;
        }
        }
    }
    return out;
}

// Картинка → кликабельный чип-плейсхолдер (вложения — отдельный конвейер, волна 2+).
QString imageChip(const MD::Image &img)
{
    const QString alt = img.p() ? plainText(img.p()->items()) : img.text();
    const QString chip = QStringLiteral("[изображение: %1]").arg(alt.isEmpty() ? img.url() : alt);
    if (allowedUrl(img.url()))
        return QStringLiteral("<a href=\"%1\">%2</a>").arg(esc(img.url()), esc(chip));
    return esc(chip);
}

QString inlineHtml(const MD::Block::Items &items, QStringList *mathOut)
{
    QString out;
    for (const auto &item : items) {
        switch (item->type()) {
        case MD::ItemType::Text: {
            const auto *t = static_cast<const MD::Text *>(item.data());
            QString s = emojiSlots(esc(t->text()));
            s.replace(QLatin1Char('\n'), QStringLiteral("<br/>")); // мягкий перенос — как в чате
            out += wrapStyle(t->opts(), s);
            break;
        }
        case MD::ItemType::LineBreak:
            out += QStringLiteral("<br/>");
            break;
        case MD::ItemType::Code: {
            const auto *c = static_cast<const MD::Code *>(item.data());
            out += QStringLiteral("<code>") + esc(c->text()) + QStringLiteral("</code>");
            break;
        }
        case MD::ItemType::Math: {
            const auto *m = static_cast<const MD::Math *>(item.data());
            if (mathOut)
                mathOut->append(m->expr());
            // Резерв $...$: показываем исходник моноширинно, формулу НЕ рендерим.
            out += QStringLiteral("<code>$") + esc(m->expr()) + QStringLiteral("$</code>");
            break;
        }
        case MD::ItemType::Link: {
            const auto *l = static_cast<const MD::Link *>(item.data());
            const QString label = l->img() ? imageChip(*l->img())
                : l->p() ? inlineHtml(l->p()->items(), mathOut)
                : esc(l->text());
            if (allowedUrl(l->url()))
                out += QStringLiteral("<a href=\"%1\">%2</a>").arg(esc(l->url()), label);
            else
                out += label; // запрещённая схема — просто текст, без ссылки
            break;
        }
        case MD::ItemType::Image:
            out += imageChip(*static_cast<const MD::Image *>(item.data()));
            break;
        case MD::ItemType::RawHtml:
            // Сырой HTML запрещён (спека §10): показываем как литеральный текст.
            out += esc(static_cast<const MD::RawHtml *>(item.data())->text());
            break;
        case MD::ItemType::FootnoteRef:
            out += esc(QStringLiteral("[^%1]").arg(
                static_cast<const MD::FootnoteRef *>(item.data())->id()));
            break;
        case MD::ItemType::Anchor:
        case MD::ItemType::PageBreak:
            break;
        default: {
            if (const auto *b = dynamic_cast<const MD::Block *>(item.data()))
                out += inlineHtml(b->items(), mathOut);
            break;
        }
        }
    }
    return out;
}

QVariantList renderBlocks(const MD::Block::Items &items)
{
    QVariantList out;
    for (const auto &item : items) {
        switch (item->type()) {
        case MD::ItemType::Paragraph: {
            const auto *p = static_cast<const MD::Paragraph *>(item.data());
            QStringList math;
            QVariantMap m{
                {QStringLiteral("type"), QStringLiteral("paragraph")},
                {QStringLiteral("html"), inlineHtml(p->items(), &math)}};
            if (!math.isEmpty())
                m.insert(QStringLiteral("math"), math);
            out.append(m);
            break;
        }
        case MD::ItemType::Heading: {
            const auto *h = static_cast<const MD::Heading *>(item.data());
            QStringList math;
            const QString html = h->text() ? inlineHtml(h->text()->items(), &math) : QString();
            QVariantMap m{
                {QStringLiteral("type"), QStringLiteral("heading")},
                {QStringLiteral("level"), h->level()},
                {QStringLiteral("html"), html}};
            if (!math.isEmpty())
                m.insert(QStringLiteral("math"), math);
            out.append(m);
            break;
        }
        case MD::ItemType::Code: {
            const auto *c = static_cast<const MD::Code *>(item.data());
            if (c->isInline()) {
                out.append(QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("paragraph")},
                    {QStringLiteral("html"),
                     QStringLiteral("<code>") + esc(c->text()) + QStringLiteral("</code>")}});
            } else {
                QString text = c->text();
                if (text.endsWith(QLatin1Char('\n')))
                    text.chop(1); // хвостовой перевод строки fences — не часть кода
                out.append(QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("code")},
                    {QStringLiteral("language"), c->syntax()},
                    {QStringLiteral("text"), text}});
            }
            break;
        }
        case MD::ItemType::Math:
            out.append(QVariantMap{
                {QStringLiteral("type"), QStringLiteral("math")},
                {QStringLiteral("tex"), static_cast<const MD::Math *>(item.data())->expr()}});
            break;
        case MD::ItemType::Blockquote:
            out.append(QVariantMap{
                {QStringLiteral("type"), QStringLiteral("quote")},
                {QStringLiteral("blocks"),
                 renderBlocks(static_cast<const MD::Blockquote *>(item.data())->items())}});
            break;
        case MD::ItemType::List: {
            const auto *list = static_cast<const MD::List *>(item.data());
            QVariantList entries;
            bool ordered = false;
            int start = 1;
            bool first = true;
            for (const auto &child : list->items()) {
                if (child->type() != MD::ItemType::ListItem)
                    continue;
                const auto *li = static_cast<const MD::ListItem *>(child.data());
                if (first) {
                    ordered = li->listType() == MD::ListItem::Ordered;
                    start = li->startNumber();
                    first = false;
                }
                QVariantMap entry{{QStringLiteral("blocks"), renderBlocks(li->items())}};
                if (li->isTaskList())
                    entry.insert(QStringLiteral("checked"), li->isChecked());
                entries.append(entry);
            }
            QVariantMap m{
                {QStringLiteral("type"), QStringLiteral("list")},
                {QStringLiteral("ordered"), ordered},
                {QStringLiteral("items"), entries}};
            if (ordered)
                m.insert(QStringLiteral("start"), start);
            out.append(m);
            break;
        }
        case MD::ItemType::Table: {
            const auto *t = static_cast<const MD::Table *>(item.data());
            if (t->isEmpty())
                break;
            QStringList align;
            for (int i = 0; i < t->columnsCount(); ++i) {
                switch (t->columnAlignment(i)) {
                case MD::Table::AlignLeft: align.append(QStringLiteral("left")); break;
                case MD::Table::AlignRight: align.append(QStringLiteral("right")); break;
                case MD::Table::AlignCenter: align.append(QStringLiteral("center")); break;
                }
            }
            QStringList header;
            QVariantList rows;
            QStringList math;
            const auto &trs = t->rows();
            for (qsizetype r = 0; r < trs.size(); ++r) {
                const auto *tr = static_cast<const MD::TableRow *>(trs.at(r).data());
                QStringList cells;
                for (const auto &cell : tr->cells())
                    cells.append(inlineHtml(
                        static_cast<const MD::TableCell *>(cell.data())->items(), &math));
                if (r == 0)
                    header = cells; // GFM: первая строка — заголовок
                else
                    rows.append(cells);
            }
            QVariantMap m{
                {QStringLiteral("type"), QStringLiteral("table")},
                {QStringLiteral("align"), align},
                {QStringLiteral("header"), header},
                {QStringLiteral("rows"), rows}};
            if (!math.isEmpty())
                m.insert(QStringLiteral("math"), math);
            out.append(m);
            break;
        }
        case MD::ItemType::HorizontalLine:
            out.append(QVariantMap{{QStringLiteral("type"), QStringLiteral("hr")}});
            break;
        case MD::ItemType::RawHtml: {
            QString s = esc(static_cast<const MD::RawHtml *>(item.data())->text());
            s.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
            out.append(QVariantMap{
                {QStringLiteral("type"), QStringLiteral("paragraph")},
                {QStringLiteral("html"), s}});
            break;
        }
        case MD::ItemType::Text: {
            QStringList math;
            const QString html = inlineHtml({item}, &math);
            QVariantMap m{
                {QStringLiteral("type"), QStringLiteral("paragraph")},
                {QStringLiteral("html"), html}};
            if (!math.isEmpty())
                m.insert(QStringLiteral("math"), math);
            out.append(m);
            break;
        }
        default:
            // Footnote-определения, YAML, Anchor, PageBreak — не рендерим.
            break;
        }
    }
    return out;
}

} // namespace

MarkdownRenderer::MarkdownRenderer() = default;

QVariantList MarkdownRenderer::render(const QString &markdown)
{
    QString src = markdown;
    QTextStream stream(&src, QIODevice::ReadOnly);
    const auto doc = parser_.parse(stream, QString(), QString());
    if (!doc)
        return {};
    return renderBlocks(doc->items());
}

} // namespace grogar::chat