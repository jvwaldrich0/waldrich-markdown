// SPDX-License-Identifier: GPL-3.0-or-later
#include "book.h"

#include <QRegularExpression>
#include <QStringDecoder>
#include <algorithm>
#include <array>
#include <bit>
#include <md4c.h>

using namespace Qt::StringLiterals;

static constexpr int Deepest = 24; // boxes in boxes; what is deeper is shown at this depth

int Book::blockAt(int pos) const
{
    const auto it = std::ranges::upper_bound(blocks, pos, {}, &Block::at);
    return it == blocks.begin() ? 0 : int(it - blocks.begin()) - 1;
}

QString Book::slug(const QString &text)
{
    QString s;
    for (const QChar c : text.trimmed().toLower())
        if (c == u' ')
            s += u'-';
        else if (c.isLetterOrNumber() || c.isMark() || c.isSurrogate() || c == u'-' || c == u'_')
            s += c;
    return s;
}

int Book::anchor(const QString &name) const
{
    const auto it = anchors.constFind(name);
    return it != anchors.cend() ? *it : anchors.value(slug(name), -1);
}

bool Book::isImage(const QString &name)
{
    static const QStringList Kinds{u"png"_s, u"jpg"_s, u"jpeg"_s, u"gif"_s, u"webp"_s, u"svg"_s, u"bmp"_s, u"avif"_s, u"jxl"_s, u"ico"_s, u"tif"_s, u"tiff"_s};
    return Kinds.contains(name.section(u'.', -1).toLower());
}

namespace
{
// &name; and &#1; to letters. What isn't known stays as it is.
QString entity(QStringView e)
{
    static const QHash<QString, char16_t> Known = [] {
        QHash<QString, char16_t> all;
        const auto from = [&](char16_t first, const char *names) {
            for (const QByteArray &name : QByteArray(names).split(' '))
                all.insert(QString::fromLatin1(name), first++);
        };
        from(0xA0, "nbsp iexcl cent pound curren yen brvbar sect uml copy ordf laquo not shy reg macr deg plusmn sup2 sup3 acute micro para middot cedil sup1 ordm raquo frac14 frac12 frac34 iquest "
                   "Agrave Aacute Acirc Atilde Auml Aring AElig Ccedil Egrave Eacute Ecirc Euml Igrave Iacute Icirc Iuml ETH Ntilde Ograve Oacute Ocirc Otilde Ouml times Oslash Ugrave Uacute Ucirc Uuml Yacute THORN szlig "
                   "agrave aacute acirc atilde auml aring aelig ccedil egrave eacute ecirc euml igrave iacute icirc iuml eth ntilde ograve oacute ocirc otilde ouml divide oslash ugrave uacute ucirc uuml yacute thorn yuml");
        from(0x391, "Alpha Beta Gamma Delta Epsilon Zeta Eta Theta Iota Kappa Lambda Mu Nu Xi Omicron Pi Rho - Sigma Tau Upsilon Phi Chi Psi Omega");
        from(0x3B1, "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu nu xi omicron pi rho sigmaf sigma tau upsilon phi chi psi omega");
        from(0x2190, "larr uarr rarr darr harr");
        for (const auto &[name, c] : std::initializer_list<std::pair<const char *, char16_t>>{{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"sbquo", 0x201A}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bdquo", 0x201E}, {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"bull", 0x2022}, {"dagger", 0x2020}, {"permil", 0x2030}, {"euro", 0x20AC}, {"trade", 0x2122}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}, {"zwnj", 0x200C}, {"zwj", 0x200D}, {"minus", 0x2212}, {"infin", 0x221E}, {"ne", 0x2260}, {"le", 0x2264}, {"ge", 0x2265}, {"asymp", 0x2248}, {"sum", 0x2211}, {"radic", 0x221A}, {"part", 0x2202}, {"check", 0x2713}, {"cross", 0x2717}, {"star", 0x2606}, {"starf", 0x2605}, {"hearts", 0x2665}, {"OElig", 0x152}, {"oelig", 0x153}, {"Scaron", 0x160}, {"scaron", 0x161}, {"rArr", 0x21D2}, {"lArr", 0x21D0}, {"hArr", 0x21D4}, {"num", '#'}, {"lbrack", '['}, {"rbrack", ']'}, {"ast", '*'}, {"lowbar", '_'}, {"vert", '|'}, {"grave", '`'}, {"bsol", '\\'}, {"NewLine", ' '}, {"Tab", ' '}})
            all.insert(QString::fromLatin1(name), c);
        return all;
    }();
    const QStringView name = e.sliced(1).chopped(1);
    if (name.startsWith(u'#')) {
        bool ok;
        const bool hex = name.size() > 1 && (name[1] == u'x' || name[1] == u'X');
        const uint c = name.sliced(hex ? 2 : 1).toUInt(&ok, hex ? 16 : 10);
        return !ok || !c || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000) ? QString(QChar::ReplacementCharacter) : QString::fromUcs4(reinterpret_cast<const char32_t *>(&c), 1);
    }
    const auto it = Known.constFind(name.toString());
    return it == Known.cend() ? e.toString() : QString(QChar(*it));
}

QString withoutEntities(QStringView s)
{
    QString out;
    for (qsizetype i = 0; i < s.size(); ++i) {
        const qsizetype end = s[i] == u'&' ? s.sliced(i, qMin<qsizetype>(40, s.size() - i)).indexOf(u';') : -1;
        const bool good = end > 1 && std::ranges::all_of(s.sliced(i + 1, end - 1), [](QChar c) { return c == u'#' || (c.unicode() < 128 && c.isLetterOrNumber()); });
        if (good) {
            out += entity(s.sliced(i, end + 1));
            i += end;
        } else {
            out += s[i];
        }
    }
    return out;
}

struct Tag {
    QString name; // in small letters
    bool closing = false;
    QHash<QString, QString> with;
};

// The tag that starts at i, and i after it. False if this isn't one.
bool tagAt(QStringView s, qsizetype &i, Tag &tag)
{
    qsizetype p = i + 1;
    tag = {};
    if (p < s.size() && s[p] == u'/') {
        tag.closing = true;
        ++p;
    }
    const qsizetype start = p;
    while (p < s.size() && s[p].unicode() < 128 && (s[p].isLetterOrNumber() || (p > start && s[p] == u'-')))
        ++p;
    if (p == start || !s[start].isLetter())
        return false;
    tag.name = s.sliced(start, p - start).toString().toLower();
    while (p < s.size() && s[p] != u'>') {
        if (s[p] == u'<') // else a long row of these would be read to the end from each of them
            return false;
        const qsizetype from = p;
        while (p < s.size() && !s[p].isSpace() && s[p] != u'=' && s[p] != u'>' && s[p] != u'/' && s[p] != u'<')
            ++p;
        const QStringView name = s.sliced(from, p - from);
        if (name.isEmpty()) {
            ++p;
            continue;
        }
        while (p < s.size() && s[p].isSpace())
            ++p;
        QStringView value;
        if (p < s.size() && s[p] == u'=') {
            for (++p; p < s.size() && s[p].isSpace();)
                ++p;
            if (p < s.size() && (s[p] == u'"' || s[p] == u'\'')) {
                const qsizetype end = s.indexOf(s[p], p + 1);
                if (end < 0)
                    return false;
                value = s.sliced(p + 1, end - p - 1);
                p = end + 1;
            } else {
                const qsizetype at = p;
                while (p < s.size() && !s[p].isSpace() && s[p] != u'>')
                    ++p;
                value = s.sliced(at, p - at);
            }
        }
        if (tag.with.size() < 32)
            tag.with.insert(name.toString().toLower(), withoutEntities(value));
    }
    if (p >= s.size())
        return false;
    i = p + 1;
    return true;
}

double measure(const QString &s) // 120, 120px or 50%
{
    static const QRegularExpression form(u"^\\s*(\\d{1,5})(?:\\.\\d+)?\\s*(px|%)?\\s*$"_s);
    const auto match = form.match(s);
    return !match.hasMatch() ? 0 : match.captured(2) == "%"_L1 ? -qBound(1, match.captured(1).toInt(), 100) / 100. : match.captured(1).toInt();
}

constexpr char Embed = 0x1A; // in place of the ! before [[a name]]

class Maker
{
public:
    Maker(Book &book, const QByteArray &bytes, const std::atomic_bool *stop)
        : b(book)
        , m_bytes(bytes)
        , m_stop(stop)
    {
    }
    bool run(int skip)
    {
        if (skip)
            properties(QString::fromUtf8(m_bytes.first(skip)));
        MD_PARSER parser{};
        parser.flags = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS | MD_FLAG_PERMISSIVEAUTOLINKS | MD_FLAG_WIKILINKS | MD_FLAG_FOOTNOTES | MD_FLAG_HIGHLIGHT | MD_FLAG_LATEXMATHSPANS;
        parser.enter_block = [](MD_BLOCKTYPE type, void *detail, void *me) { return static_cast<Maker *>(me)->enter(type, detail); };
        parser.leave_block = [](MD_BLOCKTYPE type, void *detail, void *me) { return static_cast<Maker *>(me)->leave(type, detail); };
        parser.enter_span = [](MD_SPANTYPE type, void *detail, void *me) { return static_cast<Maker *>(me)->enterSpan(type, detail); };
        parser.leave_span = [](MD_SPANTYPE type, void *detail, void *me) { return static_cast<Maker *>(me)->leaveSpan(type, detail); };
        parser.text = [](MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *me) { return static_cast<Maker *>(me)->letters(type, text, size); };
        if (md_parse(m_bytes.constData() + skip, MD_SIZE(m_bytes.size() - skip), &parser, this))
            return false;
        flush();
        endTable();
        finish();
        if (b.blocks.empty())
            place({.kind = K::Text});
        return true;
    }

private:
    using K = Book::Block;

    // ---- leaves

    void begin(K::Kind kind, int level = 0)
    {
        finish();
        endRow(); // text between the cells of a broken table
        K block{.kind = kind, .level = quint8(level)};
        block.at = int(b.text.size());
        block.span = int(b.spans.size());
        block.box = m_boxes.empty() ? -1 : m_boxes.back();
        block.align = align();
        block.source = m_source;
        m_leaf = block;
        m_open = true;
        m_placed = false;
        m_words = false;
    }

    void place(K block) // it is finished
    {
        const int number = int(b.blocks.size());
        for (int box = block.box; box >= 0; box = b.boxes[box].parent) {
            if (b.boxes[box].first < 0)
                b.boxes[box].first = number;
            b.boxes[box].last = number;
        }
        b.blocks.push_back(block);
    }

    void finish()
    {
        if (!m_open)
            return;
        m_open = false;
        K block = m_leaf;
        if (block.kind == K::Text || block.kind == K::Heading) // no blanks at the ends
            while (b.text.size() > block.at && (b.text.back() == u' ' || b.text.back() == QChar::LineSeparator || b.text.back() == u'\n') && (b.spans.empty() || b.spans.back().end() < b.text.size()))
                b.text.chop(1);
        if (block.kind == K::Code && b.text.size() > block.at && b.text.back() == u'\n')
            b.text.chop(1);
        block.size = int(b.text.size()) - block.at;
        block.spans = int(b.spans.size()) - block.span;
        if (block.kind == K::Text && !block.size && !(block.box >= 0 && b.boxes[block.box].first < 0))
            return; // only tags, or a comment
        if (block.kind == K::Text && block.box >= 0 && b.boxes[block.box].kind == Book::Box::Quote && b.boxes[block.box].first < 0)
            callout(block);
        if (block.kind == K::Heading) {
            QString name = b.text.sliced(block.at, block.size);
            name.remove(QChar::ObjectReplacementCharacter);
            name.replace(QChar::LineSeparator, u' ');
            name = name.trimmed().left(300);
            const QString slug = Book::slug(name);
            QString own = slug;
            for (int &n = m_slugs[slug]; b.anchors.contains(own);)
                own = slug + u'-' + QString::number(++n);
            b.anchors.insert(own, block.at);
            if (!name.isEmpty())
                b.heads.push_back({int(b.blocks.size()), block.level, name});
        }
        if (block.kind == K::Code) {
            b.codes.push_back({m_language, int(b.blocks.size()), 0});
            block.part = int(b.codes.size()) - 1;
        }
        split(block);
        if (block.kind == K::Code)
            b.codes.back().last = int(b.blocks.size()) - 1;
        b.text += u'\n';
        m_source = qMax(m_source, block.source);
    }

    // A block that is too long to be laid out as one becomes many.
    void split(K block)
    {
        const int end = block.end(), lastSpan = block.span + block.spans;
        const bool code = block.kind == K::Code;
        int at = block.at, span = block.span;
        do {
            int to = qMin(end, at + Book::Most);
            if (code) {
                const QStringView part = QStringView(b.text).sliced(at, to - at);
                int lines = 0, cut = -1;
                for (qsizetype i = part.indexOf(u'\n'); i >= 0 && lines < 50; i = part.indexOf(u'\n', i + 1), ++lines)
                    cut = int(i);
                if (cut >= 0 && (to < end || lines == 50))
                    to = at + cut + 1;
                block.lines = lines + 1;
            } else if (to < end) {
                const qsizetype space = QStringView(b.text).sliced(at, to - at).lastIndexOf(u' ');
                if (space > Book::Most / 2)
                    to = at + int(space) + 1;
            }
            if (to < end && b.text[to].isLowSurrogate() && b.text[to - 1].isHighSurrogate())
                --to;
            K part = block;
            part.more = at > block.at;
            part.at = at;
            part.size = to - at;
            while (span < lastSpan && b.spans[span].end() <= at)
                ++span;
            part.span = span;
            int stop = span;
            while (stop < lastSpan && b.spans[stop].at < to)
                ++stop;
            part.spans = stop - span;
            place(part);
            at = to;
        } while (at < end);
    }

    // > [!note] A title
    void callout(K &block)
    {
        static const QRegularExpression form(u"^\\[!([\\w-]{1,30})\\](?:[+-])?[ \\x{2028}]*"_s);
        const auto match = form.matchView(QStringView(b.text).sliced(block.at, qMin(block.size, 60)));
        if (!match.hasMatch())
            return;
        Book::Box &box = b.boxes[block.box];
        box.kind = Book::Box::Callout;
        box.marker = match.captured(1).toLower();
        const int gone = int(match.capturedLength());
        b.text.remove(block.at, gone); // it is at the end, so nothing else moves
        for (size_t i = block.span; i < b.spans.size(); ++i) {
            const int end = qMax(block.at, b.spans[i].end() - gone);
            b.spans[i].at = qMax(block.at, b.spans[i].at - gone);
            b.spans[i].size = end - b.spans[i].at;
        }
        if (int(b.text.size()) == block.at) {
            QString name = box.marker;
            name[0] = name[0].toUpper();
            b.text += name;
        }
        block.kind = K::Title;
        block.size = int(b.text.size()) - block.at;
    }

    // What isn't an embed after all is again what was written.
    static QString unmarked(QString s) { return s.replace(QChar(Embed), u'!'); }

    void put(QStringView given)
    {
        if (given.isEmpty())
            return;
        m_embed = given.back() == QChar(Embed);
        const QString plain = given.contains(QChar(Embed)) ? unmarked(given.toString()) : QString();
        const QStringView s = plain.isEmpty() ? given : plain;
        if (m_alt) {
            b.images.back().alt += s.left(qMax<qsizetype>(0, 2000 - b.images.back().alt.size()));
            return;
        }
        if (!m_open && !m_cell) {
            if (s.trimmed().isEmpty())
                return;
            begin(K::Text);
        }
        const quint16 style = this->style();
        if (style || m_link >= 0)
            span(int(s.size()), style, m_link, -1);
        b.text += s;
    }
    void span(int size, quint16 style, int link, int image)
    {
        const int at = int(b.text.size());
        if (!b.spans.empty() && image < 0) {
            Book::Span &last = b.spans.back();
            if (last.end() == at && last.style == style && last.link == link && last.image < 0 && at > (m_cell ? m_cellAt : m_leaf.at)) {
                last.size += size;
                return;
            }
        }
        b.spans.push_back({at, size, style, link, image});
    }
    void picture() // the last one of the images goes here
    {
        if (!m_open && !m_cell)
            begin(K::Text);
        Book::Image &image = b.images.back();
        static const QRegularExpression size(u"\\|\\s*(\\d{1,5})(?:x(\\d{1,5}))?$"_s); // as Obsidian has it
        if (const auto match = size.match(image.alt); match.hasMatch()) {
            image.width = match.captured(1).toInt();
            image.height = match.captured(2).toInt();
            image.alt.truncate(match.capturedStart());
        }
        span(1, 0, m_link, int(b.images.size()) - 1);
        b.text += QChar(QChar::ObjectReplacementCharacter);
    }

    // ---- styles

    static constexpr int Styles = 11;
    quint16 style() const
    {
        quint16 all = 0;
        for (int i = 0; i < Styles; ++i)
            if (m_styles[i] > 0 || m_tagStyles[i] > 0)
                all |= 1 << i;
        return all;
    }
    static int bit(quint16 style) { return std::countr_zero(style); }

    // ---- boxes

    void enterBox(Book::Box box)
    {
        finish();
        box.parent = m_boxes.empty() ? -1 : m_boxes.back();
        box.depth = box.parent < 0 ? 0 : b.boxes[box.parent].depth + 1;
        if (box.depth >= Deepest) { // it goes into the deepest one
            m_boxes.push_back(box.parent);
            return;
        }
        b.boxes.push_back(std::move(box));
        m_boxes.push_back(int(b.boxes.size()) - 1);
    }
    void leaveBox()
    {
        flush();
        finish();
        if (m_boxes.empty())
            return;
        if (b.boxes[m_boxes.back()].first < 0) { // it has nothing in it, but it is there
            begin(K::Text);
            finish();
        }
        m_boxes.pop_back();
    }

    // ---- tables

    void beginTable(bool meta = false)
    {
        finish();
        Book::Table table;
        table.first = int(b.blocks.size());
        table.meta = meta;
        b.tables.push_back(table);
        m_table = true;
    }
    void endTable()
    {
        if (!m_table)
            return;
        endRow();
        m_table = false;
        Book::Table &table = b.tables.back();
        table.last = int(b.blocks.size()) - 1;
        if (table.last < table.first)
            b.tables.pop_back();
        else
            b.text += u'\n';
    }
    void beginRow(bool head)
    {
        endRow();
        finish();
        m_row = true;
        m_leaf = {.kind = K::Row, .level = quint8(head)};
        m_leaf.at = int(b.text.size());
        m_leaf.span = int(b.spans.size());
        m_leaf.cell = int(b.cells.size());
        m_leaf.box = m_boxes.empty() ? -1 : m_boxes.back();
        m_leaf.part = int(b.tables.size()) - 1;
        m_leaf.source = m_source;
        m_placed = false;
    }
    void endRow()
    {
        if (!m_row)
            return;
        endCell();
        m_row = false;
        K row = m_leaf;
        row.cells = int(b.cells.size()) - row.cell;
        if (!row.cells)
            return;
        row.size = int(b.text.size()) - row.at;
        row.spans = int(b.spans.size()) - row.span;
        m_source = qMax(m_source, row.source);
        const auto cells = std::span(b.cells).subspan(row.cell, row.cells);
        if (std::ranges::any_of(cells, [](const Book::Cell &cell) { return cell.size > Book::Most; })) { // each of them below the other
            for (const Book::Cell cell : std::vector(cells.begin(), cells.end())) {
                K block = row;
                block.kind = K::Text;
                block.level = block.cells = 0;
                block.part = -1;
                block.at = cell.at;
                block.size = cell.size;
                split(block);
            }
        } else {
            auto &columns = b.tables.back().columns;
            if (columns.size() < row.cells)
                columns.resize(row.cells);
            for (int i = 0; i < row.cells; ++i)
                weigh(columns[i], row.cell + i);
            place(row);
        }
        b.text += u'\n';
    }
    void weigh(Book::Column &column, int number)
    {
        const Book::Cell cell = b.cells[number];
        const int weight = cell.size + 60 * int(QStringView(b.text).sliced(cell.at, cell.size).count(QChar::ObjectReplacementCharacter));
        if (weight > column.longest[2].second) {
            column.longest[2] = {number, weight};
            std::ranges::sort(column.longest, std::ranges::greater(), &std::pair<int, int>::second);
        }
        int start = cell.at;
        for (int i = cell.at; i <= cell.at + cell.size; ++i)
            if (i == cell.at + cell.size || b.text[i].isSpace()) {
                if (i - start > column.word.second)
                    column.word = {start, i - start};
                start = i + 1;
            }
    }
    void beginCell(Qt::Alignment align)
    {
        endCell();
        if (!m_row)
            beginRow(false);
        if (int(b.cells.size()) > m_leaf.cell)
            b.text += u'\t';
        m_cell = true;
        m_words = false;
        m_cellAt = int(b.text.size());
        m_cellAlign = align;
    }
    void endCell()
    {
        if (!m_cell)
            return;
        while (b.text.size() > m_cellAt && (b.text.back() == u' ' || b.text.back() == QChar::LineSeparator) && (b.spans.empty() || b.spans.back().end() < b.text.size()))
            b.text.chop(1);
        m_cell = false;
        b.cells.push_back({m_cellAt, int(b.text.size()) - m_cellAt, m_cellAlign});
        endTags();
    }

    // ---- what md4c says

    QString attribute(const MD_ATTRIBUTE &a)
    {
        QString s;
        for (int i = 0; a.text && a.substr_offsets[i] < a.size; ++i) {
            const QByteArrayView part(a.text + a.substr_offsets[i], a.substr_offsets[i + 1] - a.substr_offsets[i]);
            s += a.substr_types[i] == MD_TEXT_ENTITY ? entity(QString::fromUtf8(part)) : a.substr_types[i] == MD_TEXT_NULLCHAR ? QString(QChar::ReplacementCharacter) : QString::fromUtf8(part);
        }
        return unmarked(s);
    }

    int enter(MD_BLOCKTYPE type, void *detail)
    {
        flush();
        switch (type) {
        case MD_BLOCK_QUOTE:
            endTable();
            enterBox({.kind = Book::Box::Quote});
            break;
        case MD_BLOCK_UL:
            endTable();
            finish();
            m_lists.push_back({-1, bool(static_cast<MD_BLOCK_UL_DETAIL *>(detail)->is_tight)});
            break;
        case MD_BLOCK_OL:
            endTable();
            finish();
            m_lists.push_back({static_cast<MD_BLOCK_OL_DETAIL *>(detail)->start, bool(static_cast<MD_BLOCK_OL_DETAIL *>(detail)->is_tight)});
            break;
        case MD_BLOCK_LI: {
            const auto *item = static_cast<MD_BLOCK_LI_DETAIL *>(detail);
            Book::Box box{.kind = Book::Box::Item};
            if (!m_lists.empty()) {
                box.tight = m_lists.back().tight;
                if (m_lists.back().next >= 0)
                    box.marker = QString::number(m_lists.back().next++) + u'.';
            }
            if (item->is_task)
                box.task = item->task_mark == ' ' ? 1 : 2;
            enterBox(box);
            break;
        }
        case MD_BLOCK_HR:
            endTable();
            begin(K::Rule);
            finish();
            break;
        case MD_BLOCK_H:
            endTable();
            begin(K::Heading, static_cast<MD_BLOCK_H_DETAIL *>(detail)->level);
            break;
        case MD_BLOCK_CODE:
            endTable();
            m_language = attribute(static_cast<MD_BLOCK_CODE_DETAIL *>(detail)->lang).left(60);
            begin(K::Code);
            break;
        case MD_BLOCK_HTML:
            m_html = true;
            break;
        case MD_BLOCK_P:
            endTable();
            while (!m_tags.empty() && m_tags.back().first == "p"_L1)
                m_tags.pop_back();
            begin(K::Text);
            break;
        case MD_BLOCK_TABLE:
            endTable();
            beginTable();
            break;
        case MD_BLOCK_TR:
            beginRow(m_inHead);
            break;
        case MD_BLOCK_THEAD:
            m_inHead = true;
            break;
        case MD_BLOCK_TH:
        case MD_BLOCK_TD: {
            const MD_ALIGN align = static_cast<MD_BLOCK_TD_DETAIL *>(detail)->align;
            beginCell(align == MD_ALIGN_CENTER ? Qt::AlignHCenter : align == MD_ALIGN_RIGHT ? Qt::AlignRight : Qt::Alignment());
            break;
        }
        case MD_BLOCK_FOOTNOTE_DEF_SECTION:
            endTable();
            m_tags.clear();
            if (b.blocks.empty() || b.blocks.back().kind != K::Rule) {
                begin(K::Rule);
                finish();
            }
            break;
        case MD_BLOCK_FOOTNOTE_DEF: {
            const auto *note = static_cast<MD_BLOCK_FOOTNOTE_DEF_DETAIL *>(detail);
            enterBox({.kind = Book::Box::Note, .tight = true, .marker = QString::number(note->id) + u'.'});
            b.anchors.insert(u"\1note"_s + QString::number(note->id), int(b.text.size()));
            break;
        }
        default:
            break;
        }
        return stopped();
    }

    int leave(MD_BLOCKTYPE type, void *detail)
    {
        flush();
        switch (type) {
        case MD_BLOCK_UL:
        case MD_BLOCK_OL:
            m_lists.pop_back();
            break;
        case MD_BLOCK_FOOTNOTE_DEF: { // the way back
            if (!m_open && !b.blocks.empty() && b.blocks.back().box == m_boxes.back() && b.blocks.back().kind == K::Text && b.blocks.back().size < Book::Most - 2) {
                m_leaf = b.blocks.back(); // after its last words
                b.blocks.pop_back();
                b.text.chop(1);
                for (int box = m_leaf.box; box >= 0; box = b.boxes[box].parent)
                    if (b.boxes[box].first == int(b.blocks.size()))
                        b.boxes[box].first = -1;
                m_open = true;
            }
            put(u" ");
            b.links.push_back({u"#\1ref"_s + QString::number(static_cast<MD_BLOCK_FOOTNOTE_DEF_DETAIL *>(detail)->id)});
            m_link = int(b.links.size()) - 1;
            put(u"↩");
            m_link = -1;
            leaveBox();
            break;
        }
        case MD_BLOCK_QUOTE:
        case MD_BLOCK_LI:
            endTable();
            leaveBox();
            break;
        case MD_BLOCK_H:
        case MD_BLOCK_P:
        case MD_BLOCK_CODE:
            finish();
            endTags();
            break;
        case MD_BLOCK_HTML:
            finish();
            m_html = false;
            endTags();
            break;
        case MD_BLOCK_THEAD:
            m_inHead = false;
            break;
        case MD_BLOCK_TABLE:
            endTable();
            break;
        case MD_BLOCK_TR:
            endRow();
            break;
        case MD_BLOCK_TH:
        case MD_BLOCK_TD:
            endCell();
            break;
        default:
            break;
        }
        return stopped();
    }

    static quint16 styleOf(MD_SPANTYPE type)
    {
        switch (type) {
        case MD_SPAN_EM: return Book::Italic;
        case MD_SPAN_STRONG: return Book::Bold;
        case MD_SPAN_DEL: return Book::Strike;
        case MD_SPAN_CODE: return Book::Mono;
        case MD_SPAN_MARK: return Book::Marked;
        case MD_SPAN_LATEXMATH: return Book::Formula;
        default: return 0;
        }
    }

    int enterSpan(MD_SPANTYPE type, void *detail)
    {
        flush();
        if (const quint16 style = styleOf(type))
            ++m_styles[bit(style)];
        if (type == MD_SPAN_A) {
            b.links.push_back({attribute(static_cast<MD_SPAN_A_DETAIL *>(detail)->href)});
            m_link = int(b.links.size()) - 1;
        } else if (type == MD_SPAN_IMG) {
            if (m_alt++ == 0)
                b.images.push_back({attribute(static_cast<MD_SPAN_IMG_DETAIL *>(detail)->src), {}});
        } else if (type == MD_SPAN_WIKILINK && !m_alt) {
            const QString target = attribute(static_cast<MD_SPAN_WIKILINK_DETAIL *>(detail)->target);
            const int start = m_cell ? m_cellAt : m_open ? m_leaf.at : int(b.text.size());
            const bool shown = std::exchange(m_embed, false) && b.text.size() > start;
            if (shown) {
                b.text.chop(1);
                if (int(b.spans.size()) > m_leaf.span && b.spans.back().end() > b.text.size() && !--b.spans.back().size)
                    b.spans.pop_back();
            }
            if (shown && Book::isImage(target.section(u'#', 0, 0))) {
                b.images.push_back({target, {}, true});
                m_alt = 1;
                m_wiki = true;
            } else {
                b.links.push_back({target, true});
                m_link = int(b.links.size()) - 1;
            }
        } else if (type == MD_SPAN_FOOTNOTE_REF && !m_alt) {
            const auto *ref = static_cast<MD_SPAN_FOOTNOTE_REF_DETAIL *>(detail);
            if (ref->ref_id == 1)
                b.anchors.insert(u"\1ref"_s + QString::number(ref->id), int(b.text.size()));
            b.links.push_back({u"#\1note"_s + QString::number(ref->id)});
            const int before = std::exchange(m_link, int(b.links.size()) - 1);
            ++m_styles[bit(Book::Sup)];
            put(QString::number(ref->id));
            --m_styles[bit(Book::Sup)];
            m_link = before;
        } else if (type == MD_SPAN_LATEXMATH_DISPLAY) {
            if (m_cell || m_alt || (m_open && m_leaf.kind != K::Text)) {
                ++m_styles[bit(Book::Formula)];
            } else { // as code of its own
                m_language = u"latex"_s;
                m_kept.swap(m_styles);
                begin(K::Code);
                m_display = true;
            }
        }
        return stopped();
    }

    int leaveSpan(MD_SPANTYPE type, void *)
    {
        flush();
        if (const quint16 style = styleOf(type))
            --m_styles[bit(style)];
        if (type == MD_SPAN_A || (type == MD_SPAN_WIKILINK && !m_wiki)) {
            if (!m_alt)
                m_link = -1;
        } else if (type == MD_SPAN_IMG || type == MD_SPAN_WIKILINK) {
            if (--m_alt == 0) {
                if (m_wiki) { // what is said of it is its size, or the name again
                    Book::Image &image = b.images.back();
                    static const QRegularExpression digits(u"^\\d{1,5}(x\\d{1,5})?$"_s);
                    if (digits.match(image.alt).hasMatch())
                        image.alt.prepend(image.from + u'|');
                }
                m_wiki = false;
                picture();
            }
        } else if (type == MD_SPAN_LATEXMATH_DISPLAY) {
            if (m_display) {
                m_display = false;
                m_kept.swap(m_styles);
                m_kept = {};
                const int from = m_leaf.at;
                const QString inside = b.text.sliced(from).trimmed();
                b.text.truncate(from);
                b.text += inside;
                finish();
            } else {
                --m_styles[bit(Book::Formula)];
            }
        }
        return stopped();
    }

    int letters(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size)
    {
        if (type != MD_TEXT_HTML)
            flush();
        if (!m_placed && text >= m_bytes.constData() && text < m_bytes.constData() + m_bytes.size()) {
            m_leaf.source = m_source = int(text - m_bytes.constData());
            m_placed = m_open || m_row;
        }
        const bool raw = m_open && m_leaf.kind == K::Code;
        switch (type) {
        case MD_TEXT_NULLCHAR:
            put(QString(QChar::ReplacementCharacter));
            break;
        case MD_TEXT_BR:
            put(QString(QChar::LineSeparator));
            break;
        case MD_TEXT_SOFTBR:
            if (raw) {
                put(u"\n");
            } else if (m_open && m_leaf.kind == K::Text && m_leaf.box >= 0 && b.boxes[m_leaf.box].kind == Book::Box::Quote && b.boxes[m_leaf.box].first < 0 && !m_alt && QStringView(b.text).sliced(m_leaf.at).startsWith("[!"_L1)) {
                finish(); // the title of a callout is one line
                begin(K::Text);
            } else {
                put(u" ");
            }
            break;
        case MD_TEXT_ENTITY:
            put(entity(QString::fromUtf8(text, size)));
            break;
        case MD_TEXT_HTML:
            m_raw.append(text, size);
            break;
        default:
            put(QString::fromUtf8(text, size));
        }
        return stopped();
    }

    int stopped() const { return m_stop && *m_stop; }

    // ---- raw HTML

    Qt::Alignment align() const
    {
        for (auto it = m_tags.rbegin(); it != m_tags.rend(); ++it)
            if (it->second)
                return it->second == 1 ? Qt::Alignment() : it->second == 2 ? Qt::AlignHCenter : Qt::AlignRight;
        return {};
    }
    static int alignOf(const Tag &tag) // 0 nothing said, 1 left, 2 center, 3 right
    {
        const QString said = (tag.with.value(u"align"_s) + u' ' + tag.with.value(u"style"_s)).toLower();
        const bool style = said.contains("text-align"_L1), given = tag.with.contains(u"align"_s) || style;
        return tag.name == "center"_L1 || (given && said.contains("center"_L1)) ? 2 : given && said.contains("right"_L1) ? 3 : given && said.contains("left"_L1) ? 1 : 0;
    }

    void endTags() // what a tag has begun doesn't leave its paragraph
    {
        m_tagStyles = {};
        m_link = -1;
    }

    void newLine()
    {
        if (m_cell ? b.text.size() > m_cellAt : m_open && b.text.size() > m_leaf.at)
            put(QString(QChar::LineSeparator));
        m_words = false;
    }
    void apart() // a new paragraph, or a new line in a cell
    {
        if (m_cell) {
            if (b.text.size() > m_cellAt && b.text.back() != QChar::LineSeparator)
                newLine();
        } else if (m_html) {
            finish();
        }
        m_words = false;
    }

    void flush()
    {
        if (m_raw.isEmpty())
            return;
        const QString s = unmarked(QString::fromUtf8(m_raw));
        m_raw.clear();
        html(s);
    }

    void words(QStringView s) // between tags, blanks count as one
    {
        QString out;
        for (const QChar c : withoutEntities(s))
            if (c == u' ' || c == u'\n' || c == u'\t' || c == u'\r') {
                m_words = m_words || !out.isEmpty() || (m_cell ? b.text.size() > m_cellAt : m_open && b.text.size() > m_leaf.at);
            } else {
                if (std::exchange(m_words, false) && !(out.isEmpty() && !b.text.isEmpty() && b.text.back() == QChar::LineSeparator))
                    out += u' ';
                out += c == QChar::Null ? QChar(QChar::ReplacementCharacter) : c;
            }
        const bool blank = m_words;
        put(out); // it may begin a block, that forgets this
        m_words = blank;
    }
    void blank()
    {
        if (std::exchange(m_words, false))
            put(u" ");
    }

    void html(QStringView s)
    {
        static const QHash<QString, quint16> Inline{{u"b"_s, Book::Bold}, {u"strong"_s, Book::Bold}, {u"i"_s, Book::Italic}, {u"em"_s, Book::Italic}, {u"cite"_s, Book::Italic}, {u"var"_s, Book::Italic}, {u"u"_s, Book::Under}, {u"ins"_s, Book::Under}, {u"s"_s, Book::Strike}, {u"del"_s, Book::Strike}, {u"strike"_s, Book::Strike}, {u"code"_s, Book::Mono}, {u"tt"_s, Book::Mono}, {u"samp"_s, Book::Mono}, {u"kbd"_s, Book::Key}, {u"mark"_s, Book::Marked}, {u"sub"_s, Book::Sub}, {u"sup"_s, Book::Sup}, {u"small"_s, Book::Small}, {u"summary"_s, Book::Bold}, {u"th"_s, 0}};
        static const QSet<QString> Apart{u"p"_s, u"div"_s, u"center"_s, u"section"_s, u"article"_s, u"header"_s, u"footer"_s, u"main"_s, u"nav"_s, u"aside"_s, u"figure"_s, u"figcaption"_s, u"details"_s, u"summary"_s, u"blockquote"_s, u"address"_s, u"ul"_s, u"ol"_s, u"dl"_s, u"dt"_s, u"dd"_s, u"li"_s, u"html"_s, u"body"_s, u"form"_s, u"fieldset"_s, u"caption"_s};
        static const QSet<QString> Nothing{u"span"_s, u"font"_s, u"big"_s, u"picture"_s, u"source"_s, u"wbr"_s, u"abbr"_s, u"time"_s, u"bdi"_s, u"bdo"_s, u"q"_s, u"dfn"_s, u"label"_s, u"thead"_s, u"tbody"_s, u"tfoot"_s, u"colgroup"_s, u"col"_s, u"ruby"_s, u"rt"_s, u"rp"_s, u"data"_s, u"nobr"_s};
        static const QSet<QString> Foreign{u"script"_s, u"style"_s, u"iframe"_s, u"object"_s, u"embed"_s, u"svg"_s, u"math"_s, u"noscript"_s, u"template"_s, u"textarea"_s, u"title"_s, u"head"_s, u"video"_s, u"audio"_s, u"canvas"_s, u"select"_s, u"button"_s, u"applet"_s, u"xmp"_s, u"noembed"_s, u"noframes"_s, u"plaintext"_s, u"frameset"_s};
        for (qsizetype i = 0; i < s.size();) {
            if (stopped())
                return;
            if (s[i] != u'<') {
                qsizetype end = s.indexOf(u'<', i);
                end = end < 0 ? s.size() : end;
                m_open && m_leaf.kind == K::Code ? put(withoutEntities(s.sliced(i, end - i))) : words(s.sliced(i, end - i));
                i = end;
                continue;
            }
            if (s.sliced(i).startsWith("<!--"_L1)) {
                const qsizetype end = s.indexOf("-->"_L1, i + 4);
                i = end < 0 ? s.size() : end + 3;
                continue;
            }
            if (s.sliced(i).startsWith("<!"_L1) || s.sliced(i).startsWith("<?"_L1)) {
                const qsizetype end = s.indexOf(u'>', i);
                i = end < 0 ? s.size() : end + 1;
                continue;
            }
            const qsizetype start = i;
            Tag tag;
            if (!tagAt(s, i, tag)) {
                words(s.sliced(i, 1));
                ++i;
                continue;
            }
            if (m_open && m_leaf.kind == K::Code && tag.name != "pre"_L1)
                continue;
            for (const QString &key : {u"id"_s, u"name"_s})
                if (const QString name = tag.closing ? QString() : tag.with.value(key); !name.isEmpty() && !b.anchors.contains(name))
                    b.anchors.insert(name, int(b.text.size()));
            const bool block = m_html || m_cell;
            if (tag.name == "br"_L1) {
                newLine();
            } else if (tag.name == "img"_L1) {
                if (!tag.closing && !tag.with.value(u"src"_s).isEmpty()) {
                    blank();
                    b.images.push_back({tag.with.value(u"src"_s).trimmed(), tag.with.value(u"alt"_s).left(2000), false, measure(tag.with.value(u"width"_s)), measure(tag.with.value(u"height"_s))});
                    picture();
                }
            } else if (tag.name == "a"_L1) {
                blank();
                m_link = -1;
                if (!tag.closing && tag.with.contains(u"href"_s)) {
                    b.links.push_back({tag.with.value(u"href"_s).trimmed()});
                    m_link = int(b.links.size()) - 1;
                }
            } else if (tag.name == "hr"_L1 && !m_cell) {
                if (m_html) {
                    begin(K::Rule);
                    finish();
                }
            } else if (tag.name.size() == 2 && tag.name[0] == u'h' && tag.name[1] >= u'1' && tag.name[1] <= u'6' && block) {
                apart();
                if (m_cell) {
                    m_tagStyles[bit(Book::Bold)] = !tag.closing;
                } else if (!tag.closing) {
                    closeTag(tag, true);
                    begin(K::Heading, tag.name[1].digitValue());
                } else {
                    closeTag(tag, false);
                }
            } else if (tag.name == "pre"_L1 && m_html && !m_cell) {
                m_language.clear();
                tag.closing ? finish() : begin(K::Code);
            } else if (tag.name == "table"_L1 && m_html) {
                if (!tag.closing && !m_table)
                    beginTable();
                else if (!tag.closing || m_inner)
                    m_inner += tag.closing ? -1 : 1; // a table in a cell is only its text
                else
                    endTable();
            } else if ((tag.name == "tr"_L1 || tag.name == "td"_L1 || tag.name == "th"_L1) && m_html) {
                if (!m_table || m_inner)
                    apart();
                else if (tag.name == "tr"_L1)
                    tag.closing ? endRow() : beginRow(false);
                else if (tag.closing)
                    endCell();
                else
                    cellOf(tag);
            } else if (Apart.contains(tag.name) && block) {
                apart();
                if (tag.name == "summary"_L1)
                    m_tagStyles[bit(Book::Bold)] = !tag.closing;
                if (!m_cell)
                    closeTag(tag, !tag.closing);
                if (tag.name == "li"_L1 && !tag.closing)
                    put(u"• ");
            } else if (Inline.contains(tag.name)) {
                if (const quint16 style = Inline.value(tag.name)) {
                    if (!tag.closing)
                        blank();
                    int &n = m_tagStyles[bit(style)];
                    n = qBound(0, n + (tag.closing ? -1 : 1), 1000);
                }
            } else if (Foreign.contains(tag.name) && m_html && !m_cell && !tag.closing) { // it is shown as what it is, and does nothing
                const qsizetype end = s.indexOf(QString(u"</"_s + tag.name), i, Qt::CaseInsensitive), stop = end < 0 ? -1 : s.indexOf(u'>', end);
                i = stop < 0 ? s.size() : stop + 1;
                m_language = u"html"_s;
                begin(K::Code);
                put(s.sliced(start, i - start));
                finish();
            } else if (!Nothing.contains(tag.name) && !Apart.contains(tag.name)) {
                blank();
                ++m_tagStyles[bit(Book::Mono)];
                put(s.sliced(start, i - start));
                --m_tagStyles[bit(Book::Mono)];
            }
        }
    }
    void closeTag(const Tag &tag, bool open) // or opens it; for where the text goes
    {
        if (open) {
            if (m_tags.size() < 1000)
                m_tags.emplace_back(tag.name, alignOf(tag));
            return;
        }
        for (size_t i = m_tags.size(); i-- > 0;)
            if (m_tags[i].first == tag.name) {
                m_tags.resize(i);
                return;
            }
    }
    void cellOf(const Tag &tag)
    {
        const int said = alignOf(tag);
        beginCell(said == 2 || (!said && align() == Qt::AlignHCenter) ? Qt::AlignHCenter : said == 3 ? Qt::AlignRight : Qt::Alignment());
        m_leaf.level = tag.name == "th"_L1 && (m_leaf.level || int(b.cells.size()) == m_leaf.cell);
    }

    // ---- the properties at the start

    void properties(const QString &all)
    {
        struct Line {
            QString key, value;
        };
        QList<Line> lines;
        bool simple = true;
        const auto plain = [](QString s) {
            s = s.trimmed();
            if (s.size() > 1 && (s[0] == u'"' || s[0] == u'\'') && s.back() == s[0])
                s = s.sliced(1, s.size() - 2);
            return s;
        };
        const QStringList given = all.split(u'\n');
        for (qsizetype i = 1; i < given.size() - 1 && simple; ++i) {
            const QString line = given[i].endsWith(u'\r') ? given[i].chopped(1) : given[i], inside = line.trimmed();
            if (inside.isEmpty() || inside.startsWith(u'#') || inside == "---"_L1 || inside == "..."_L1)
                continue;
            const qsizetype colon = line.indexOf(u':');
            if (inside.startsWith("- "_L1) && !lines.isEmpty() && !inside.contains(": "_L1)) {
                lines.last().value += (lines.last().value.isEmpty() ? QString() : u", "_s) + plain(inside.sliced(2));
            } else if (colon > 0 && !line[0].isSpace() && (colon + 1 == line.size() || line[colon + 1] == u' ')) {
                QString value = plain(line.sliced(colon + 1));
                if (value.startsWith(u'[') && value.endsWith(u']')) {
                    QStringList parts = value.sliced(1, value.size() - 2).split(u',');
                    for (QString &part : parts)
                        part = plain(part);
                    value = parts.join(u", "_s);
                }
                simple = value != "|"_L1 && value != ">"_L1 && !value.startsWith(u'{');
                lines.append({line.first(colon).trimmed(), value});
            } else {
                simple = false;
            }
        }
        if (!simple) {
            m_language = u"yaml"_s;
            begin(K::Code);
            const qsizetype from = all.indexOf(u'\n') + 1, to = all.trimmed().lastIndexOf(u'\n');
            put(QStringView(all).sliced(from, qMax<qsizetype>(0, to - from)));
            finish();
        } else if (!lines.isEmpty()) {
            beginTable(true);
            for (const Line &line : std::as_const(lines)) {
                beginRow(false);
                beginCell({});
                put(line.key);
                beginCell({});
                put(line.value);
                endRow();
            }
            endTable();
        }
    }

    struct List {
        qint64 next;
        bool tight;
    };

    Book &b;
    const QByteArray &m_bytes;
    const std::atomic_bool *m_stop;
    K m_leaf{};
    bool m_open = false, m_placed = false;
    bool m_table = false, m_row = false, m_inHead = false, m_cell = false;
    int m_inner = 0, m_cellAt = 0, m_source = 0;
    Qt::Alignment m_cellAlign;
    std::vector<int> m_boxes;
    std::vector<List> m_lists;
    std::array<int, Styles> m_styles{}, m_tagStyles{}, m_kept{};
    int m_link = -1, m_alt = 0;
    bool m_wiki = false, m_display = false, m_embed = false;
    bool m_html = false, m_words = false; // in a block of HTML; a blank comes before the next word
    QByteArray m_raw;
    std::vector<std::pair<QString, int>> m_tags;
    QString m_language;
    QHash<QString, int> m_slugs;
};

// The bytes in UTF-8 without a byte order mark.
QByteArray utf8(QByteArray bytes, bool *strange)
{
    if (bytes.startsWith("\xEF\xBB\xBF"))
        bytes.remove(0, 3);
    if (bytes.startsWith("\xFF\xFE") || bytes.startsWith("\xFE\xFF")) {
        QStringDecoder decoder(QStringDecoder::Utf16);
        return QString(decoder(bytes)).toUtf8();
    }
    if (bytes.isValidUtf8())
        return bytes;
    *strange = true;
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = decoder(bytes);
    // an old file of one byte for each letter, or a few broken bytes
    qsizetype letters = 0, lost = 0;
    for (const QChar c : text) {
        lost += c == QChar::ReplacementCharacter;
        letters += c.unicode() > 0x7F && c != QChar::ReplacementCharacter;
    }
    return lost > letters && !bytes.contains('\0') ? QString::fromLatin1(bytes).toUtf8() : text.toUtf8();
}

int frontMatter(const QByteArray &bytes) // its length, or 0
{
    if (!bytes.startsWith("---\n") && !bytes.startsWith("---\r\n"))
        return 0;
    for (qsizetype at = bytes.indexOf('\n') + 1; at > 0 && at < qMin<qsizetype>(bytes.size(), 1 << 16);) {
        const qsizetype end = bytes.indexOf('\n', at), next = end < 0 ? bytes.size() : end + 1;
        const QByteArray line = bytes.sliced(at, next - at).trimmed();
        if (line == "---" || line == "...")
            return int(next);
        if (line.isEmpty() && at == bytes.indexOf('\n') + 1)
            return 0; // only a line
        at = end < 0 ? 0 : next;
    }
    return 0;
}
}

std::shared_ptr<const Book> Book::read(const QByteArray &given, const std::atomic_bool *stop)
{
    auto book = std::make_shared<Book>();
    QByteArray bytes = utf8(given, &book->strange);
    if (!bytes.contains(Embed)) // md4c only sees an image that isn't one in "![[name]]"
        bytes.replace("![[", QByteArray(1, Embed) + "[[");
    book->text.reserve(bytes.size());
    if (!Maker(*book, bytes, stop).run(frontMatter(bytes)) || (stop && *stop))
        return nullptr;
    return book;
}

int Book::lineAt(const QByteArray &given, int source)
{
    bool strange;
    const QByteArray bytes = utf8(given, &strange);
    return 1 + int(std::count(bytes.begin(), bytes.begin() + qBound(qsizetype(0), qsizetype(source), bytes.size()), '\n'));
}
