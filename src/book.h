// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <atomic>
#include <memory>
#include <vector>

// A document that was read. All of its letters are in one text, and blocks, cells, links and images are places in it, so
// that searching and selecting don't care about how it looks. Nothing in here is ever run or opened: raw HTML is taken
// apart into the few things that have a meaning on paper, and the rest of it stays text.
struct Book {
    enum Style : quint16 { Bold = 1, Italic = 2, Strike = 4, Mono = 8, Marked = 16, Under = 32, Sub = 64, Sup = 128, Key = 256, Formula = 512, Small = 1024 };
    struct Span { // letters that look different, or are a link or an image
        int at, size;
        quint16 style = 0;
        int link = -1, image = -1;
        int end() const { return at + size; }
    };
    struct Box { // what blocks are in
        enum Kind : quint8 { Quote, Callout, Item, Note };
        Kind kind;
        bool tight = false;
        quint8 task = 0; // 1 is open, 2 is done
        int parent = -1, depth = 0;
        int first = -1, last = -1; // blocks
        QString marker = {}; // the number, or the kind of callout
    };
    struct Block {
        enum Kind : quint8 { Text, Heading, Title, Code, Row, Rule };
        Kind kind;
        quint8 level = 0; // of a heading; 1 in the first row of a table
        bool more = false; // goes on with the one before it
        Qt::Alignment align = {};
        int at = 0, size = 0;
        int span = 0, spans = 0;
        int box = -1;
        int part = -1; // the code or the table
        int cell = 0, cells = 0;
        int lines = 1; // of code
        int source = 0; // the byte in the file
        int end() const { return at + size; }
    };
    struct Cell {
        int at, size;
        Qt::Alignment align;
    };
    struct Code {
        QString language;
        int first = 0, last = 0; // blocks
    };
    struct Column {
        std::pair<int, int> longest[3] = {}; // cells, and about how much room they need
        std::pair<int, int> word; // the longest one, and its size
    };
    struct Table {
        QList<Column> columns;
        int first = 0, last = 0;
        bool meta = false; // the properties at the start of the file
    };
    struct Link {
        QString to;
        bool wiki = false; // [[a name]], to look for
    };
    struct Image {
        QString from, alt;
        bool wiki = false;
        double width = 0, height = 0; // asked for; below 0 is a part of the room
    };
    struct Head {
        int block, level;
        QString text;
    };

    QString text;
    std::vector<Block> blocks;
    std::vector<Box> boxes;
    std::vector<Span> spans;
    std::vector<Cell> cells;
    std::vector<Code> codes;
    std::vector<Table> tables;
    std::vector<Link> links;
    std::vector<Image> images;
    std::vector<Head> heads;
    QHash<QString, int> anchors; // places in the text
    bool strange = false; // bytes that aren't text

    int blockAt(int pos) const; // the block that has this letter
    int anchor(const QString &name) const; // -1 without one
    static QString slug(const QString &text); // the name of a heading in a link, as GitHub makes it
    static bool isImage(const QString &name);
    // nothing when it was stopped
    static std::shared_ptr<const Book> read(const QByteArray &bytes, const std::atomic_bool *stop = nullptr);

    static int lineAt(const QByteArray &bytes, int source); // from 1

    static constexpr int Most = 8000; // letters in one block
};
