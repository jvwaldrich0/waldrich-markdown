// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "colors.h"
#include "reader.h"

#include <QCache>
#include <QFont>
#include <QPixmap>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QVariantAnimation>

// Shows a book. Only the blocks that are seen are laid out, so its size doesn't matter; how high the others are is
// guessed for the scroll bar, until they have been seen.
class Page : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(Reader *reader READ reader WRITE setReader NOTIFY readerChanged)
    Q_PROPERTY(int fontSize MEMBER m_fontSize NOTIFY styleChanged)
    Q_PROPERTY(bool full MEMBER m_full NOTIFY styleChanged) // as wide as the window
    Q_PROPERTY(bool dark MEMBER m_dark NOTIFY styleChanged)
    Q_PROPERTY(QColor ink MEMBER m_ink NOTIFY styleChanged)
    Q_PROPERTY(QColor accent MEMBER m_accent NOTIFY styleChanged)
    Q_PROPERTY(bool still MEMBER m_still NOTIFY styleChanged) // without animations
    Q_PROPERTY(qreal position READ position NOTIFY scrolled) // of the scroll bar, 0 to 1
    Q_PROPERTY(qreal part READ part NOTIFY scrolled) // of the text that is seen
    Q_PROPERTY(QString pointed READ pointed NOTIFY pointedChanged) // where the link under the mouse goes
    Q_PROPERTY(bool searching MEMBER m_searching NOTIFY foundChanged)
    Q_PROPERTY(int matches READ matches NOTIFY foundChanged)
    Q_PROPERTY(int match READ match NOTIFY foundChanged) // the one that is looked at, from 1
    Q_PROPERTY(bool selected READ selected NOTIFY selectionChanged)

public:
    explicit Page(QQuickItem *parent = nullptr);
    ~Page() override;

    Reader *reader() const { return m_reader; }
    void setReader(Reader *reader);
    const Book *book() const { return m_book.get(); }
    qreal position() const { return m_position; }
    qreal part() const { return m_part; }
    QString pointed() const { return m_pointed; }
    int matches() const { return int(m_found.size()); }
    int match() const { return m_match + 1; }
    bool selected() const { return m_from != m_to; }
    int selectionStart() const { return qMin(m_from, m_to); }
    int selectionEnd() const { return qMax(m_from, m_to); }
    void select(int from, int to);

    Q_INVOKABLE void scrollTo(qreal position);
    Q_INVOKABLE void scrollBy(qreal dy);
    Q_INVOKABLE void copy();
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE QString selectedText(int most = 0) const; // nothing when it is longer, or more than a line
    Q_INVOKABLE void look(const QString &text, bool cased, bool jump);
    Q_INVOKABLE void step(int by);
    Q_INVOKABLE void stopLooking();
    Q_INVOKABLE void copyCode(int code);

    struct Hit { // what is at a place, or has the keyboard
        int link = -1, image = -1, code = -1;
        int at = -1; // in the text
        explicit operator bool() const { return link >= 0 || image >= 0 || code >= 0; }
        bool operator==(const Hit &) const = default;
    };
    Hit hitAt(QPointF point) const;
    const Hit &focused() const { return m_focus; }
    int positionAt(QPointF point) const;
    QRectF boxOf(int pos) const; // in the item, empty when it isn't seen
    void reveal(int pos); // scrolls to it when it isn't seen
    int laidOut() const { return m_laid.count(); }

    void paint(QPainter *painter) override;

Q_SIGNALS:
    void readerChanged();
    void styleChanged();
    void scrolled();
    void pointedChanged();
    void foundChanged();
    void selectionChanged();
    void zoomed(int by);
    void copied(bool code);
    void imagesAsked(); // a click on one that waits
    void menuAsked(QPointF at, int link, int image, int code);

protected:
    void updatePolish() override;
    void geometryChange(const QRectF &now, const QRectF &was) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void hoverLeaveEvent(QHoverEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void timerEvent(QTimerEvent *event) override;

private:
    struct Shown { // an image in the text
        int image;
        QRectF box;
    };
    struct Piece { // letters that are laid out as one: a paragraph or a cell
        QTextLayout layout;
        int at = 0, size = 0;
        qreal x = 0, y = 0, width = 0;
        std::vector<Shown> images;
        std::vector<std::pair<qreal, qreal>> rows; // top and height of each line
    };
    struct Laid {
        std::vector<std::unique_ptr<Piece>> pieces;
        qreal outer = 0; // above the boxes that begin here
        qreal height = 0;
        qreal left = 0, width = 0; // the room of the block
        std::vector<qreal> rules; // where the columns begin
    };
    struct Seen {
        int block;
        std::shared_ptr<Laid> laid;
        qreal y;
    };
    struct Sheet { // a table
        QList<qreal> widths;
        qreal width = 0, left = 0;
    };

    void setBook(bool again);
    void restyle();
    void refresh(bool all = false);
    std::shared_ptr<Laid> lay(int block);
    std::unique_ptr<Piece> piece(const Book::Block &block, int at, int size, qreal width, const QFont &font, Qt::Alignment align);
    QSizeF sizeOf(int image, qreal room) const;
    QString labelOf(int image) const;
    Sheet &sheet(int table, qreal room);
    void guess();
    qreal indent(int box, qreal *right = nullptr, qreal *squeezed = nullptr) const;
    qreal gap(int block) const;
    void normalize();
    void updateBar();
    void glide(qreal dy);
    void step(const Hit &from, int by);
    void act(const Hit &hit);
    void setPointed(const Hit &hit);
    std::vector<QRectF> rectsOf(const Piece &piece, qreal x, qreal y, int from, int to) const;
    qreal shift(int block, const Laid &laid) const; // of a wide table
    QRectF copyButton(int code) const;
    void drawImage(QPainter *painter, int image, QRectF box);
    void drawGlyph(QPainter *painter, const char *name, QRectF box, const QColor &color);
    void toPrimary() const;
    void extendTo(int pos);
    QString plain(int from, int to) const;

    QPointer<Reader> m_reader;
    std::shared_ptr<const Book> m_book;
    int m_fontSize = 16;
    bool m_full = false, m_dark = true, m_still = false;
    QColor m_ink = Qt::white, m_accent = Qt::blue;
    QFont m_font, m_mono;
    qreal m_em = 16, m_row = 25, m_letter = 8, m_monoLetter = 8;
    qreal m_x = 0, m_width = 0; // of the column

    QCache<int, std::shared_ptr<Laid>> m_laid{600};
    QHash<int, Sheet> m_sheets;
    QList<Seen> m_seen;
    std::vector<float> m_heights; // of each block, measured or guessed
    std::vector<double> m_sums;
    bool m_summed = false;
    qreal m_position = 0, m_part = 1;
    int m_end = -1; // the first block seen when the text is scrolled to its end
    qreal m_endY = 0;
    bool m_atEnd = false; // asked for

    Colors m_colors;
    QHash<int, Colors::Ranges> m_ranges; // of codes, once they are known
    QHash<int, QImage> m_scaled;
    QHash<QString, QPixmap> m_glyphs;

    int m_from = 0, m_to = 0; // selected
    enum { Letters, Words, Blocks } m_by = Letters;
    int m_first = 0, m_firstEnd = 0; // what the mouse selected first
    bool m_dragging = false, m_moved = false;
    QPointF m_mouse, m_pressed;
    Hit m_down, m_hover, m_focus;
    int m_hoverCode = -1;
    QString m_pointed;
    qint64 m_clicked = 0;
    int m_auto = 0;

    std::vector<int> m_found;
    int m_foundSize = 0, m_match = -1, m_lookAt = -1, m_look = 0;
    bool m_searching = false;
    QString m_what;
    bool m_cased = false;

    QVariantAnimation m_glide;
    qreal m_glided = 0;
};
