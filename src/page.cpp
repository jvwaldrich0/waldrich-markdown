// SPDX-License-Identifier: GPL-3.0-or-later
#include "page.h"
#include "files.h"
#include "mark.h"

#include <QClipboard>
#include <QCursor>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <QStyleHints>
#include <cmath>

using namespace Qt::StringLiterals;

using Block = Book::Block;
using Box = Book::Box;

// What is drawn: as long as the text, with a sign for what has no shape of its own.
static QString shown(QString s)
{
    for (qsizetype i = 0; i < s.size(); ++i) {
        const char16_t c = s.at(i).unicode();
        if (c >= 0x20 && c < 0x7F)
            continue;
        if (c == u'\n')
            s[i] = QChar::LineSeparator;
        else if (c < 0x20 && c != u'\t')
            s[i] = QChar(0x2400 + c);
        else if (c == 0x7F)
            s[i] = QChar(0x2421);
        else if (c == 0x2029)
            s[i] = QChar::LineSeparator;
        else if (c == 0xFFFC) // room for an image: a letter like any other, made as wide as it is
            s[i] = QChar(0x25A0);
        else if (QChar(c).isHighSurrogate() && i + 1 < s.size() && s.at(i + 1).isLowSurrogate())
            ++i;
        else if (QChar(c).isSurrogate())
            s[i] = QChar::ReplacementCharacter;
    }
    return s;
}

static int kindOf(QChar c)
{
    return c.isSpace() ? 0 : c.isLetterOrNumber() || c.isMark() || c == u'_' || c.isSurrogate() ? 1 : 2;
}

static QColor tint(QColor color, qreal alpha)
{
    color.setAlphaF(alpha);
    return color;
}

Page::Page(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::BackButton | Qt::ForwardButton);
    setAcceptHoverEvents(true);
    setActiveFocusOnTab(true);
    connect(this, &Page::styleChanged, this, &Page::restyle);
    connect(&m_colors, &Colors::done, this, [this](int code, const Colors::Ranges &ranges) {
        m_ranges[code] = ranges;
        refresh(true);
    });
    m_glide.setDuration(140);
    m_glide.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_glide, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        const qreal now = value.toReal();
        scrollBy(now - std::exchange(m_glided, now));
    });
    restyle();
}

Page::~Page() = default;

void Page::setReader(Reader *reader)
{
    if (reader == m_reader)
        return;
    m_reader = reader;
    if (reader) {
        connect(reader, &Reader::bookChanged, this, &Page::setBook);
        connect(reader, &Reader::moved, this, [this] {
            m_glide.stop();
            m_focus = {};
            m_atEnd = false;
            refresh();
        });
        connect(reader->images(), &Images::changed, this, [this] {
            if (m_atEnd) // and still there when what is above gets higher
                m_reader->place = {int(m_book->blocks.size()) - 1, 1e9};
            m_scaled.clear();
            m_sheets.clear();
            refresh(true);
        });
        setBook(false);
    }
    Q_EMIT readerChanged();
}

void Page::setBook(bool again)
{
    m_book = m_reader->book();
    m_seen.clear(); // these are places in the old one
    m_colors.forget();
    m_ranges.clear();
    m_scaled.clear();
    m_sheets.clear();
    m_glide.stop();
    m_dragging = false;
    m_hover = m_focus = m_down = {};
    m_hoverCode = -1;
    m_atEnd = false;
    if (!again) {
        m_from = m_to = 0;
        m_lookAt = -1;
    }
    m_found.clear();
    m_match = -1;
    if (m_book) {
        m_from = qMin(m_from, int(m_book->text.size()));
        m_to = qMin(m_to, int(m_book->text.size()));
    }
    setPointed({});
    m_heights.clear();
    if (!m_what.isEmpty())
        look(m_what, m_cased, false);
    refresh(true);
    Q_EMIT selectionChanged();
}

void Page::restyle()
{
    m_font = QGuiApplication::font();
    m_font.setPixelSize(m_fontSize);
    m_mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_mono.setPixelSize(qMax(1, qRound(m_fontSize * 0.88)));
    const QFontMetricsF metrics(m_font), mono(m_mono);
    m_em = m_fontSize;
    m_row = std::ceil(metrics.height() * 1.32);
    m_letter = metrics.averageCharWidth();
    m_monoLetter = mono.horizontalAdvance(u'0');
    m_ranges.clear();
    m_colors.forget();
    m_sheets.clear();
    m_scaled.clear();
    m_glyphs.clear();
    m_heights.clear();
    refresh(true);
}

void Page::refresh(bool all)
{
    if (all) {
        m_laid.clear();
        m_end = -1;
    }
    polish();
    update();
}

void Page::geometryChange(const QRectF &now, const QRectF &was)
{
    QQuickPaintedItem::geometryChange(now, was);
    if (now.width() != was.width()) {
        m_heights.clear();
        m_sheets.clear();
        m_scaled.clear();
        refresh(true);
    } else if (now.height() != was.height()) {
        m_end = -1;
        refresh();
    }
}

void Page::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickPaintedItem::itemChange(change, data);
    if (change == ItemDevicePixelRatioHasChanged) {
        m_scaled.clear();
        m_glyphs.clear();
        refresh(true);
    }
}

// ---- where things are

static qreal indentOf(const Box &box) // in letters' size
{
    return box.kind == Box::Item ? 1.75 : box.kind == Box::Note ? 1.9 : box.kind == Box::Callout ? 1.1 : 1.15;
}

qreal Page::indent(int box, qreal *right, qreal *squeezed) const
{
    qreal all = 0, end = 0;
    for (int i = box; i >= 0; i = m_book->boxes[i].parent) {
        all += indentOf(m_book->boxes[i]);
        end += m_book->boxes[i].kind == Box::Callout ? 1 : 0;
    }
    // in a narrow window, and deep inside, there is still room for the text
    const qreal squeeze = qMin(1.0, m_width * 0.5 / qMax(1.0, (all + end) * m_em));
    if (right)
        *right = end * m_em * squeeze;
    if (squeezed)
        *squeezed = squeeze;
    return all * m_em * squeeze;
}

qreal Page::gap(int i) const
{
    const Block &now = m_book->blocks[i];
    if (!i)
        return 0;
    const Block &before = m_book->blocks[i - 1];
    if (now.more || (now.kind == Block::Row && before.kind == Block::Row && now.part == before.part))
        return 0;
    if (before.kind == Block::Title)
        return m_em * 0.35;
    if (now.kind == Block::Heading)
        return m_em * (before.kind == Block::Heading ? 0.9 : now.level <= 2 ? 1.9 : 1.5);
    if (before.kind == Block::Heading)
        return m_em * 0.65;
    if (now.box >= 0 && m_book->boxes[now.box].tight && before.box >= 0)
        return m_em * 0.3;
    return m_em * 0.95;
}

// Images in the text

QString Page::labelOf(int image) const
{
    const Images::One &one = m_reader->images()->at(image);
    const QString alt = m_book->images[image].alt.simplified().left(200);
    const QString name = alt.isEmpty() ? one.address.section(u'/', -1).left(200) : alt;
    if (one.state == Images::Blocked)
        return one.address.left(400);
    if (one.state != Images::Failed)
        return name.isEmpty() ? u"…"_s : name;
    const QString why = one.wrong == Decoder::Missing ? (one.web ? tr("it couldn't be fetched") : tr("there is no such file")) : one.wrong == Decoder::Refused ? tr("this address isn't opened") : one.wrong == Decoder::Slow ? tr("it took too long") : one.wrong == Decoder::Unknown ? tr("this isn't an image that can be shown") : tr("it is damaged");
    return (name.isEmpty() ? QString() : name + u": "_s) + why;
}

QSizeF Page::sizeOf(int image, qreal room) const
{
    const Images::One &one = m_reader->images()->at(image);
    const Book::Image &wanted = m_book->images[image];
    room = qMax<qreal>(8, room);
    if (one.whole.isEmpty()) {
        const QFontMetricsF metrics(m_font);
        return {qMin(room, std::ceil(metrics.horizontalAdvance(labelOf(image)) * 0.86) + m_em * 2.6), m_row + 2};
    }
    const qreal zoom = m_em / 16, w = one.whole.width(), h = one.whole.height();
    qreal width = wanted.width > 0 ? wanted.width * zoom : wanted.width < 0 ? -wanted.width * room : wanted.height > 0 ? wanted.height * zoom * w / h : w * zoom;
    qreal height = wanted.height > 0 && wanted.width > 0 ? wanted.height * zoom : width * h / w;
    if (width > room) {
        height *= room / width;
        width = room;
    }
    return {qMax(1.0, std::round(width)), qBound(1.0, std::round(height), 20000.0)};
}

// Letters

std::unique_ptr<Page::Piece> Page::piece(const Block &block, int at, int size, qreal width, const QFont &font, Qt::Alignment align)
{
    auto made = std::make_unique<Piece>();
    made->at = at;
    made->size = size;
    made->width = width = qMax<qreal>(8, width);
    const bool code = block.kind == Block::Code;
    QString s = m_book->text.sliced(at, size);
    if (code && s.endsWith(u'\n')) // the line goes on in the next part
        s.back() = u' ';
    QTextLayout &layout = made->layout;
    layout.setText(shown(s));
    layout.setFont(font);
    layout.setCacheEnabled(true);
    QTextOption option(align ? align : Qt::Alignment(Qt::AlignLeft));
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    option.setTabStopDistance(m_monoLetter * 4);
    layout.setTextOption(option);

    QList<QTextLayout::FormatRange> formats;
    std::vector<std::pair<int, QSizeF>> images;
    const auto spans = std::span(m_book->spans).subspan(block.span, block.spans);
    for (auto it = std::ranges::upper_bound(spans, at, {}, &Book::Span::end); it != spans.end() && it->at < at + size; ++it) {
        const int from = qMax(at, it->at), to = qMin(at + size, it->end());
        if (from >= to)
            continue;
        QTextCharFormat f;
        if (it->image >= 0) {
            const QSizeF box = sizeOf(it->image, width);
            images.emplace_back(from - at, box);
            made->images.push_back({it->image, QRectF(QPointF(), box)});
            f.setForeground(Qt::transparent);
            f.setFontLetterSpacingType(QFont::AbsoluteSpacing);
            f.setFontLetterSpacing(box.width() - QFontMetricsF(font).horizontalAdvance(QChar(0x25A0)));
            formats.append({from - at, 1, f});
            continue;
        }
        const quint16 style = it->style;
        if (style & (Book::Mono | Book::Key | Book::Formula)) {
            f.setFontFamilies(m_mono.families());
            f.setProperty(QTextFormat::FontPixelSize, qMax(1, qRound(font.pixelSize() * 0.88)));
        }
        if (style & Book::Formula) {
            f.setFontItalic(true);
            f.setForeground(m_dark ? QColor(0xC9, 0xA7, 0xF5) : QColor(0x6D, 0x3F, 0xC0));
        }
        if (style & Book::Bold)
            f.setFontWeight(QFont::Bold);
        if (style & Book::Italic)
            f.setFontItalic(true);
        if (style & Book::Strike) {
            f.setFontStrikeOut(true);
            f.setForeground(tint(m_ink, 0.6));
        }
        if (style & Book::Under)
            f.setFontUnderline(true);
        if (style & Book::Small)
            f.setProperty(QTextFormat::FontPixelSize, qMax(1, qRound(font.pixelSize() * 0.84)));
        if (style & (Book::Sub | Book::Sup))
            f.setVerticalAlignment(style & Book::Sub ? QTextCharFormat::AlignSubScript : QTextCharFormat::AlignSuperScript);
        if (it->link >= 0) {
            f.setForeground(m_dark ? m_accent.lighter(130) : m_accent.darker(112));
            if (it->link == m_hover.link || it->link == m_focus.link)
                f.setFontUnderline(true);
        }
        formats.append({from - at, to - from, f});
    }
    if (code) {
        if (const auto known = m_ranges.constFind(block.part); known != m_ranges.cend()) {
            const int start = m_book->blocks[m_book->codes[block.part].first].at, first = at - start;
            for (auto it = std::ranges::upper_bound(*known, first, {}, [](const auto &range) { return range.start + range.length; }); it != known->cend() && it->start < first + size; ++it) {
                const int from = qMax(first, it->start), to = qMin(first + size, it->start + it->length);
                if (from < to)
                    formats.append({from - first, to - from, it->format});
            }
        }
    }
    layout.setFormats(formats);

    const QFontMetricsF metrics(font);
    const qreal least = block.kind == Block::Heading ? std::ceil(metrics.height() * 1.18) : code ? std::ceil(metrics.height() * 1.28) : m_row;
    size_t image = 0;
    qreal y = 0;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(width);
        const int end = line.textStart() + line.textLength();
        qreal row = qMax(least, std::ceil(line.height())), high = 0;
        for (size_t i = image; i < images.size() && images[i].first < end; ++i)
            high = qMax(high, images[i].second.height());
        const qreal text = std::round((row - line.height()) / 2);
        if (high > 0)
            row = qMax(row, high + 6);
        line.setPosition(QPointF(0, high > 0 ? y + row - line.height() - 3 : y + text));
        for (; image < images.size() && images[image].first < end; ++image) {
            const QSizeF box = images[image].second;
            made->images[image].box = QRectF(QPointF(std::round(line.cursorToX(images[image].first)), y + row - box.height() - 3), box);
        }
        made->rows.emplace_back(y, row);
        y += row;
    }
    layout.endLayout();
    return made;
}

// Tables

Page::Sheet &Page::sheet(int table, qreal room)
{
    if (const auto it = m_sheets.find(table); it != m_sheets.end())
        return *it;
    Sheet made;
    const auto &columns = m_book->tables[table].columns;
    QFont bold = m_font;
    bold.setWeight(QFont::DemiBold);
    const QFontMetricsF metrics(bold);
    const qreal pad = m_em * 1.5, most = m_em * 40;
    QList<qreal> least;
    qreal leastSum = 0;
    for (const Book::Column &column : columns) {
        qreal wide = m_em * 1.2, images = 0;
        for (const auto &[number, weight] : column.longest) {
            if (!weight)
                continue;
            const Book::Cell &cell = m_book->cells[number];
            const QStringView all = QStringView(m_book->text).sliced(cell.at, cell.size);
            if (all.contains(QChar::ObjectReplacementCharacter)) {
                const Block &row = m_book->blocks[m_book->blockAt(cell.at)];
                for (int i = row.span; i < row.span + row.spans; ++i)
                    if (const Book::Span &span = m_book->spans[i]; span.image >= 0 && span.at >= cell.at && span.at < cell.at + cell.size)
                        images = qMax(images, sizeOf(span.image, qMax(m_em * 4, room / columns.size() - pad)).width());
            }
            for (const QStringView part : all.first(qMin<qsizetype>(all.size(), 400)).tokenize(QChar(QChar::LineSeparator)))
                wide = qMax(wide, metrics.horizontalAdvance(part.toString()));
        }
        const qreal word = metrics.horizontalAdvance(m_book->text.sliced(column.word.first, qMin(column.word.second, 40)));
        const qreal natural = std::ceil(qMin(most, qMax(wide, images))) + 2 + pad;
        made.widths.append(natural);
        made.width += natural;
        least.append(qMin(natural, std::ceil(qMax(images, qMin(word, m_em * 9))) + 2 + pad));
        leastSum += least.last();
    }
    if (made.width > room) {
        const qreal share = leastSum >= room ? 0 : (room - leastSum) / (made.width - leastSum);
        made.width = 0;
        for (qsizetype i = 0; i < least.size(); ++i) {
            made.widths[i] = std::floor(least[i] + (made.widths[i] - least[i]) * share);
            made.width += made.widths[i];
        }
    }
    return *m_sheets.insert(table, made);
}

qreal Page::shift(int block, const Laid &laid) const
{
    const Block &b = m_book->blocks[block];
    if (b.kind != Block::Row)
        return 0;
    const auto it = m_sheets.constFind(b.part);
    return it == m_sheets.cend() ? 0 : qBound(0.0, it->left, qMax(0.0, it->width - laid.width));
}

std::shared_ptr<Page::Laid> Page::lay(int i)
{
    if (const auto *known = m_laid.object(i))
        return *known;
    auto laid = std::make_shared<Laid>();
    const Block &b = m_book->blocks[i];
    qreal right = 0;
    laid->left = m_x + indent(b.box, &right);
    laid->width = qMax<qreal>(20, m_x + m_width - right - laid->left);
    qreal y = laid->outer = gap(i) + (i ? 0 : m_em * 1.6);
    qreal below = i + 1 == int(m_book->blocks.size()) ? m_em * 3 : 0;
    for (int box = b.box; box >= 0; box = m_book->boxes[box].parent)
        if (m_book->boxes[box].kind == Box::Callout) {
            y += m_book->boxes[box].first == i ? std::round(m_em * 0.7) : 0;
            below += m_book->boxes[box].last == i ? std::round(m_em * 0.8) : 0;
        }
    const auto add = [&](std::unique_ptr<Piece> piece, qreal x, qreal y) {
        piece->x = x;
        piece->y = y;
        const qreal end = piece->rows.empty() ? y : y + piece->rows.back().first + piece->rows.back().second;
        laid->pieces.push_back(std::move(piece));
        return end;
    };
    switch (b.kind) {
    case Block::Text:
        y = add(piece(b, b.at, b.size, laid->width, m_font, b.align), laid->left, y);
        break;
    case Block::Title: {
        QFont font = m_font;
        font.setWeight(QFont::DemiBold);
        y = add(piece(b, b.at, b.size, laid->width - m_em * 1.7, font, {}), laid->left + m_em * 1.7, y);
        break;
    }
    case Block::Heading: {
        static constexpr qreal Sizes[] = {2, 1.55, 1.27, 1.1, 1, 0.92};
        QFont font = m_font;
        font.setPixelSize(qMax(1, qRound(m_em * Sizes[qBound(1, int(b.level), 6) - 1])));
        font.setWeight(b.level > 2 ? QFont::DemiBold : QFont::Bold);
        y = add(piece(b, b.at, b.size, laid->width, font, b.align), laid->left, y);
        break;
    }
    case Block::Code: {
        const Book::Code &code = m_book->codes[b.part];
        const qreal pad = std::round(m_em * 0.85);
        y += i == code.first ? std::round(m_em * 0.7) : 0;
        y = add(piece(b, b.at, b.size, laid->width - 2 * pad, m_mono, {}), laid->left + pad, y);
        y += i == code.last ? std::round(m_em * 0.75) : 0;
        break;
    }
    case Block::Row: {
        Sheet &sheet = this->sheet(b.part, laid->width);
        const bool meta = m_book->tables[b.part].meta;
        const qreal pad = m_em * 0.75, above = std::round(m_em * (meta ? 0.15 : 0.4));
        QFont font = m_font;
        qreal x = laid->left, end = y + m_row;
        for (int c = 0; c < b.cells; ++c) {
            const Book::Cell &cell = m_book->cells[b.cell + c];
            font.setWeight(b.level || (meta && !c) ? QFont::DemiBold : QFont::Normal);
            laid->rules.push_back(x);
            end = qMax(end, add(piece(b, cell.at, cell.size, sheet.widths[c] - 2 * pad, font, cell.align), x + pad, y + above));
            x += sheet.widths[c];
        }
        laid->rules.push_back(laid->left + sheet.width);
        y = end + above;
        break;
    }
    case Block::Rule:
        y += std::round(m_em * 0.9);
        break;
    }
    laid->height = std::ceil(y + below);
    if (size_t(i) < m_heights.size() && m_heights[i] != float(laid->height)) {
        m_heights[i] = float(laid->height);
        m_summed = false;
    }
    m_laid.insert(i, new std::shared_ptr<Laid>(laid), 1 + b.size / 200);
    return laid;
}

void Page::guess()
{
    const auto &blocks = m_book->blocks;
    std::vector<qreal> insides(m_book->boxes.size()); // the indent of each box, each from the one around it
    for (size_t i = 0; i < insides.size(); ++i) {
        const Box &box = m_book->boxes[i];
        insides[i] = (box.parent < 0 ? 0 : insides[box.parent]) + indentOf(box) * m_em;
    }
    m_heights.resize(blocks.size());
    for (size_t i = 0; i < blocks.size(); ++i) {
        const Block &b = blocks[i];
        const qreal room = qMax(m_width * 0.5, m_width - (b.box < 0 ? 0 : insides[b.box]));
        qreal h = gap(int(i));
        if (b.kind == Block::Code)
            h += qMax<qreal>(b.lines, b.size * m_monoLetter / room) * m_row * 0.8;
        else if (b.kind == Block::Row)
            h += std::ceil(b.size * m_letter / room) * m_row + m_em * 0.8;
        else if (b.kind == Block::Rule)
            h += m_em;
        else
            h += std::ceil(qMax(1, b.size) * m_letter / room) * m_row * (b.kind == Block::Heading ? 1.4 : 1);
        m_heights[i] = float(h);
    }
    m_summed = false;
}

void Page::normalize()
{
    Reader::Place &place = m_reader->place;
    const int count = int(m_book->blocks.size());
    int i = qBound(0, place.block, count - 1);
    qreal y = i == place.block ? place.y : 0;
    while (y < 0 && i > 0)
        y += lay(--i)->height;
    for (qreal h; y > 0 && i + 1 < count && y >= (h = lay(i)->height); ++i)
        y -= h;
    y = qMax<qreal>(0, y);
    if (m_end < 0) { // the last screen
        int last = count - 1;
        qreal left = height() - lay(last)->height;
        while (left > 0 && last > 0)
            left -= lay(--last)->height;
        m_end = last;
        m_endY = qMax<qreal>(0, -left);
    }
    if (i > m_end || (i == m_end && y > m_endY)) {
        i = m_end;
        y = m_endY;
    }
    place = {i, y};
}

void Page::updatePolish()
{
    if (!m_book || !m_reader || width() <= 0 || height() <= 0)
        return;
    const qreal side = qBound(14.0, width() * 0.05, 48.0);
    m_width = std::floor(qMin(width() - 2 * side, m_full ? 1e6 : m_em * 47));
    m_x = std::floor((width() - m_width) / 2);
    if (m_heights.size() != m_book->blocks.size())
        guess();
    normalize();
    m_seen.clear();
    const int count = int(m_book->blocks.size());
    int i = m_reader->place.block;
    for (qreal y = -m_reader->place.y; y < height() && i < count; ++i) {
        const auto laid = lay(i);
        m_seen.append({i, laid, y});
        y += laid->height;
    }
    const qreal ratio = window() ? window()->effectiveDevicePixelRatio() : 1;
    for (const Seen &seen : std::as_const(m_seen)) {
        const Block &b = m_book->blocks[seen.block];
        for (const auto &piece : seen.laid->pieces)
            for (const Shown &image : piece->images) {
                const bool known = !m_reader->images()->at(image.image).whole.isEmpty();
                m_reader->images()->want(image.image, (known ? image.box.size() * ratio : QSizeF(piece->width, qMax(piece->width * 4, 2000.0)) * ratio).toSize());
            }
        if (b.kind == Block::Code && !m_ranges.contains(b.part)) {
            m_ranges.insert(b.part, {}); // asked once
            const Book::Code &code = m_book->codes[b.part];
            const int from = m_book->blocks[code.first].at, to = m_book->blocks[code.last].end();
            if (!code.language.isEmpty() && to - from <= Colors::Most)
                m_colors.ask(b.part, m_book->text.sliced(from, to - from), code.language, m_dark);
        }
    }
    // the first one that isn't almost gone
    int top = m_reader->place.block;
    if (m_seen.size() > 1 && m_seen[0].y + m_seen[0].laid->height < m_em * 2)
        ++top;
    m_reader->seen(top);
    updateBar();
}

void Page::updateBar()
{
    if (!m_summed) {
        m_sums.resize(m_heights.size() + 1);
        double sum = 0;
        for (size_t i = 0; i < m_heights.size(); ++i) {
            m_sums[i] = sum;
            sum += m_heights[i];
        }
        m_sums.back() = sum;
        m_summed = true;
    }
    const qreal end = m_sums[m_end] + m_endY;
    m_part = end <= 0.5 ? 1 : qMin(0.98, height() / (end + height()));
    m_position = end <= 0.5 ? 0 : qBound(0.0, (m_sums[m_reader->place.block] + m_reader->place.y) / end, 1.0);
    Q_EMIT scrolled();
}

void Page::scrollTo(qreal position)
{
    if (!m_book || m_end < 0 || !m_summed)
        return;
    m_glide.stop();
    m_atEnd = position >= 1;
    if (m_atEnd) {
        m_reader->place = {m_end, m_endY};
    } else {
        const qreal wanted = qMax(0.0, position) * (m_sums[m_end] + m_endY);
        const int i = qBound(0, int(std::ranges::upper_bound(m_sums, wanted) - m_sums.begin()) - 1, int(m_heights.size()) - 1);
        const qreal guessed = m_heights[i], inside = wanted - m_sums[i], real = lay(i)->height; // that may be more or less than was guessed
        m_reader->place = {i, inside / qMax(1.0, guessed) * real};
    }
    refresh();
}

void Page::scrollBy(qreal dy)
{
    if (!m_book || m_width <= 0)
        return;
    m_atEnd = false;
    m_reader->place.y += dy;
    normalize();
    refresh();
}

void Page::glide(qreal dy)
{
    if (m_still) {
        scrollBy(dy);
        return;
    }
    const qreal left = m_glide.state() == QAbstractAnimation::Running ? m_glide.endValue().toReal() - m_glided : 0;
    m_glide.stop();
    m_glided = 0;
    m_glide.setStartValue(0.0);
    m_glide.setEndValue(left + dy);
    m_glide.start();
}

std::vector<QRectF> Page::rectsOf(const Piece &piece, qreal x, qreal y, int from, int to) const
{
    std::vector<QRectF> all; // shortcut: one for each row, not exact where the direction of writing changes
    from = qMax(0, from - piece.at);
    to = qMin(piece.size, to - piece.at);
    for (int i = from < to ? piece.layout.lineForTextPosition(from).lineNumber() : INT_MAX; i < piece.layout.lineCount(); ++i) {
        const QTextLine line = piece.layout.lineAt(i);
        const int a = qMax(from, line.textStart()), b = qMin(to, line.textStart() + line.textLength());
        if (line.textStart() >= to)
            break;
        if (a >= b)
            continue;
        const qreal x1 = line.cursorToX(a), x2 = line.cursorToX(b);
        const bool images = piece.rows[i].second > line.height() * 2;
        all.emplace_back(x + piece.x + qMin(x1, x2), y + piece.y + (images ? piece.rows[i].first : line.y() - 1), std::abs(x2 - x1), images ? piece.rows[i].second : line.height() + 2);
    }
    return all;
}

QRectF Page::boxOf(int pos) const
{
    for (const Seen &seen : m_seen)
        for (const auto &piece : seen.laid->pieces)
            if (pos >= piece->at && pos < piece->at + qMax(1, piece->size)) {
                const auto all = rectsOf(*piece, -shift(seen.block, *seen.laid), seen.y, pos, pos + 1);
                return all.empty() ? QRectF(piece->x, seen.y + piece->y, 1, m_row) : all.front();
            }
    return {};
}

void Page::reveal(int pos)
{
    const auto fits = [&](const QRectF &box) { return !box.isEmpty() && box.top() >= m_row && box.bottom() <= height() - m_row; };
    updatePolish();
    if (fits(boxOf(pos)))
        return;
    m_glide.stop();
    const int block = m_book->blockAt(pos);
    m_reader->place = {block, 0};
    const auto laid = lay(block);
    for (const auto &piece : laid->pieces)
        if (pos >= piece->at && pos <= piece->at + piece->size) {
            const int row = piece->layout.lineForTextPosition(pos - piece->at).lineNumber();
            m_reader->place.y = piece->y + piece->rows[row].first;
        }
    m_reader->place.y -= std::round(height() / 3);
    normalize();
    refresh();
}

// ---- drawing

void Page::drawGlyph(QPainter *painter, const char *name, QRectF box, const QColor &color)
{
    static const QHash<QByteArray, const char *> Paths{
        {"lightbulb", "M10.588 21.413Q10 20.825 10 20h4q0 .825-.587 1.413T12 22t-1.412-.587M8 19v-2h8v2zm.25-3q-1.725-1.025-2.738-2.75T4.5 9.5q0-3.125 2.188-5.312T12 2t5.313 2.188T19.5 9.5q0 2.025-1.012 3.75T15.75 16z"},
        {"check-circle", "m10.6 16.6l7.05-7.05l-1.4-1.4l-5.65 5.65l-2.85-2.85l-1.4 1.4zM12 22q-2.075 0-3.9-.788t-3.175-2.137T2.788 15.9T2 12t.788-3.9t2.137-3.175T8.1 2.788T12 2t3.9.788t3.175 2.137T21.213 8.1T22 12t-.788 3.9t-2.137 3.175t-3.175 2.138T12 22"},
        {"feedback", "M2 22V4q0-.825.588-1.412T4 2h16q.825 0 1.413.588T22 4v12q0 .825-.587 1.413T20 18H6zm10-7q.425 0 .713-.288T13 14t-.288-.712T12 13t-.712.288T11 14t.288.713T12 15m-1-4h2V5h-2z"},
        {"warning", "M1 21L12 2l11 19zm11.713-3.287Q13 17.425 13 17t-.288-.712T12 16t-.712.288T11 17t.288.713T12 18t.713-.288M11 15h2v-5h-2z"},
        {"report", "M12 17q.425 0 .713-.288T13 16t-.288-.712T12 15t-.712.288T11 16t.288.713T12 17m-1-4h2V7h-2zm-2.75 8L3 15.75v-7.5L8.25 3h7.5L21 8.25v7.5L15.75 21z"},
        {"bug-report", "M12 21q-1.625 0-3.012-.8T6.8 18H4v-2h2.1q-.075-.5-.088-1T6 14H4v-2h2q0-.5.012-1t.088-1H4V8h2.8q.35-.575.788-1.075T8.6 6.05L7 4.4L8.4 3l2.15 2.15q.7-.225 1.425-.225t1.425.225L15.6 3L17 4.4l-1.65 1.65q.575.375 1.038.862T17.2 8H20v2h-2.1q.075.5.088 1T18 12h2v2h-2q0 .5-.013 1t-.087 1H20v2h-2.8q-.8 1.4-2.187 2.2T12 21m-2-5h4v-2h-4zm0-4h4v-2h-4z"},
        {"help", "M12.838 17.638q.362-.363.362-.888t-.362-.888t-.888-.362t-.887.363t-.363.887t.363.888t.887.362t.888-.363M11.05 14.15h1.85q0-.825.188-1.3t1.062-1.3q.65-.65 1.025-1.238T15.55 8.9q0-1.4-1.025-2.15T12.1 6q-1.425 0-2.312.75T8.55 8.55l1.65.65q.125-.45.563-.975T12.1 7.7q.8 0 1.2.438t.4.962q0 .5-.3.938t-.75.812q-1.1.975-1.35 1.475t-.25 1.825M12 22q-2.075 0-3.9-.787t-3.175-2.138T2.788 15.9T2 12t.788-3.9t2.137-3.175T8.1 2.788T12 2t3.9.788t3.175 2.137T21.213 8.1T22 12t-.788 3.9t-2.137 3.175t-3.175 2.138T12 22"},
        {"format-quote", "M5.7 18L8 14q-1.65 0-2.825-1.175T4 10t1.175-2.825T8 6t2.825 1.175T12 10q0 .575-.137 1.063T11.45 12L8 18zm9 0l2.3-4q-1.65 0-2.825-1.175T13 10t1.175-2.825T17 6t2.825 1.175T21 10q0 .575-.137 1.063T20.45 12L17 18z"},
        {"info", "M11 17h2v-6h-2zm1.713-8.287Q13 8.425 13 8t-.288-.712T12 7t-.712.288T11 8t.288.713T12 9t.713-.288M12 22q-2.075 0-3.9-.788t-3.175-2.137T2.788 15.9T2 12t.788-3.9t2.137-3.175T8.1 2.788T12 2t3.9.788t3.175 2.137T21.213 8.1T22 12t-.788 3.9t-2.137 3.175t-3.175 2.138T12 22"},
        {"content-copy", "M9 18q-.825 0-1.412-.587T7 16V4q0-.825.588-1.412T9 2h9q.825 0 1.413.588T20 4v12q0 .825-.587 1.413T18 18zm-4 4q-.825 0-1.412-.587T3 20V6h2v14h11v2z"},
        {"public", "M8.1 21.213q-1.825-.788-3.175-2.138T2.788 15.9T2 12t.788-3.9t2.137-3.175T8.1 2.788T12 2t3.9.788t3.175 2.137T21.213 8.1T22 12t-.788 3.9t-2.137 3.175t-3.175 2.138T12 22t-3.9-.788M11 19.95V18q-.825 0-1.412-.587T9 16v-1l-4.8-4.8q-.075.45-.137.9T4 12q0 3.025 1.988 5.3T11 19.95m6.9-2.55q1.025-1.125 1.563-2.512T20 12q0-2.45-1.362-4.475T15 4.6V5q0 .825-.587 1.413T13 7h-2v2q0 .425-.288.713T10 10H8v2h6q.425 0 .713.288T15 13v3h1q.65 0 1.175.388T17.9 17.4"},
        {"image", "M5 21q-.825 0-1.412-.587T3 19V5q0-.825.588-1.412T5 3h14q.825 0 1.413.588T21 5v14q0 .825-.587 1.413T19 21zm1-4h12l-3.75-5l-3 4L9 13z"},
        {"broken-image", "M5 21q-.825 0-1.412-.587T3 19v-6.6l3 3l4-4l4 4l4-4l3 3V19q0 .825-.587 1.413T19 21zM5 3h14q.825 0 1.413.588T21 5v6.575l-3-3l-4 4l-4-4l-4 4l-3-3V5q0-.825.588-1.412T5 3"},
        {"check", "m9.55 18l-5.7-5.7l1.425-1.425L9.55 15.15l9.175-9.175L20.15 7.4z"}
    };
    const qreal ratio = painter->device()->devicePixelRatioF();
    const QSize pixels = (box.size() * ratio).toSize();
    QPixmap &kept = m_glyphs[QString::fromLatin1(name) + color.name(QColor::HexArgb) + QString::number(pixels.width())];
    if (kept.isNull()) {
        kept = QPixmap(pixels);
        kept.fill(Qt::transparent);
        QPainter inside(&kept);
        Mark::draw(&inside, QRectF(QPointF(), pixels), QString::fromLatin1(Paths.value(name)), color);
    }
    painter->drawPixmap(box, kept, QRectF(QPointF(), pixels));
}

void Page::drawImage(QPainter *painter, int number, QRectF box)
{
    const Images::One &one = m_reader->images()->at(number);
    const qreal ratio = painter->device()->devicePixelRatioF();
    if (one.image.isNull()) {
        const bool blocked = one.state == Images::Blocked, failed = one.state == Images::Failed;
        const QRectF chip = box.adjusted(0, 1, -2, -1);
        painter->setPen(Qt::NoPen);
        painter->setBrush(tint(blocked ? m_accent : m_ink, blocked ? 0.14 : 0.07));
        painter->drawRoundedRect(chip, qMin(8.0, chip.height() / 2), qMin(8.0, chip.height() / 2));
        const qreal side = qMin(m_em * 1.05, chip.width() - 4);
        drawGlyph(painter, blocked ? "public" : failed ? "broken-image" : "image", QRectF(chip.x() + m_em * 0.5, chip.center().y() - side / 2, side, side), tint(m_ink, 0.62));
        const QRectF room = chip.adjusted(m_em * 1.9, 0, -m_em * 0.5, 0);
        if (room.width() > m_em) {
            QFont font = m_font;
            font.setPixelSize(qMax(1, qRound(m_em * 0.84)));
            painter->setFont(font);
            painter->setPen(tint(m_ink, 0.78));
            painter->drawText(room, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, QFontMetricsF(font).elidedText(shown(labelOf(number)), Qt::ElideMiddle, room.width()));
        }
        return;
    }
    const QSize pixels = (box.size() * ratio).toSize().expandedTo(QSize(1, 1));
    QImage &scaled = m_scaled[number];
    if (scaled.isNull())
        scaled = one.image.size() == pixels ? one.image : one.image.scaled(pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    painter->drawImage(box, scaled);
}

QRectF Page::copyButton(int code) const
{
    qreal top = height(), bottom = -1, right = 0;
    for (const Seen &seen : m_seen)
        if (const Block &b = m_book->blocks[seen.block]; b.kind == Block::Code && b.part == code) {
            top = qMin(top, seen.y + seen.laid->outer);
            bottom = seen.y + seen.laid->height;
            right = seen.laid->left + seen.laid->width;
        }
    if (bottom < 0)
        return {};
    const qreal side = 30;
    return {right - side - 6, qMin(qMax(top, 0.0) + 6, qMax(top + 2, bottom - side - 6)), side, side};
}

struct Look {
    const char *glyph;
    QColor color;
};

static Look lookOf(const QString &kind, bool dark, const QColor &accent)
{
    static const QHash<QString, int> Kinds{{u"tip"_s, 1}, {u"hint"_s, 1}, {u"success"_s, 2}, {u"check"_s, 2}, {u"done"_s, 2}, {u"important"_s, 3}, {u"example"_s, 3}, {u"warning"_s, 4}, {u"attention"_s, 4}, {u"caution"_s, 5}, {u"danger"_s, 5}, {u"error"_s, 5}, {u"failure"_s, 5}, {u"fail"_s, 5}, {u"missing"_s, 5}, {u"bug"_s, 6}, {u"question"_s, 7}, {u"help"_s, 7}, {u"faq"_s, 7}, {u"quote"_s, 8}, {u"cite"_s, 8}};
    const QColor green = dark ? QColor(0x3F, 0xCF, 0x6B) : QColor(0x1A, 0x8A, 0x3C), orange = dark ? QColor(0xFF, 0xA9, 0x2E) : QColor(0xB9, 0x5A, 0x00), red = dark ? QColor(0xFF, 0x6B, 0x63) : QColor(0xD0, 0x2A, 0x1E), purple = dark ? QColor(0xBF, 0x94, 0xFF) : QColor(0x74, 0x3F, 0xD0);
    switch (Kinds.value(kind)) {
    case 1: return {"lightbulb", green};
    case 2: return {"check-circle", green};
    case 3: return {"feedback", purple};
    case 4: return {"warning", orange};
    case 5: return {"report", red};
    case 6: return {"bug-report", red};
    case 7: return {"help", orange};
    case 8: return {"format-quote", dark ? QColor(0xA8, 0xA8, 0xB0) : QColor(0x66, 0x66, 0x70)};
    default: return {"info", dark ? accent.lighter(125) : accent.darker(110)};
    }
}

void Page::paint(QPainter *painter)
{
    if (!m_book || m_seen.isEmpty() || !m_reader || m_seen.last().block >= int(m_book->blocks.size()))
        return;
    painter->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter->setPen(Qt::NoPen);
    const qreal far = 40; // outside of the view, where a box goes on
    const QColor line = tint(m_ink, m_dark ? 0.13 : 0.14);

    // what is behind the text: each box, code and table once, over all of its blocks
    struct Behind {
        int kind, number; // 0 box, 1 code, 2 table
        qreal x, width, top, bottom;
    };
    std::vector<Behind> behind;
    const auto cover = [&](int kind, int number, qreal x, qreal width, qreal top, qreal bottom) {
        for (Behind &one : behind)
            if (one.kind == kind && one.number == number) {
                one.top = qMin(one.top, top);
                one.bottom = qMax(one.bottom, bottom);
                return;
            }
        behind.push_back({kind, number, x, width, top, bottom});
    };
    for (const Seen &seen : std::as_const(m_seen)) {
        const Block &b = m_book->blocks[seen.block];
        const qreal bottom = seen.y + seen.laid->height;
        int chain[32], n = 0;
        for (int box = b.box; box >= 0 && n < 32; box = m_book->boxes[box].parent)
            chain[n++] = box;
        while (n-- > 0) {
            const Box &box = m_book->boxes[chain[n]];
            if (box.kind != Box::Quote && box.kind != Box::Callout)
                continue;
            qreal right, squeeze;
            const qreal x = m_x + indent(chain[n], &right, &squeeze) - indentOf(box) * m_em * squeeze;
            const qreal end = m_x + m_width - right + (box.kind == Box::Callout ? m_em * squeeze : 0);
            cover(0, chain[n], x, end - x, box.first == seen.block ? seen.y + seen.laid->outer : seen.y - (seen.y <= 0 ? far : 0), box.last == seen.block ? bottom : bottom + (bottom >= height() ? far : 0));
        }
        if (b.kind == Block::Code) {
            const Book::Code &code = m_book->codes[b.part];
            const qreal end = seen.y + (seen.laid->pieces.empty() ? seen.laid->height : seen.laid->pieces[0]->y + (seen.laid->pieces[0]->rows.empty() ? 0 : seen.laid->pieces[0]->rows.back().first + seen.laid->pieces[0]->rows.back().second));
            cover(1, b.part, seen.laid->left, seen.laid->width, code.first == seen.block ? seen.y + seen.laid->outer : seen.y - far, code.last == seen.block ? end + std::round(m_em * 0.75) : end + (end >= height() ? far : 0));
        } else if (b.kind == Block::Row) {
            const Book::Table &table = m_book->tables[b.part];
            const qreal pad = std::round(m_em * (table.meta ? 0.15 : 0.4));
            qreal end = 0;
            for (const auto &piece : seen.laid->pieces)
                end = qMax(end, seen.y + piece->y + (piece->rows.empty() ? m_row : piece->rows.back().first + piece->rows.back().second) + pad);
            cover(2, b.part, seen.laid->left, qMin(seen.laid->width, seen.laid->rules.back() - seen.laid->left), table.first == seen.block ? seen.y + seen.laid->pieces[0]->y - pad : seen.y - (seen.y <= 0 ? far : 0), table.last == seen.block ? end : end + (end >= height() ? far : 0));
        }
    }
    for (const Behind &one : behind) {
        const QRectF box(one.x, one.top, one.width, one.bottom - one.top);
        if (one.kind == 0) {
            const Box &around = m_book->boxes[one.number];
            if (around.kind == Box::Callout) {
                const Look look = lookOf(around.marker, m_dark, m_accent);
                painter->setBrush(tint(look.color, m_dark ? 0.12 : 0.09));
                painter->drawRoundedRect(box, 10, 10);
                painter->setBrush(tint(look.color, 0.9));
                painter->drawRoundedRect(QRectF(box.x(), box.y() + 8, 3, box.height() - 16), 1.5, 1.5);
            } else {
                painter->setBrush(tint(m_ink, 0.22));
                painter->drawRoundedRect(QRectF(box.x() + m_em * 0.15, box.y(), 3, box.height()), 1.5, 1.5);
            }
        } else if (one.kind == 1) {
            painter->setBrush(m_dark ? QColor(255, 255, 255, 14) : QColor(0, 0, 0, 11));
            painter->drawRoundedRect(box, 10, 10);
        } else if (!m_book->tables[one.number].meta) {
            painter->setBrush(m_dark ? QColor(255, 255, 255, 7) : QColor(255, 255, 255, 90));
            painter->setPen(QPen(line, 1));
            painter->drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
            painter->setPen(Qt::NoPen);
        } else {
            painter->setBrush(tint(m_ink, 0.05));
            painter->drawRoundedRect(box.adjusted(0, -m_em * 0.3, 0, m_em * 0.3), 10, 10);
        }
    }

    const int from = selectionStart(), to = selectionEnd();
    for (const Seen &seen : std::as_const(m_seen)) {
        painter->setPen(Qt::NoPen); // the block before it wrote its letters
        const Block &b = m_book->blocks[seen.block];
        const Laid &laid = *seen.laid;
        const qreal dx = -shift(seen.block, laid);
        if (seen.y > height() || seen.y + laid.height < 0)
            continue;
        // the signs in front of it
        for (int box = b.box; box >= 0 && m_book->boxes[box].first == seen.block && !laid.pieces.empty(); box = m_book->boxes[box].parent) {
            const Box &around = m_book->boxes[box];
            const Piece &piece = *laid.pieces[0];
            const qreal end = m_x + indent(box), top = seen.y + (piece.rows.empty() ? piece.y : piece.y + piece.rows[0].first), row = piece.rows.empty() ? m_row : qMin(piece.rows[0].second, m_row * 1.6), middle = top + row / 2;
            if (around.kind == Box::Item && around.task) {
                const qreal side = std::round(m_em * 0.95);
                const QRectF mark(std::round(end - side - m_em * 0.45), std::round(middle - side / 2), side, side);
                painter->setPen(around.task == 2 ? Qt::NoPen : QPen(tint(m_ink, 0.5), 1.4));
                painter->setBrush(around.task == 2 ? m_accent : Qt::transparent);
                painter->drawRoundedRect(mark.adjusted(0.7, 0.7, -0.7, -0.7), 4, 4);
                if (around.task == 2)
                    drawGlyph(painter, "check", mark.adjusted(1, 1, -1, -1), Qt::white);
                painter->setPen(Qt::NoPen);
            } else if (around.kind == Box::Item && around.marker.isEmpty()) {
                const qreal r = m_em * 0.17, x = end - m_em * 0.85;
                painter->setBrush(around.depth % 2 ? Qt::transparent : tint(m_ink, 0.72));
                painter->setPen(around.depth % 2 ? QPen(tint(m_ink, 0.72), 1.3) : Qt::NoPen);
                painter->drawEllipse(QPointF(x, middle + 1), r, r);
                painter->setPen(Qt::NoPen);
            } else if (around.kind == Box::Item || around.kind == Box::Note) {
                painter->setPen(tint(m_ink, 0.66));
                painter->setFont(m_font);
                painter->drawText(QRectF(end - m_em * 9, top, m_em * 8.55, row), Qt::AlignRight | Qt::AlignVCenter, around.marker);
                painter->setPen(Qt::NoPen);
            }
        }
        if (b.kind == Block::Title) {
            const Look look = lookOf(b.box < 0 ? QString() : m_book->boxes[b.box].marker, m_dark, m_accent);
            const qreal side = std::round(m_em * 1.2), row = laid.pieces[0]->rows.empty() ? m_row : laid.pieces[0]->rows[0].second;
            drawGlyph(painter, look.glyph, QRectF(laid.left, std::round(seen.y + laid.pieces[0]->y + (row - side) / 2), side, side), look.color);
        }
        if (b.kind == Block::Rule) {
            painter->setBrush(line);
            painter->drawRect(QRectF(laid.left, std::round(seen.y + laid.outer + m_em * 0.45), laid.width, 1));
            continue;
        }
        if (b.kind == Block::Row) {
            painter->save();
            const Book::Table &table = m_book->tables[b.part];
            const qreal top = seen.y + laid.outer, bottom = seen.y + laid.height;
            QPainterPath path; // the corners of the table cut its header
            path.addRoundedRect(QRectF(laid.left, table.first == seen.block ? top : top - 40, qMin(laid.width, laid.rules.back() - laid.left), bottom - top + (table.first == seen.block ? 40 : 80)), 9, 9);
            painter->setClipPath(path);
            if (!table.meta) {
                if (b.level) {
                    painter->setBrush(tint(m_ink, 0.06));
                    painter->drawRect(QRectF(laid.left, top, laid.width, bottom - top));
                }
                if (seen.block != table.last) {
                    painter->setBrush(line);
                    painter->drawRect(QRectF(laid.left, std::round(bottom) - 1, laid.width, 1));
                }
            }
        }
        for (const auto &piece : laid.pieces) {
            if (seen.y + piece->y > height())
                continue;
            painter->setPen(Qt::NoPen);
            // signs behind letters
            const auto spans = std::span(m_book->spans).subspan(b.span, b.spans);
            for (auto it = std::ranges::upper_bound(spans, piece->at, {}, &Book::Span::end); it != spans.end() && it->at < piece->at + piece->size; ++it) {
                if (!(it->style & (Book::Mono | Book::Key | Book::Marked)))
                    continue;
                for (const QRectF &box : rectsOf(*piece, dx, seen.y, it->at, it->end())) {
                    if (box.bottom() < 0 || box.top() > height())
                        continue;
                    const QRectF wide = box.adjusted(-2.5, 1, 2.5, -1);
                    if (it->style & Book::Key) {
                        painter->setPen(QPen(tint(m_ink, 0.26), 1));
                        painter->setBrush(tint(m_ink, 0.06));
                        painter->drawRoundedRect(wide.adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
                        painter->setPen(Qt::NoPen);
                    } else {
                        painter->setBrush(it->style & Book::Marked ? (m_dark ? QColor(255, 214, 10, 70) : QColor(255, 221, 60, 150)) : tint(m_ink, 0.085));
                        painter->drawRoundedRect(wide, 4, 4);
                    }
                }
            }
            if (from < to && to > piece->at && from <= piece->at + piece->size) {
                painter->setBrush(tint(m_accent, 0.36));
                for (const QRectF &box : rectsOf(*piece, dx, seen.y, from, to))
                    painter->drawRect(box);
            }
            for (auto it = std::ranges::lower_bound(m_found, piece->at - m_foundSize + 1); it != m_found.end() && *it < piece->at + piece->size; ++it) {
                const bool now = it - m_found.begin() == m_match;
                painter->setBrush(now ? (m_dark ? QColor(255, 159, 10, 170) : QColor(255, 149, 0, 150)) : m_dark ? QColor(255, 196, 60, 82) : QColor(255, 190, 0, 110));
                for (const QRectF &box : rectsOf(*piece, dx, seen.y, *it, *it + m_foundSize))
                    painter->drawRoundedRect(box, 3, 3);
            }
            const bool quoted = b.box >= 0 && m_book->boxes[b.box].kind == Box::Quote;
            const bool title = b.kind == Block::Title;
            painter->setPen(title ? lookOf(b.box < 0 ? QString() : m_book->boxes[b.box].marker, m_dark, m_accent).color : tint(m_ink, quoted || (b.kind == Block::Heading && b.level == 6) || (b.kind == Block::Row && m_book->tables[b.part].meta) ? 0.72 : 0.94));
            piece->layout.draw(painter, QPointF(piece->x + dx, seen.y + piece->y), {}, QRectF(0, -m_row, width(), height() + 2 * m_row));
            for (const Shown &image : piece->images) {
                const QRectF box = image.box.translated(piece->x + dx, seen.y + piece->y);
                if (box.bottom() >= 0 && box.top() <= height())
                    drawImage(painter, image.image, box);
            }
        }
        if (b.kind == Block::Row) {
            painter->restore();
            const auto sheet = m_sheets.constFind(b.part);
            if (sheet != m_sheets.cend() && sheet->width > laid.width + 1 && m_book->tables[b.part].last == seen.block) { // there is more at the side
                const qreal room = laid.width - 16, thumb = qMax(24.0, room * laid.width / sheet->width);
                painter->setPen(Qt::NoPen);
                painter->setBrush(tint(m_ink, 0.28));
                painter->drawRoundedRect(QRectF(laid.left + 8 + (room - thumb) * -dx / (sheet->width - laid.width), seen.y + laid.height - 6, thumb, 4), 2, 2);
            }
        }
    }

    // what has the keyboard, and the button of the code
    const int code = m_focus.code >= 0 && hasActiveFocus() ? m_focus.code : m_hoverCode;
    if (code >= 0) {
        if (const QRectF box = copyButton(code); !box.isEmpty()) {
            const bool on = m_hover.code == code;
            painter->setPen(QPen(line, 1));
            painter->setBrush(m_dark ? QColor(on ? 74 : 56, on ? 74 : 56, on ? 80 : 61) : QColor(on ? 236 : 250, on ? 236 : 250, on ? 240 : 252));
            painter->drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
            drawGlyph(painter, "content-copy", QRectF(box.center() - QPointF(8, 8), QSizeF(16, 16)), tint(m_ink, on ? 0.95 : 0.7));
        }
    }
    if (m_focus && hasActiveFocus()) {
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(m_accent, 2));
        if (m_focus.code >= 0)
            painter->drawRoundedRect(copyButton(m_focus.code).adjusted(-1, -1, 1, 1), 10, 10);
        else if (const QRectF box = boxOf(m_focus.at); !box.isEmpty())
            for (const Seen &seen : std::as_const(m_seen))
                for (const auto &piece : seen.laid->pieces)
                    if (m_focus.at >= piece->at && m_focus.at < piece->at + piece->size) {
                        int end = m_focus.at + 1;
                        if (m_focus.link >= 0)
                            for (const Book::Span &span : std::span(m_book->spans).subspan(m_book->blocks[seen.block].span, m_book->blocks[seen.block].spans))
                                if (span.link == m_focus.link)
                                    end = qMax(end, span.end());
                        for (const QRectF &part : rectsOf(*piece, -shift(seen.block, *seen.laid), seen.y, m_focus.at, end))
                            painter->drawRoundedRect(part.adjusted(-3, 0, 3, 0), 5, 5);
                    }
    }
}

// ---- finding what is at a place

int Page::positionAt(QPointF point) const
{
    if (!m_book || m_seen.isEmpty())
        return 0;
    const Seen *seen = &m_seen.first();
    for (const Seen &other : m_seen)
        if (other.y + other.laid->outer / 2 <= point.y())
            seen = &other;
    const Block &b = m_book->blocks[seen->block];
    if (seen->laid->pieces.empty())
        return b.at;
    const qreal x = point.x() + shift(seen->block, *seen->laid);
    const Piece *piece = seen->laid->pieces.front().get();
    for (const auto &other : seen->laid->pieces)
        if (other->x - m_em * 0.75 <= x)
            piece = other.get();
    int row = 0;
    while (row + 1 < int(piece->rows.size()) && seen->y + piece->y + piece->rows[row].first + piece->rows[row].second <= point.y())
        ++row;
    if (piece->rows.empty())
        return piece->at;
    const QTextLine line = piece->layout.lineAt(row);
    int at = line.xToCursor(x - piece->x);
    if (row + 1 < piece->layout.lineCount() && at >= line.textStart() + line.textLength())
        at = piece->layout.previousCursorPosition(line.textStart() + line.textLength()); // its end is the start of the row below
    return piece->at + qMin(at, piece->size);
}

Page::Hit Page::hitAt(QPointF point) const
{
    if (!m_book || m_seen.isEmpty())
        return {};
    if (m_hoverCode >= 0 && copyButton(m_hoverCode).contains(point))
        return {.code = m_hoverCode, .at = m_book->blocks[m_book->codes[m_hoverCode].first].at};
    for (const Seen &seen : m_seen) {
        if (point.y() < seen.y || point.y() >= seen.y + seen.laid->height)
            continue;
        const Block &b = m_book->blocks[seen.block];
        const qreal dx = -shift(seen.block, *seen.laid);
        if (b.kind == Block::Row && (point.x() < seen.laid->left || point.x() > seen.laid->left + seen.laid->width))
            continue;
        for (const auto &piece : seen.laid->pieces) {
            const auto spans = std::span(m_book->spans).subspan(b.span, b.spans);
            for (auto it = std::ranges::upper_bound(spans, piece->at, {}, &Book::Span::end); it != spans.end() && it->at < piece->at + piece->size; ++it) {
                if (it->link < 0 && it->image < 0)
                    continue;
                if (it->image >= 0) {
                    for (const Shown &image : piece->images)
                        if (image.image == it->image && image.box.translated(piece->x + dx, seen.y + piece->y).contains(point)) {
                            if (m_reader->images()->at(it->image).state == Images::Blocked && it->link < 0)
                                return {.image = it->image, .at = it->at};
                            return {.link = it->link, .image = it->image, .at = it->at};
                        }
                    continue;
                }
                for (const QRectF &box : rectsOf(*piece, dx, seen.y, it->at, it->end()))
                    if (box.adjusted(-1, -2, 1, 2).contains(point))
                        return {.link = it->link, .at = it->at};
            }
        }
    }
    return {};
}

void Page::setPointed(const Hit &hit)
{
    const bool link = hit.link != m_hover.link;
    if (hit != m_hover) {
        m_hover = hit;
        if (link)
            refresh(true); // its line
        update();
    }
    QString to = !m_reader ? QString() : hit.link >= 0 ? m_reader->address(hit.link) : hit.image >= 0 && m_reader->images()->at(hit.image).state == Images::Blocked ? m_reader->images()->at(hit.image).address : QString();
    if (to != m_pointed) {
        m_pointed = to;
        Q_EMIT pointedChanged();
    }
}

void Page::hoverMoveEvent(QHoverEvent *event)
{
    if (!m_book)
        return;
    const QPointF at = event->position();
    int code = -1;
    bool text = false;
    for (const Seen &seen : std::as_const(m_seen))
        if (at.y() >= seen.y && at.y() < seen.y + seen.laid->height) {
            const Block &b = m_book->blocks[seen.block];
            const bool inside = at.x() >= seen.laid->left && at.x() <= seen.laid->left + seen.laid->width && at.y() >= seen.y + seen.laid->outer;
            code = b.kind == Block::Code && inside ? b.part : -1;
            text = inside && b.kind != Block::Rule;
        }
    if (code != m_hoverCode) {
        m_hoverCode = code;
        update();
    }
    const Hit hit = hitAt(at);
    setPointed(hit);
    const bool press = hit.link >= 0 || hit.code >= 0 || (hit.image >= 0 && m_reader->images()->at(hit.image).state == Images::Blocked);
    setCursor(press ? Qt::PointingHandCursor : text ? Qt::IBeamCursor : Qt::ArrowCursor);
}

void Page::hoverLeaveEvent(QHoverEvent *)
{
    if (m_hoverCode >= 0) {
        m_hoverCode = -1;
        update();
    }
    setPointed({});
}

void Page::act(const Hit &hit)
{
    if (hit.code >= 0)
        copyCode(hit.code);
    else if (hit.link >= 0)
        m_reader->follow(hit.link);
    else if (hit.image >= 0 && m_reader->images()->at(hit.image).state == Images::Blocked)
        Q_EMIT imagesAsked();
}

void Page::copyCode(int code)
{
    if (!m_book || code < 0 || size_t(code) >= m_book->codes.size())
        return;
    const int from = m_book->blocks[m_book->codes[code].first].at, to = m_book->blocks[m_book->codes[code].last].end();
    QGuiApplication::clipboard()->setText(m_book->text.sliced(from, to - from));
    Q_EMIT copied(true);
}

// ---- selecting

QString Page::plain(int from, int to) const
{
    QString s = m_book ? m_book->text.sliced(from, to - from) : QString();
    s.replace(QChar::LineSeparator, u'\n');
    s.remove(QChar::ObjectReplacementCharacter);
    return s;
}

void Page::select(int from, int to)
{
    const int size = m_book ? int(m_book->text.size()) : 0;
    m_from = qBound(0, from, size);
    m_to = qBound(0, to, size);
    update();
    Q_EMIT selectionChanged();
}

QString Page::selectedText(int most) const
{
    if (!m_book || (most && selectionEnd() - selectionStart() > most))
        return {};
    const QString s = plain(selectionStart(), selectionEnd());
    return most && (s.contains(u'\n') || s.contains(u'\t')) ? QString() : s;
}

void Page::copy()
{
    if (!selected())
        return;
    QGuiApplication::clipboard()->setText(selectedText());
    Q_EMIT copied(false);
}

void Page::selectAll()
{
    if (m_book)
        select(0, qMax(0, int(m_book->text.size()) - 1));
    toPrimary();
}

void Page::toPrimary() const
{
    QClipboard *clipboard = QGuiApplication::clipboard();
    if (clipboard->supportsSelection() && selected() && selectionEnd() - selectionStart() < 1'000'000)
        clipboard->setText(selectedText(), QClipboard::Selection);
}

void Page::extendTo(int pos)
{
    int start = pos, end = pos;
    const QString &text = m_book->text;
    if (m_by == Words) {
        if (pos < text.size() && kindOf(text[pos]) == 1) {
            while (start > 0 && kindOf(text[start - 1]) == 1)
                --start;
            while (end < text.size() && kindOf(text[end]) == 1)
                ++end;
        } else if (pos < text.size() && text[pos] != u'\n') {
            ++end;
        }
    } else if (m_by == Blocks) {
        const Block &b = m_book->blocks[m_book->blockAt(pos)];
        start = b.at;
        end = b.end();
    }
    if (m_firstEnd < 0) {
        m_first = start;
        m_firstEnd = end;
    }
    if (pos < m_first)
        select(m_firstEnd, start);
    else
        select(m_first, qMax(end, m_firstEnd));
}

void Page::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::BackButton || event->button() == Qt::ForwardButton) {
        event->button() == Qt::BackButton ? m_reader->back() : m_reader->forward();
        return;
    }
    if (!m_book)
        return;
    forceActiveFocus(Qt::MouseFocusReason);
    m_glide.stop();
    m_focus = {};
    const Hit hit = hitAt(event->position());
    if (event->button() == Qt::RightButton) {
        Q_EMIT menuAsked(event->position(), hit.link, hit.image, m_hoverCode);
        return;
    }
    m_down = hit;
    const bool third = m_clicked && qint64(event->timestamp()) - m_clicked < QGuiApplication::styleHints()->mouseDoubleClickInterval() && (event->position() - m_pressed).manhattanLength() < QGuiApplication::styleHints()->startDragDistance();
    m_clicked = 0;
    m_pressed = m_mouse = event->position();
    m_dragging = hit.code < 0;
    m_moved = false;
    if (!m_dragging)
        return;
    m_by = third ? Blocks : Letters;
    const int pos = positionAt(event->position());
    if (event->modifiers() & Qt::ShiftModifier) {
        m_first = m_firstEnd = m_from;
        m_moved = true;
    } else if (third) {
        m_firstEnd = -1;
    } else {
        m_first = m_firstEnd = pos;
    }
    extendTo(pos);
}

void Page::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (!m_book || event->button() != Qt::LeftButton || m_down)
        return;
    m_by = Words;
    m_dragging = m_moved = true;
    m_clicked = event->timestamp();
    m_pressed = m_mouse = event->position();
    m_firstEnd = -1;
    extendTo(positionAt(event->position()));
    toPrimary();
}

void Page::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragging)
        return;
    m_mouse = event->position();
    if (!m_moved && (m_mouse - m_pressed).manhattanLength() < 4)
        return;
    m_moved = true;
    extendTo(positionAt(m_mouse));
    const bool out = m_mouse.y() < 0 || m_mouse.y() > height();
    if (out && !m_auto)
        m_auto = startTimer(16);
    else if (!out && m_auto)
        killTimer(std::exchange(m_auto, 0));
}

void Page::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_auto)
        killTimer(std::exchange(m_auto, 0));
    const bool dragged = std::exchange(m_dragging, false) && m_moved;
    const Hit hit = std::exchange(m_down, {});
    if (event->button() != Qt::LeftButton)
        return;
    if (dragged)
        toPrimary();
    else if (hit && hitAt(event->position()) == hit)
        act(hit);
}

void Page::timerEvent(QTimerEvent *event)
{
    if (event->timerId() != m_auto || !m_book)
        return QQuickPaintedItem::timerEvent(event);
    scrollBy((m_mouse.y() < 0 ? m_mouse.y() : m_mouse.y() - height()) / 4);
    updatePolish();
    extendTo(positionAt({m_mouse.x(), qBound<qreal>(0, m_mouse.y(), height() - 1)}));
}

void Page::wheelEvent(QWheelEvent *event)
{
    if (!m_book)
        return;
    event->accept();
    if (event->modifiers() & Qt::ControlModifier) {
        if (event->angleDelta().y())
            Q_EMIT zoomed(event->angleDelta().y() > 0 ? 1 : -1);
        return;
    }
    const bool fine = !event->pixelDelta().isNull();
    QPointF by = fine ? QPointF(event->pixelDelta()) : QPointF(event->angleDelta()) / 120 * 3 * m_row;
    if (event->modifiers() & Qt::ShiftModifier && qFuzzyIsNull(by.x()))
        by = by.transposed();
    if (std::abs(by.x()) > std::abs(by.y())) { // a table that is wider than the page
        for (const Seen &seen : std::as_const(m_seen))
            if (const Block &b = m_book->blocks[seen.block]; b.kind == Block::Row && event->position().y() >= seen.y && event->position().y() < seen.y + seen.laid->height)
                if (const auto sheet = m_sheets.find(b.part); sheet != m_sheets.end()) {
                    sheet->left = qBound(0.0, sheet->left - by.x(), qMax(0.0, sheet->width - seen.laid->width));
                    update();
                }
        return;
    }
    fine ? scrollBy(-by.y()) : glide(-by.y());
}

// ---- the keyboard

void Page::step(const Hit &from, int by)
{
    // the next link, image that waits or code after a place, or before it
    const int at = from ? from.at : by > 0 ? (m_seen.isEmpty() ? 0 : m_book->blocks[m_seen.first().block].at - 1) : (m_seen.isEmpty() ? 0 : m_book->blocks[m_seen.last().block].end());
    Hit best;
    const auto better = [&](int pos) { return by > 0 ? pos > at && (best.at < 0 || pos < best.at) : pos < at && pos > best.at; };
    const auto usable = [&](const Book::Span &span) { return span.link >= 0 || (span.image >= 0 && m_reader->images()->at(span.image).state == Images::Blocked); };
    const auto &spans = m_book->spans;
    const auto start = std::ranges::lower_bound(spans, at, {}, &Book::Span::at);
    const auto begins = [&](auto it) { return it->link < 0 || it == spans.begin() || std::prev(it)->link != it->link; };
    if (by > 0) {
        for (auto it = start; it != spans.end(); ++it)
            if (usable(*it) && better(it->at) && begins(it)) {
                best = {it->link, it->link < 0 ? it->image : -1, -1, it->at};
                break;
            }
    } else {
        for (auto it = start; it != spans.begin();)
            if (--it; usable(*it) && better(it->at) && begins(it)) {
                best = {it->link, it->link < 0 ? it->image : -1, -1, it->at};
                break;
            }
    }
    const auto &codes = m_book->codes;
    const auto place = [&](const Book::Code &code) { return m_book->blocks[code.first].at; };
    const auto code = by > 0 ? std::ranges::upper_bound(codes, at, {}, place) : std::ranges::lower_bound(codes, at, {}, place);
    if (const int i = int(code - codes.begin()) - (by > 0 ? 0 : 1); i >= 0 && i < int(codes.size()) && better(place(codes[i])))
        best = {-1, -1, i, place(codes[i])};
    if (!best)
        return;
    m_focus = best;
    reveal(best.at);
    refresh(true);
}

void Page::keyPressEvent(QKeyEvent *event)
{
    if (!m_book) {
        event->ignore();
        return;
    }
    const Qt::KeyboardModifiers held = event->modifiers() & ~Qt::KeypadModifier;
    const qreal page = qMax(m_row, height() - 2 * m_row);
    event->accept();
    if (event->matches(QKeySequence::Copy))
        return copy();
    if (event->matches(QKeySequence::SelectAll))
        return selectAll();
    if (event->key() == Qt::Key_Home && !(held & ~Qt::ControlModifier))
        return scrollTo(0);
    if (event->key() == Qt::Key_End && !(held & ~Qt::ControlModifier))
        return scrollTo(1);
    if (event->key() == Qt::Key_Space && !(held & ~Qt::ShiftModifier))
        return glide(held ? -page : page);
    if (event->key() == Qt::Key_Backtab || (event->key() == Qt::Key_Tab && held == Qt::ShiftModifier))
        return step(m_focus, -1);
    if (!held) {
        switch (event->key()) {
        case Qt::Key_Down:
        case Qt::Key_J:
            return glide(2.5 * m_row);
        case Qt::Key_Up:
        case Qt::Key_K:
            return glide(-2.5 * m_row);
        case Qt::Key_PageDown:
            return glide(page);
        case Qt::Key_PageUp:
            return glide(-page);
        case Qt::Key_Tab:
            return step(m_focus, 1);
        case Qt::Key_Left:
        case Qt::Key_Right: // the first table that is too wide
            for (const Seen &seen : std::as_const(m_seen))
                if (const Block &b = m_book->blocks[seen.block]; b.kind == Block::Row)
                    if (const auto sheet = m_sheets.find(b.part); sheet != m_sheets.end() && sheet->width > seen.laid->width) {
                        sheet->left = qBound(0.0, sheet->left + (event->key() == Qt::Key_Left ? -60 : 60), sheet->width - seen.laid->width);
                        update();
                        return;
                    }
            break;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (m_focus)
                return act(m_focus);
            break;
        case Qt::Key_Escape:
            if (m_focus || selected()) {
                m_focus = {};
                select(0, 0);
                return refresh(true);
            }
            break;
        }
    }
    event->ignore();
}

// ---- searching

void Page::look(const QString &what, bool cased, bool jump)
{
    const int turn = ++m_look;
    m_what = what;
    m_cased = cased;
    if (!m_book || what.isEmpty()) {
        stopLooking();
        return;
    }
    m_searching = true;
    Q_EMIT foundChanged();
    QThreadPool::globalInstance()->start([self = QPointer(this), book = m_book, what, cased, jump, turn] {
        std::vector<int> found;
        const Qt::CaseSensitivity by = cased ? Qt::CaseSensitive : Qt::CaseInsensitive;
        for (qsizetype at = book->text.indexOf(what, 0, by); at >= 0 && found.size() < 1'000'000; at = book->text.indexOf(what, at + what.size(), by))
            found.push_back(int(at));
        QMetaObject::invokeMethod(qApp, [self, found = std::move(found), size = int(what.size()), jump, turn]() mutable {
            if (!self || turn != self->m_look)
                return;
            self->m_searching = false;
            self->m_found = std::move(found);
            self->m_foundSize = size;
            const int from = self->m_lookAt >= 0 ? self->m_lookAt : self->m_seen.isEmpty() ? 0 : self->m_book->blocks[self->m_seen.first().block].at;
            const auto next = std::ranges::lower_bound(self->m_found, from);
            self->m_match = self->m_found.empty() ? -1 : next == self->m_found.end() ? 0 : int(next - self->m_found.begin());
            self->m_lookAt = self->m_match < 0 ? from : self->m_found[self->m_match];
            if (jump && self->m_match >= 0)
                self->reveal(self->m_found[self->m_match]);
            self->update();
            Q_EMIT self->foundChanged();
        }, Qt::QueuedConnection);
    });
}

void Page::step(int by)
{
    if (m_found.empty())
        return;
    m_match = int((m_match + by + int(m_found.size())) % int(m_found.size()));
    m_lookAt = m_found[m_match];
    reveal(m_lookAt);
    update();
    Q_EMIT foundChanged();
}

void Page::stopLooking()
{
    ++m_look;
    m_what.clear();
    m_found.clear();
    m_match = m_lookAt = -1;
    m_searching = false;
    update();
    Q_EMIT foundChanged();
}
