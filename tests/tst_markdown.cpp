// SPDX-License-Identifier: GPL-3.0-or-later
// Most of these are about documents that nobody should trust. This program is its own helper for images, as the app is.
#include "colors.h"
#include "decoder.h"
#include "files.h"
#include "page.h"
#include "reader.h"

#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QGuiApplication>
#include <QPainter>
#include <QProcess>
#include <QQuickWindow>
#include <QRandomGenerator>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <arpa/inet.h>
#include <csignal>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;
using K = Book::Block;

static void put(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    QVERIFY2(file.open(QFile::WriteOnly | QFile::Truncate), qPrintable(path));
    QCOMPARE(file.write(bytes), bytes.size());
}

static QByteArray png(const QColor &color, int w = 40, int h = 30)
{
    QImage image(w, h, QImage::Format_RGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QBuffer::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

static auto read(const QByteArray &bytes) { return Book::read(bytes); }

static QString part(const Book &b, const K &block) { return b.text.sliced(block.at, block.size); }
static QStringList parts(const Book &b)
{
    QStringList all;
    for (const K &block : b.blocks)
        all += part(b, block);
    return all;
}
static QString styled(const Book &b, int style) // the letters that have it
{
    QStringList all;
    for (const Book::Span &span : b.spans)
        if (span.style & style)
            all += b.text.sliced(span.at, span.size);
    return all.join(u'|');
}

// All of the places in a book point into it, whatever it was made of.
static const char *wrong(const Book &b)
{
    const int size = int(b.text.size());
    int last = 0, blocks = int(b.blocks.size());
    if (b.blocks.empty())
        return "no blocks";
    for (const K &block : b.blocks) {
        if (block.at < last || block.size < 0 || block.end() > size)
            return "a block";
        last = block.end();
        if (block.size > Book::Most * 2 && block.kind != K::Row)
            return "a block that is too long";
        if (block.spans < 0 || block.span < 0 || (block.spans && size_t(block.span + block.spans) > b.spans.size()))
            return "the spans of a block";
        if (block.cells < 0 || (block.cells && size_t(block.cell + block.cells) > b.cells.size()))
            return "the cells of a block";
        if (block.box >= int(b.boxes.size()) || (block.kind == K::Row && size_t(block.part) >= b.tables.size()) || (block.kind == K::Code && size_t(block.part) >= b.codes.size()))
            return "what a block is in";
        if (block.kind == K::Row && block.cells > b.tables[block.part].columns.size())
            return "more cells than columns";
    }
    for (const Book::Span &span : b.spans)
        if (span.at < 0 || span.size < 0 || span.end() > size || span.link >= int(b.links.size()) || span.image >= int(b.images.size()))
            return "a span";
    for (const Book::Cell &cell : b.cells)
        if (cell.at < 0 || cell.size < 0 || cell.at + cell.size > size)
            return "a cell";
    for (size_t i = 0; i < b.boxes.size(); ++i)
        if (b.boxes[i].parent >= int(i) || b.boxes[i].first >= blocks || b.boxes[i].last >= blocks)
            return "a box";
    for (const Book::Head &head : b.heads)
        if (head.block < 0 || head.block >= blocks)
            return "a heading";
    for (const int at : b.anchors)
        if (at < 0 || at > size)
            return "an anchor";
    return nullptr;
}

// A window that nobody sees, with a page in it.
struct Desk {
    explicit Desk(QSize size = {900, 700})
    {
        window.resize(size);
        page.setParentItem(window.contentItem());
        page.setSize(size);
        page.setReader(&reader);
        window.show();
    }
    bool open(const QString &path)
    {
        QSignalSpy spy(&reader, &Reader::bookChanged);
        reader.openPath(path);
        return QTest::qWaitFor([&] { return spy.count() > 0; }, 60000) && draw();
    }
    bool draw()
    {
        page.ensurePolished();
        picture = QImage(page.size().toSize(), QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::black);
        QPainter painter(&picture);
        page.paint(&painter);
        return true;
    }
    int linkTo(const QString &text) const
    {
        for (const Book::Span &span : page.book()->spans)
            if (span.link >= 0 && page.book()->text.sliced(span.at, span.size) == text)
                return span.link;
        return -1;
    }
    void click(const QString &text)
    {
        for (const Book::Span &span : page.book()->spans)
            if (span.link >= 0 && page.book()->text.sliced(span.at, span.size) == text) {
                draw();
                QTest::mouseClick(&window, Qt::LeftButton, {}, page.boxOf(span.at).center().toPoint());
                return;
            }
        QFAIL("no such link");
    }
    Images &images() { return *reader.images(); }
    bool settled() // no image is on its way
    {
        return QTest::qWaitFor([&] {
            draw();
            for (size_t i = 0; i < page.book()->images.size(); ++i)
                if (images().at(int(i)).state == Images::Loading)
                    return false;
            return true;
        }, 30000);
    }
    Reader reader;
    QQuickWindow window;
    Page page;
    QImage picture;
};

// Counts who comes, and gives them an image.
struct Server : QTcpServer {
    Server()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *one = nextPendingConnection()) {
                ++came;
                connect(one, &QTcpSocket::readyRead, one, [this, one] {
                    asked += one->readAll();
                    if (!asked.endsWith("\r\n\r\n"))
                        return;
                    const QByteArray body = png(Qt::green);
                    one->write("HTTP/1.1 200 OK\r\nSet-Cookie: who=you\r\nContent-Type: image/png\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    one->disconnectFromHost();
                });
            }
        });
    }
    QByteArray at(const char *path) const { return "http://127.0.0.1:" + QByteArray::number(serverPort()) + path; }
    int came = 0;
    QByteArray asked;
};

static bool hasColor(const QImage &image, auto what)
{
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (what(image.pixelColor(x, y)))
                return true;
    return false;
}

static const char Tags[] = 
    "<script>var hidden = \"x\";</script>\n"
    "\n"
    "<style>body { background: url(http://t.invalid/) }</style>\n"
    "\n"
    "<iframe src=\"http://t.invalid/f\"></iframe><object data=\"http://t.invalid/o\"></object><embed src=\"http://t.invalid/e\">\n"
    "\n"
    "<form action=\"http://t.invalid/\"><input value=\"v\"><button onclick=\"x()\">Press</button></form>\n"
    "\n"
    "<p onclick=\"alert(1)\" style=\"background:url(http://t.invalid/s)\">para <b onmouseover=x()>bold</b></p>\n"
    "\n"
    "<video src=\"http://t.invalid/v\" autoplay></video><audio src=\"http://t.invalid/a\"></audio><link rel=stylesheet href=\"http://t.invalid/l\"><meta http-equiv=refresh content=\"0;url=http://t.invalid/m\"><base href=\"http://t.invalid/\">\n"
    "\n"
    "inline <script>alert(2)</script> <svg onload=alert(3)><image href=\"http://t.invalid/i\"/></svg> <!-- a comment --> end\n";

class TestMarkdown : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;
    QString at(const char *name) const { return m_dir.filePath(QString::fromUtf8(name)); }

private Q_SLOTS:
    void init()
    {
        QSettings().clear();
    }

    // ---- what a document says

    void words()
    {
        const auto b = read("# One *two*\n\ntext **bold** _it_ ~~old~~ `code` ==mark== a<br>b H<sub>2</sub>O <kbd>F</kbd>\nnext line\n\n---\n\nTitle\n=====\n");
        QVERIFY(!wrong(*b));
        QCOMPARE(part(*b, b->blocks[0]), u"One two"_s);
        QCOMPARE(b->blocks[0].kind, K::Heading);
        QCOMPARE(part(*b, b->blocks[1]), u"text bold it old code mark a\u2028b H2O F next line"_s);
        QCOMPARE(styled(*b, Book::Bold), u"bold"_s);
        QCOMPARE(styled(*b, Book::Italic), u"two|it"_s);
        QCOMPARE(styled(*b, Book::Strike), u"old"_s);
        QCOMPARE(styled(*b, Book::Mono), u"code"_s);
        QCOMPARE(styled(*b, Book::Marked), u"mark"_s);
        QCOMPARE(styled(*b, Book::Sub), u"2"_s);
        QCOMPARE(styled(*b, Book::Key), u"F"_s);
        QCOMPARE(b->blocks[2].kind, K::Rule);
        QCOMPARE(b->heads.size(), 2u);
        QCOMPARE(b->heads[0].text, u"One two"_s);
        QCOMPARE(b->heads[1].level, 1);
    }

    void lists()
    {
        const auto b = read("- a\n  - b\n- [x] done\n- [ ] open\n\n3. three\n4. four\n\n> quote\n> > inner\n");
        QVERIFY(!wrong(*b));
        QCOMPARE(parts(*b), (QStringList{u"a"_s, u"b"_s, u"done"_s, u"open"_s, u"three"_s, u"four"_s, u"quote"_s, u"inner"_s}));
        const auto box = [&](int i) { return b->boxes[b->blocks[i].box]; };
        QCOMPARE(box(1).depth, box(0).depth + 1);
        QCOMPARE(int(box(2).task), 2);
        QCOMPARE(int(box(3).task), 1);
        QCOMPARE(box(4).marker, u"3."_s);
        QCOMPARE(box(5).marker, u"4."_s);
        QCOMPARE(box(6).kind, Book::Box::Quote);
        QVERIFY(b->boxes[b->blocks[7].box].parent >= 0);
    }

    void tables()
    {
        const auto b = read("| a | b | c |\n|:--|--:|:-:|\n| 1 | **2** | 3 |\n| 4 |\n| 5 | 6 | 7 | 8 |\n");
        QVERIFY(!wrong(*b));
        QCOMPARE(b->tables.size(), 1u);
        QCOMPARE(b->tables[0].columns.size(), 3);
        QCOMPARE(b->blocks.size(), 4u);
        QCOMPARE(int(b->blocks[0].level), 1);
        QCOMPARE(b->cells[4].align, Qt::Alignment(Qt::AlignRight));
        QCOMPARE(b->cells[5].align, Qt::Alignment(Qt::AlignHCenter));
        QCOMPARE(b->text.sliced(b->cells[4].at, b->cells[4].size), u"2"_s);
        const auto html = read("<table><tr><th>x</th><td>y</td></tr><tr><td colspan=9999999>z</td></tr></table>\n");
        QVERIFY(!wrong(*html));
        QCOMPARE(html->tables.size(), 1u);
        QVERIFY(html->text.contains(u'z'));
    }

    void callouts()
    {
        const auto b = read("> [!NOTE]\n> text\n\n> [!warning]- My **title**\n> more\n\n> [not one]\n");
        QVERIFY(!wrong(*b));
        QCOMPARE(b->boxes[b->blocks[0].box].kind, Book::Box::Callout);
        QCOMPARE(b->boxes[b->blocks[0].box].marker, u"note"_s);
        QCOMPARE(b->blocks[0].kind, K::Title);
        QCOMPARE(part(*b, b->blocks[1]), u"text"_s);
        QCOMPARE(part(*b, b->blocks[2]), u"My title"_s);
        QCOMPARE(part(*b, b->blocks[3]), u"more"_s);
        QCOMPARE(b->boxes[b->blocks.back().box].kind, Book::Box::Quote);
    }

    void notes()
    {
        const auto b = read("Salt[^s] and again[^s].\n\n[^s]: From the *sea*.\n");
        QVERIFY(!wrong(*b));
        QVERIFY(b->text.contains(u"From the sea."_s));
        int there = 0, back = 0;
        for (const Book::Link &link : b->links) {
            const Files::Address to = Files::address(link.to);
            QCOMPARE(to.kind, Files::Address::Here);
            QVERIFY(b->anchor(to.part) >= 0);
            (to.part.startsWith(u"\1note"_s) ? there : back)++;
        }
        QVERIFY(there >= 2 && back >= 1);
    }

    void front()
    {
        const auto plain = read("---\ntitle: A \"day\"\ntags: [x, y]\n---\n\n# Head\n");
        QVERIFY(!wrong(*plain));
        QVERIFY(plain->tables.size() == 1 && plain->tables[0].meta);
        QVERIFY(plain->text.contains(u"title"_s));
        QCOMPARE(plain->heads.size(), 1u);
        const auto deep = read("---\na:\n  b:\n    - c\n  d: |\n    e\n---\ntext\n"); // shown as it is
        QVERIFY(!wrong(*deep));
        QVERIFY(deep->text.contains(u'e') && deep->text.contains(u"text"_s));
        const auto never = read("---\nno end\n\n# Head\n");
        QCOMPARE(never->heads.size(), 1u);
        QCOMPARE(read("---\n---\n")->blocks.empty(), false);
    }

    void codes()
    {
        const auto b = read("```cpp\nint a;\n\nint b;\n```\n\n    old way\n\n$$\nx^2\n$$\n\n`` a ` b `` $y$ and 5$ or 6$\n");
        QVERIFY(!wrong(*b));
        QCOMPARE(b->codes.size(), 3u);
        QCOMPARE(b->codes[0].language, u"cpp"_s);
        QCOMPARE(part(*b, b->blocks[0]).trimmed(), u"int a;\n\nint b;"_s);
        QVERIFY(part(*b, b->blocks[2]).contains(u"x^2"_s));
        QCOMPARE(styled(*b, Book::Formula), u"y"_s);
        QVERIFY(b->text.contains(u"5$ or 6$"_s));
        QByteArray lines = "```\n";
        for (int i = 0; i < 1000; ++i)
            lines += "line " + QByteArray::number(i) + '\n';
        const auto many = read(lines + "```\n");
        QVERIFY(!wrong(*many));
        QCOMPARE(many->codes.size(), 1u);
        QVERIFY(many->blocks.size() > 10); // so that only some of them are laid out
        QVERIFY(many->text.contains(u"line 499\nline 500\n"_s));
    }

    void wikis()
    {
        const auto b = read("[[Boats]] [[Boats#Old ones|the boats]] ![[pic.png|120]] ![[Boats]] `![[no]]` **![[pic.png]]** ![[ [[]] [[a\n");
        QVERIFY(!wrong(*b));
        QCOMPARE(b->links[0].to, u"Boats"_s);
        QVERIFY(b->links[0].wiki);
        QCOMPARE(b->links[1].to, u"Boats#Old ones"_s);
        QVERIFY(b->text.contains(u"the boats"_s));
        QCOMPARE(b->images.size(), 2u);
        QCOMPARE(b->images[0].width, 120.0);
        QVERIFY(b->text.contains(u"![[no]]"_s) && b->text.count(u'!') == 2 && !b->text.contains(QChar(0x1A)));
    }

    void anchors()
    {
        const auto b = read("# Olá, Mundo!\n\n## A b\n\n## A b\n\n<a name=\"here\"></a>x\n");
        QCOMPARE(b->anchor(u"olá-mundo"_s), 0);
        QVERIFY(b->anchor(u"a-b"_s) >= 0);
        QVERIFY(b->anchor(u"a-b-1"_s) > b->anchor(u"a-b"_s));
        QVERIFY(b->anchor(u"A b"_s) >= 0); // as Obsidian writes it
        QVERIFY(b->anchor(u"here"_s) >= 0);
        QCOMPARE(b->anchor(u"none"_s), -1);
        QCOMPARE(Book::lineAt("a\nb\nc", 4), 3);
    }

    // ---- what a document must not do

    void inert() // HTML is taken apart: what isn't text or a known look is gone or stays letters
    {
        const auto b = read(Tags);
        QVERIFY(!wrong(*b));
        QCOMPARE(b->images.size(), 0u);
        QCOMPARE(b->links.size(), 0u);
        QVERIFY(b->text.contains(u"Press"_s) && b->text.contains(u"para bold"_s) && b->text.contains(u"end"_s));
        QCOMPARE(styled(*b, Book::Bold), u"bold"_s);
        QVERIFY(!b->text.contains(u"alert(1)"_s) && !b->text.contains(u"a comment"_s) && !b->text.contains(u"onmouseover"_s));
    }

    void addresses_data()
    {
        QTest::addColumn<QString>("written");
        QTest::addColumn<int>("kind");
        QTest::addColumn<QString>("path");
        using A = Files::Address;
        const auto row = [](const char *written, int kind, const char *path = "") { QTest::newRow(written) << QString::fromUtf8(written) << kind << QString::fromUtf8(path); };
        row("http://a.example/x y", A::Web, "http://a.example/x%20y");
        row("HTTPS://A.example", A::Web, "https://a.example");
        row("https://bank.example@evil.example/", A::Web, "https://bank.example@evil.example/");
        row("https://ex\u0430mple.org/", A::Web, "https://xn--exmple-4nf.org/"); // a Cyrillic letter
        row("//host/share/x.png", A::Web, "https://host/share/x.png"); // never a path
        row("\\\\host\\share\\x.png", A::Web, "https://host/share/x.png");
        row("mailto:a@b.example", A::Web, "mailto:a@b.example");
        row("javascript:alert(1)", A::Refused);
        row("JaVaScRiPt:alert(1)", A::Refused);
        row(" javascript:alert(1)", A::Refused);
        row("vbscript:x", A::Refused);
        row("data:text/html,<script>", A::Data);
        row("file://host/share/x.md", A::Refused);
        row("file:////host/share/x.md", A::Refused);
        row("file:relative", A::Refused);
        row("file:///tmp/a%20b.md#c", A::Local, "/tmp/a b.md");
        row("file://localhost/tmp/a.md", A::Local, "/tmp/a.md");
        row("smb://host/share", A::Refused);
        row("sftp://host/", A::Refused);
        row("ssh://host", A::Refused);
        row("tel:1", A::Refused);
        row("vscode://x", A::Refused);
        row("ftp://host/x", A::Refused);
        row("qrc:/x", A::Refused);
        row("%2F%2Fhost/share", A::Refused);
        row("/%2Fhost/share", A::Refused);
        row("a/b.md?x=1#p", A::Local, "a/b.md");
        row("#part", A::Here);
        row("", A::Nothing);
        row("C:\\x", A::Refused);
        row("http://", A::Refused);
        row("http:///x", A::Refused);
    }
    void addresses()
    {
        QFETCH(QString, written);
        QFETCH(int, kind);
        QFETCH(QString, path);
        const Files::Address address = Files::address(written);
        QCOMPARE(int(address.kind), kind);
        if (!path.isEmpty())
            QCOMPARE(address.path, path);
    }

    void links() // nothing opens by itself
    {
        put(at("l/other.md"), "# Other\n\n## Low\n" + QByteArray("\ntext\n").repeated(100));
        put(at("l/sp ace.md"), "x");
        put(at("l/notes.txt"), "x");
        put(at("l/tool.sh"), "#!/bin/sh\n");
        put(at("l/run"), "x");
        QFile::setPermissions(at("l/run"), QFile::ReadOwner | QFile::ExeOwner);
        put(at("l/app.desktop"), "[Desktop Entry]\nType=Application\nExec=x\n");
        put(at("l/hidden.txt"), "[Desktop Entry]\nType=Application\nExec=x\n");
        put(at("l/a.jar"), "PK");
        QDir().mkpath(at("l/folder"));
        QFile::link(u"run"_s, at("l/innocent.txt"));
        QFile::link(u"loop"_s, at("l/loop"));
        mkfifo(QFile::encodeName(at("l/pipe.md")).constData(), 0600);
        put(at("l/a.md"), "[w](http://a.example/x) [js](javascript:alert(1)) [d](data:text/html,x) [sh](file://host/x.md) [t](notes.txt) [p](tool.sh) [r](run) [k](app.desktop) [h](hidden.txt) [j](a.jar) "
                          "[f](folder) [i](innocent.txt) [o](loop) [q](pipe.md) [n](none.md) [dev](/dev/zero) [proc](/proc/self/environ) [nul](a%00b) [m](other.md#low) [s](sp%20ace) [here](#nowhere)\n");
        Desk desk;
        QVERIFY(desk.open(at("l/a.md")));
        QSignalSpy asked(&desk.reader, &Reader::asked), refused(&desk.reader, &Reader::refused), lost(&desk.reader, &Reader::lost), books(&desk.reader, &Reader::bookChanged), failed(&desk.reader, &Reader::unopened);
        const auto kind = [&](const QString &link) {
            asked.clear();
            desk.click(link);
            return asked.isEmpty() ? QString() : asked.last().at(0).toString();
        };
        QCOMPARE(kind(u"w"_s), u"web"_s);
        QCOMPARE(asked.last().at(1).toString(), u"http://a.example/x"_s);
        QCOMPARE(kind(u"t"_s), u"file"_s);
        for (const QString &link : {u"p"_s, u"r"_s, u"k"_s, u"h"_s, u"j"_s, u"i"_s, u"q"_s})
            QVERIFY2(kind(link) == u"program"_s, qPrintable(link));
        QCOMPARE(kind(u"f"_s), u"folder"_s);
        QCOMPARE(kind(u"dev"_s), u"disk"_s);
        QCOMPARE(kind(u"proc"_s), u"disk"_s);
        for (const QString &link : {u"js"_s, u"d"_s, u"sh"_s}) {
            refused.clear();
            QCOMPARE(kind(link), QString());
            QCOMPARE(refused.count(), 1);
        }
        for (const QString &link : {u"o"_s, u"n"_s, u"nul"_s, u"here"_s}) {
            lost.clear();
            QCOMPARE(kind(link), QString());
            QVERIFY2(lost.count() == 1, qPrintable(link));
        }
        QCOMPARE(books.count(), 0);
        // a program isn't opened after a yes either
        desk.reader.openOutside(at("l/tool.sh"));
        QCOMPARE(asked.last().at(0).toString(), u"program"_s);
        // another document is, in here, and there is a way back
        desk.click(u"m"_s);
        QTRY_COMPARE(books.count(), 1);
        QCOMPARE(desk.reader.title(), u"other.md"_s);
        QCOMPARE(desk.reader.place.block, 1);
        desk.reader.back();
        QTRY_COMPARE(desk.reader.title(), u"a.md"_s);
        QTRY_VERIFY(!desk.reader.busy());
        desk.click(u"s"_s);
        QTRY_COMPARE(desk.reader.title(), u"sp ace.md"_s);
        QVERIFY(desk.reader.canBack() && !desk.reader.canForward());
    }

    void opened() // each kind of thing that isn't a document
    {
        mkfifo(QFile::encodeName(at("fifo")).constData(), 0600);
        put(at("secret.md"), "x");
        QFile::setPermissions(at("secret.md"), {});
        Reader reader;
        QSignalSpy spy(&reader, &Reader::unopened);
        const std::pair<QString, QString> all[] = {{at("fifo"), u"notfile"_s}, {m_dir.path(), u"notfile"_s}, {at("nothing.md"), u"missing"_s}, {u"/dev/zero"_s, u"notfile"_s}, {at("secret.md"), u"denied"_s}};
        for (const auto &[path, why] : all) {
            if (why == u"denied"_s && !geteuid())
                continue;
            spy.clear();
            reader.openPath(path);
            QTRY_COMPARE(spy.count(), 1);
            QCOMPARE(spy[0][1].toString(), why);
        }
        QFile huge(at("huge.md"));
        QVERIFY(huge.open(QFile::WriteOnly) && huge.resize(300ll << 20)); // it takes no room
        spy.clear();
        reader.openPath(at("huge.md"));
        QTRY_COMPARE(spy.count(), 1);
        QCOMPARE(spy[0][1].toString(), u"big"_s);
        reader.open(QUrl(u"file://host/share/x.md"_s));
        reader.open(QUrl(u"https://a.example/x.md"_s));
        QCOMPARE(spy.last().at(1).toString(), u"remote"_s);
    }

    void silent() // no connection without a yes, from any place that can name an address
    {
        Server server;
        QVERIFY(server.isListening());
        put(at("s/ext.svg"), "<?xml version='1.0'?><?xml-stylesheet href='" + server.at("/css") + "'?><!DOCTYPE svg [<!ENTITY e SYSTEM '" + server.at("/entity") + "'>]><svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' width='40' height='40'><style>@import url(" + server.at("/import")
                + "); rect { fill: url(" + server.at("/fill") + ") }</style><rect width='40' height='40' fill='blue'/><image xlink:href='" + server.at("/xlink") + "' width='40' height='40'/><image href='" + server.at("/href") + "' width='40' height='40'/><use href='" + server.at("/use") + "#a'/><text>&e;</text></svg>");
        const QByteArray to = server.at("");
        put(at("s/a.md"), "---\ncover: " + to + "/meta.png\nbanner: ![](" + to + "/front.png)\n---\n![a](" + to + "/md.png) ![b][ref] <img src=\"" + to + "/html.png\" srcset=\"" + to + "/set.png 2x\"> [![](" + to + "/linked.png)](" + to + "/link) <picture><source srcset=\"" + to
                + "/source.png\"><img src='" + to + "/picture.png'></picture>\n\n<table background=\"" + to + "/bg.png\"><tr><td><img src=" + to + "/cell.png></td></tr></table>\n\n![](//127.0.0.1:" + QByteArray::number(server.serverPort()) + "/bare.png) ![](ext.svg) ![[" + to + "/wiki.png]] <img src=\"data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'><image href='" + to
                + "/data.png' width='9' height='9'/></svg>\">\n\n" + to + "/auto.png <" + to + "/angle.png>\n\n<link rel=preload href=\"" + to + "/pre\"><video poster=\"" + to + "/poster\" src=\"" + to + "/video\"></video><style>@import '" + to + "/style';</style>\n\n[ref]: " + to + "/ref.png\n");
        Desk desk({900, 2000});
        QVERIFY(desk.open(at("s/a.md")));
        QVERIFY(desk.settled());
        QTest::qWait(700);
        QCOMPARE(server.came, 0);
        QVERIFY(desk.reader.blocked() >= 6);
        // hovering, looking for and copying don't either
        desk.page.selectAll();
        desk.page.copy();
        desk.page.look(u"png"_s, false, true);
        QTest::mouseMove(&desk.window, QPoint(300, 100));
        QTest::qWait(300);
        QCOMPARE(server.came, 0);
        // the proof that the server would have known: a yes loads them, and says nothing about who asks
        desk.reader.allowImages();
        QVERIFY(desk.settled());
        QTRY_VERIFY(server.came >= 6);
        QVERIFY(server.asked.contains("/md.png") && server.asked.contains("/html.png") && server.asked.contains("/ref.png"));
        QVERIFY(server.asked.contains("\x16\x03")); // "//host" is asked with TLS
        for (const char *never : {"/css", "/entity", "/import", "/fill", "/xlink", "/href", "/use", "/data.png", "/video", "/poster", "/pre ", "/style", "/bg.png", "/link ", "/auto.png", "Cookie", "Referer", "en-US", "pt-BR"})
            QVERIFY2(!server.asked.contains(never), never);
        QVERIFY(hasColor(desk.picture, [](QColor c) { return c == QColor(Qt::green); }));
        // the yes is for this document only
        const int came = server.came;
        put(at("s/b.md"), "![](" + to + "/other.png)");
        QVERIFY(desk.open(at("s/b.md")));
        QVERIFY(desk.settled());
        QTest::qWait(300);
        QCOMPARE(server.came, came);
        QCOMPARE(desk.reader.blocked(), 1);
    }

    void leaving() // in the middle of everything
    {
        Server server;
        QByteArray text;
        for (int i = 0; i < 30; ++i)
            text += "![](" + server.at("/") + QByteArray::number(i) + ".png) ![](x" + QByteArray::number(i) + ".png) ![[y" + QByteArray::number(i) + ".png]]\n\n```cpp\nint a;\n```\n\n";
        for (int i = 0; i < 30; ++i)
            put(at(("q/x" + QByteArray::number(i) + ".png").constData()), png(Qt::red, 900, 900));
        put(at("q/a.md"), text);
        put(at("q/b.md"), text);
        for (int wait = 0; wait < 60; wait += 3) {
            Desk desk({900, 3000});
            QVERIFY(desk.open(at("q/a.md")));
            desk.reader.allowImages();
            desk.draw();
            QTest::qWait(wait);
            if (wait % 2) {
                desk.reader.openPath(at("q/b.md"));
                QTest::qWait(wait / 3);
            }
            desk.page.look(u"int"_s, false, true);
        }
    }

    void images() // what isn't a good image of this disk
    {
        put(at("i/good.png"), png(Qt::red));
        put(at("i/cut.png"), png(Qt::red, 400, 400).first(120));
        put(at("i/text.png"), "this is text");
        put(at("i/empty.png"), "");
        QByteArray large = png(Qt::red);
        large.replace(16, 8, QByteArray::fromHex("7fffffff7fffffff")); // says that it is enormous
        put(at("i/bomb.png"), large);
        put(at("i/deep.svg"), "<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'>" + QByteArray("<g>").repeated(200000) + QByteArray("</g>").repeated(200000) + "</svg>");
        put(at("i/loop.svg"), "<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'><defs><g id='a'><use href='#b'/></g><g id='b'><use href='#a'/></g></defs><use href='#a'/></svg>");
        put(at("i/spy.svg"), "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' width='40' height='30'><rect width='40' height='30' fill='blue'/><image xlink:href='" + at("i/good.png").toUtf8() + "' width='40' height='30'/><image xlink:href='good.png' width='40' height='30'/></svg>");
        mkfifo(QFile::encodeName(at("i/pipe.png")).constData(), 0600);
        QFile::link(u"/dev/zero"_s, at("i/zero.png"));
        QFile::link(u"ring.png"_s, at("i/ring.png"));
        put(at("i/a.md"), "![](good.png) ![](cut.png) ![](text.png) ![](empty.png) ![](bomb.png)\n\n![](deep.svg) ![](loop.svg) ![](spy.svg) ![](pipe.png) ![](zero.png) ![](ring.png) ![](file://host/x.png) ![](/dev/zero) ![](smb://h/x.png) ![](javascript:x) ![](mailto:a@b) ![](none.png) ![[good.png]] ![[../good.png]] <img src=\"data:image/png;base64,"
                + png(Qt::yellow).toBase64() + "\">\n");
        Desk desk({900, 1600});
        QVERIFY(desk.open(at("i/a.md")));
        QVERIFY(desk.settled());
        const auto state = [&](int i) { return desk.images().at(i).state; };
        const auto why = [&](int i) { return desk.images().at(i).wrong; };
        QCOMPARE(state(0), Images::Shown);
        for (const int i : {1, 2, 3, 4, 5, 8, 10, 11, 13, 14, 15, 16})
            QVERIFY2(state(i) == Images::Failed || (i == 1 && state(i) == Images::Shown) || (i == 5 && state(i) == Images::Shown), qPrintable(QString::number(i)));
        QCOMPARE(why(16), Decoder::Missing);
        QCOMPARE(why(11), Decoder::Refused);
        QCOMPARE(state(9), Images::Blocked); // another disk
        QCOMPARE(state(12), Images::Blocked);
        QCOMPARE(state(17), Images::Shown);
        QCOMPARE(state(19), Images::Shown);
        // the image inside an image can't read a file of the user
        QCOMPARE(state(7), Images::Shown);
        QVERIFY(!hasColor(desk.images().at(7).image, [](QColor c) { return c.red() > 128; }));
        // a yes opens other disks, but still no device
        desk.reader.allowImages();
        QVERIFY(desk.settled());
        QCOMPARE(state(9), Images::Failed);
        QCOMPARE(state(12), Images::Failed);
    }

    void confined() // the process that opens images, from the inside
    {
        put(at("mine.txt"), "x");
        QProcess self;
        self.start(QCoreApplication::applicationFilePath(), {u"--confined"_s, at("mine.txt")});
        QVERIFY(self.waitForFinished(20000));
        QCOMPARE(self.readAllStandardOutput().trimmed(), "confined"_ba);
        QCOMPARE(self.exitCode(), 0);
        QVERIFY(!QFileInfo::exists(at("mine.txt.new")));
    }

    void slow() // a helper that never answers is ended
    {
        Pool pool(1);
        pool.limit = 300;
        int ends[2];
        QVERIFY(!pipe(ends)); // nobody writes to it, so reading waits for good
        bool done = false;
        Decoder::About got;
        pool.ask(ends[0], {10, 10}, [&](const Decoder::About &about, const QImage &) { done = true; got = about; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
        QVERIFY(got.wrong != Decoder::Nothing);
        close(ends[1]);
        QFile file(at("after.png"));
        put(file.fileName(), png(Qt::red));
        done = false;
        pool.ask(open(QFile::encodeName(file.fileName()).constData(), O_RDONLY), {10, 10}, [&](const Decoder::About &about, const QImage &) { done = true; got = about; });
        pool.limit = 20000;
        QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
        QCOMPARE(int(got.wrong), int(Decoder::Nothing));
        QCOMPARE(got.confined, 1);
    }

    void hostile_data()
    {
        QTest::addColumn<QByteArray>("bytes");
        const auto row = [](const char *name, const QByteArray &bytes) { QTest::newRow(name) << bytes; };
        const auto times = [](const char *s, int n) { return QByteArray(s).repeated(n); };
        row("empty", "");
        row("spaces", " \n\t\n");
        row("nul", QByteArray("a\0b\n\n# \0c\n", 10));
        row("invalid", "\xff\xfe\x80 abc \xc3( \xed\xa0\x80 \xf8\x88\x80\x80\x80 # \xf0\x9f\x98");
        row("utf16", QByteArray::fromHex("fffe2300200041000a00"));
        row("bom", "\xef\xbb\xbf# Head\n");
        row("quotes", times("> ", 100000) + "x");
        row("quote lines", times("> ", 500) + "a\n" + times("> ", 500) + "b\n");
        row("lists", [&] { QByteArray s; for (int i = 0; i < 1500; ++i) s += QByteArray(i * 2, ' ') + "- a\n"; return s; }());
        row("numbers", times("1. ", 50000) + "x");
        row("stars", times("*a ", 100000));
        row("stars 2", times("**a *b ", 50000) + times("** * ", 50000));
        row("lines", times("a_ __", 60000));
        row("brackets", times("[", 200000));
        row("brackets 2", times("[a](", 60000));
        row("brackets 3", times("![[", 60000) + times("]]", 60000));
        row("images", times("![", 60000) + times("](x)", 60000));
        row("ticks", [] { QByteArray s; for (int i = 1; i < 1500; ++i) s += QByteArray(i, '`') + ' '; return s; }());
        row("equals", times("==a ", 60000));
        row("dollars", times("$a ", 60000));
        row("tags", times("<b>", 100000));
        row("tags 2", times("<div><p><blockquote>", 30000));
        row("tags 3", times("<div>\n\n", 30000) + "x" + times("</div>", 40000));
        row("open tag", "<div " + times("a='b' ", 100000));
        row("comments", times("<!-", 60000) + times("<!--", 30000));
        row("angles", times("<", 200000));
        row("tables in tables", times("<table><tr><td>", 20000) + "x");
        row("entities", times("&amp;&#x110000;&#0;&nosuch;&", 20000));
        row("references", times("[a]: x\n", 50000) + times("[a]", 50000));
        row("notes", [] { QByteArray s; for (int i = 0; i < 20000; ++i) s += "[^" + QByteArray::number(i) + "] "; s += "\n\n"; for (int i = 0; i < 20000; ++i) s += "[^" + QByteArray::number(i) + "]: x\n"; return s; }());
        row("note in itself", "a[^a]\n\n[^a]: b[^a] c[^b]\n[^b]: [^a]\n");
        row("wide table", times("|a", 5000) + "|\n" + times("|-", 5000) + "|\n" + times("|b", 5000) + "|\n");
        row("table bomb", times("|a", 1000) + "|\n" + times("|-", 1000) + "|\n" + times("|\n", 20000)); // the cells that aren't there
        row("one word", times("a", 3000000));
        row("one line", times("word ", 600000));
        row("marks", "a" + times("\xcc\x81", 200000));
        row("directions", times("\xe2\x80\xae\xe2\x80\xab", 50000) + "abc");
        row("heads", times("# a\n", 50000));
        row("rules", times("---\n", 50000));
        row("callouts", times("> [!note]\n", 20000));
        row("front", "---\n" + times("a: b\n", 50000) + "---\n");
        row("front open", "---\n" + times("a: b\n", 50000));
        row("code", "```" + times("x", 100000) + "\n" + times("\n", 100000));
        row("code line", "```c\n" + times("int a = 1; ", 100000) + "\n```\n");
        row("maths", "$$\n" + times("{", 100000));
        row("returns", times("a\r", 50000) + times("\r\n", 50000));
        row("breaks", times("<br>", 100000));
        row("sizes", "<img src=x width=1e999 height=-5><img src=x width=99999999999999999><img src=x width='nan%'><ol start=99999999999><li>a</li></ol><h9>x</h9><td>lone</td></table></li>");
    }
    void hostile() // opened, laid out, drawn, scrolled through and searched, each step in time
    {
        QFETCH(QByteArray, bytes);
        put(at("h/a.md"), bytes);
        QElapsedTimer timer;
        timer.start();
        Desk desk;
        QVERIFY(desk.open(at("h/a.md")));
        QVERIFY2(!wrong(*desk.page.book()), wrong(*desk.page.book()));
        qint64 longest = 0;
        const auto step = [&](auto what) {
            QElapsedTimer one;
            one.start();
            what();
            desk.draw();
            longest = qMax(longest, one.elapsed());
        };
        step([&] { desk.page.scrollBy(500); });
        for (const qreal at : {0.3, 0.7, 1.0, 0.0})
            step([&] { desk.page.scrollTo(at); });
        step([&] { desk.page.scrollBy(-100000); });
        step([&] { desk.page.selectAll(); });
        step([&] { QTest::keyClick(&desk.window, Qt::Key_Tab); });
        desk.page.look(u"a"_s, false, true);
        QTest::qWait(30);
        QVERIFY2(timer.elapsed() < 15000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY2(longest < 1000, qPrintable(QString::number(longest)));
        if (timer.elapsed() > 1500 || longest > 150)
            qInfo("%lld ms in all, the longest step %lld ms", timer.elapsed(), longest);
    }

    void noise() // parts of Markdown and bytes, thrown together
    {
        QRandomGenerator random(28);
        const QByteArrayList bits{"#", "# ", "\n", "\n\n", "- ", "1. ", "> ", "> [!tip] ", "|", "|-|-|\n", "```", "`", "$", "$$", "*", "**", "_", "~~", "==", "[", "]", "(", ")", "![", "[[", "]]", "<", ">", "<b>", "</b>", "<table>", "<tr>", "<td>", "</td>", "</table>", "<li>", "<ul>", "</ul>", "<details>", "<summary>", "</summary>", "<h2>", "</h2>",
            "<pre>", "</pre>", "<code>", "<br>", "<img src=x>", "<a href='#x'>", "</a>", "<div align=center>", "</div>", "<script>", "</script>", "<!--", "-->", "&amp;", "&#x1F600;", "[^1]", "[^1]: ", "---\n", "    ", "\t", "\\", "a", "word ", "\xc3\xa9", "\xf0\x9f\x98\x80", "\xff", QByteArray(1, '\0'), "http://x.y ", "\r", "- [x] ", "x: y\n", "%"};
        for (int n = 0; n < 12000; ++n) {
            QByteArrayList some{n % 5 ? "" : "---\n"};
            for (int i = random.bounded(60); i >= 0; --i)
                some += bits[random.bounded(int(bits.size()))];
            if (const char *what = wrong(*read(some.join()))) {
                for (qsizetype i = 0; i < some.size();) { // the least of it that is still wrong
                    QByteArrayList less = some;
                    less.removeAt(i);
                    wrong(*read(less.join())) ? void(some = less) : void(++i);
                }
                qWarning() << some.join();
                QFAIL(what);
            }
        }
        Desk desk({500, 400});
        for (int n = 0; n < 60; ++n) { // and drawn
            QByteArray bytes;
            for (int i = 0; i < 400; ++i)
                bytes += bits[random.bounded(int(bits.size()))];
            put(at("noise.md"), bytes);
            QVERIFY(desk.open(at("noise.md")) || true);
            desk.page.scrollTo(random.generateDouble());
            desk.draw();
            for (int i = 0; i < 20; ++i)
                desk.page.hitAt(QPointF(random.bounded(500), random.bounded(400)));
        }
    }

    // ---- a file that changes

    void changes()
    {
        QByteArray text;
        for (int i = 0; i < 400; ++i)
            text += "Paragraph number " + QByteArray::number(i) + "\n\n";
        put(at("c/a.md"), text);
        Desk desk;
        QVERIFY(desk.open(at("c/a.md")));
        const auto top = [&] { return part(*desk.page.book(), desk.page.book()->blocks[desk.reader.place.block]); };
        desk.page.scrollTo(0.5);
        desk.page.scrollBy(7);
        desk.draw();
        const QString words = top();
        const qreal y = desk.reader.place.y;
        QVERIFY(words.contains(u"number "_s) && desk.reader.place.block > 100);
        QSignalSpy books(&desk.reader, &Reader::bookChanged);
        const auto same = [&] { desk.draw(); return top() == words && qAbs(desk.reader.place.y - y) < 1; };
        // more above, less above, more below; written in place, and put in its place as editors do
        put(at("c/a.md"), "# New\n\nMore\n\n" + text);
        QTRY_COMPARE(books.count(), 1);
        QVERIFY(same());
        put(at("c/new"), text.sliced(text.indexOf("Paragraph number 9\n")));
        QVERIFY(!rename(QFile::encodeName(at("c/new")).constData(), QFile::encodeName(at("c/a.md")).constData()));
        QTRY_COMPARE(books.count(), 2);
        QVERIFY(same());
        put(at("c/a.md"), text + "End\n");
        QTRY_COMPARE(books.count(), 3);
        QVERIFY(same());
        QVERIFY(books.last().at(0).toBool());
        // the same bytes again are no news
        QTest::qWait(300);
        put(at("c/a.md"), text + "End\n");
        QTest::qWait(600);
        QCOMPARE(books.count(), 3);
        // gone: what was read stays, and it comes back
        QSignalSpy gone(&desk.reader, &Reader::goneChanged);
        QVERIFY(QFile::remove(at("c/a.md")));
        QTRY_COMPARE(gone.count(), 1);
        QVERIFY(same());
        put(at("c/a.md"), text);
        QTRY_COMPARE(gone.count(), 2);
        QVERIFY(same());
        // the folder goes too
        QVERIFY(!rename(QFile::encodeName(at("c")).constData(), QFile::encodeName(at("c2")).constData()));
        QTest::qWait(400);
        QVERIFY(same());
        // cut to nothing, or no text at all
        QVERIFY(!rename(QFile::encodeName(at("c2")).constData(), QFile::encodeName(at("c")).constData()));
        desk.reader.reload();
        QTRY_VERIFY(!desk.reader.busy());
        put(at("c/a.md"), "");
        QTRY_COMPARE(desk.page.book()->text, QString());
        desk.draw();
        put(at("c/a.md"), QByteArray::fromHex("00ff00ff00"));
        QTRY_VERIFY(!desk.page.book()->text.isEmpty());
        desk.draw();
        QVERIFY(QFile::remove(at("c/a.md")));
        QVERIFY(QDir().mkdir(at("c/a.md"))); // now it is a folder
        QTest::qWait(500);
        desk.draw();
    }

    void busy() // written to all the time
    {
        put(at("b.md"), "x\n");
        Desk desk;
        QVERIFY(desk.open(at("b.md")));
        QSignalSpy books(&desk.reader, &Reader::bookChanged);
        QByteArray text;
        for (int i = 0; i < 150; ++i) {
            text += "line " + QByteArray::number(i) + "\n\n";
            put(at("b.md"), text);
            QTest::qWait(8);
        }
        QTRY_VERIFY(desk.page.book()->text.contains(u"line 149"_s));
        QVERIFY(books.count() > 2 && books.count() < 60);
    }

    // ---- the notes around it

    void hunt()
    {
        put(at("v/.obsidian/app.json"), "{}");
        put(at("v/day/today.md"), "[[Boats]] [[deep/Same]] [[Nothing]] [[tool.sh]] [[../../etc/passwd]] [[hid]]");
        put(at("v/Boats.md"), "# Boats");
        put(at("v/x/deep/Same.md"), "a");
        put(at("v/y/z/Same.md"), "b");
        put(at("v/tool.sh"), "#!/bin/sh");
        put(at("v/.trash/hid.md"), "c");
        put(at("outside.md"), "d");
        QDir().mkpath(at("v/ring"));
        QFile::link(at("v"), at("v/ring/again")); // a folder in itself
        const QString day = at("v/day");
        QCOMPARE(Files::root(day), at("v"));
        QCOMPARE(Files::find(day, u"boats"_s, false), at("v/Boats.md"));
        QCOMPARE(Files::find(day, u"deep/same"_s, false), at("v/x/deep/Same.md"));
        QCOMPARE(Files::find(day, u"tool.sh"_s, false), at("v/tool.sh"));
        for (const QString &name : {u"Nothing"_s, u"outside"_s, u"../outside"_s, u"../../outside.md"_s, u"hid"_s, u""_s, u"/"_s, u"."_s, u".."_s, u"a\0b"_s})
            QCOMPARE(Files::find(day, name, false), QString());
        Desk desk;
        QVERIFY(desk.open(at("v/day/today.md")));
        QSignalSpy asked(&desk.reader, &Reader::asked), lost(&desk.reader, &Reader::lost);
        desk.click(u"tool.sh"_s);
        QTRY_COMPARE(asked.count(), 1);
        QCOMPARE(asked[0][0].toString(), u"program"_s);
        desk.click(u"Nothing"_s);
        QTRY_COMPARE(lost.count(), 1);
        desk.click(u"Boats"_s);
        QTRY_COMPARE(desk.reader.title(), u"Boats.md"_s);
    }

    // ---- reading

    void selecting()
    {
        put(at("sel.md"), "# Head\n\nOne **two** three\n\n| a | b |\n|---|---|\n| c | d |\n\n```\ncode here\n```\n\n[link](#head)\n");
        Desk desk;
        QVERIFY(desk.open(at("sel.md")));
        const QString all = desk.page.book()->text;
        const int two = int(all.indexOf(u"two"_s));
        const QPoint place = desk.page.boxOf(two + 1).center().toPoint();
        QTest::mouseDClick(&desk.window, Qt::LeftButton, {}, place);
        QCOMPARE(desk.page.selectedText(), u"two"_s);
        QSignalSpy copied(&desk.page, &Page::copied);
        desk.page.copy();
        QCOMPARE(QGuiApplication::clipboard()->text(), u"two"_s);
        QCOMPARE(copied.count(), 1);
        for (int pos = 0; pos < all.size(); ++pos) // from a place to a letter and back
            if (const QRectF box = desk.page.boxOf(pos); !box.isEmpty() && all[pos].isLetterOrNumber())
                QCOMPARE(desk.page.positionAt(box.center() - QPointF(box.width() / 4, 0)), pos);
        desk.page.selectAll();
        const QString text = desk.page.selectedText();
        QVERIFY(text.contains(u"One two three"_s) && text.contains(u"c\td"_s) && text.contains(u"code here"_s));
        desk.page.copyCode(0);
        QCOMPARE(QGuiApplication::clipboard()->text().trimmed(), u"code here"_s);
        // with the keyboard only
        desk.page.forceActiveFocus();
        for (int i = 0; i < 6 && desk.page.focused().link < 0; ++i)
            QTest::keyClick(&desk.window, Qt::Key_Tab);
        QCOMPARE(desk.page.focused().link, 0);
        QTest::keyClick(&desk.window, Qt::Key_Return);
        QVERIFY(desk.reader.canBack());
    }

    void finding()
    {
        QByteArray text;
        for (int i = 0; i < 3000; ++i)
            text += "Boat and boat " + QByteArray::number(i) + "\n\n";
        put(at("find.md"), text);
        Desk desk;
        QVERIFY(desk.open(at("find.md")));
        desk.page.look(u"boat"_s, false, true);
        QTRY_COMPARE(desk.page.matches(), 6000);
        QCOMPARE(desk.page.match(), 1);
        desk.page.step(-1);
        QCOMPARE(desk.page.match(), 6000);
        desk.draw();
        QVERIFY(desk.reader.place.block > 2900);
        desk.page.look(u"boat"_s, true, false);
        QTRY_COMPARE(desk.page.matches(), 3000);
        desk.page.look(u"zebra"_s, false, true);
        QTRY_VERIFY(!desk.page.property("searching").toBool());
        QCOMPARE(desk.page.matches(), 0);
        desk.page.step(1);
        desk.page.stopLooking();
    }

    void history()
    {
        put(at("one.md"), "# One\n\n" + QByteArray("text\n\n").repeated(200) + "# Low\n");
        put(at("two.md"), "# Two\n");
        Desk desk;
        QVERIFY(desk.open(at("one.md")));
        desk.page.scrollTo(0.5);
        desk.draw();
        const int block = desk.reader.place.block;
        QVERIFY(desk.open(at("two.md")));
        desk.reader.back();
        QTRY_COMPARE(desk.reader.title(), u"one.md"_s);
        QCOMPARE(desk.reader.place.block, block);
        QVERIFY(desk.reader.canForward());
        desk.reader.forward();
        QTRY_COMPARE(desk.reader.title(), u"two.md"_s);
        const QStringList recent = QSettings().value(u"recent"_s).toStringList();
        QCOMPARE(recent, (QStringList{at("two.md"), at("one.md")}));
        QCOMPARE(QSettings().value(u"recentTimes"_s).toStringList().size(), 2);
        desk.reader.setRemembers(false); // what was there is forgotten too
        QVERIFY(desk.open(at("one.md")));
        QVERIFY(QSettings().value(u"recent"_s).toStringList().isEmpty() && !QSettings().contains(u"recentTimes"_s));
        desk.reader.setRemembers(true);
        Reader other; // another window
        other.openPath(at("two.md"));
        QTRY_COMPARE(QSettings().value(u"recent"_s).toStringList(), QStringList{at("two.md")});
        QVERIFY(desk.open(at("two.md")) && desk.open(at("one.md")));
        QCOMPARE(QSettings().value(u"recent"_s).toStringList(), (QStringList{at("one.md"), at("two.md")}));
        desk.reader.forgetRecent();
        QVERIFY(QSettings().value(u"recent"_s).toStringList().isEmpty());
    }

    void coloring()
    {
        Colors colors;
        QSignalSpy spy(&colors, &Colors::done);
        colors.ask(3, u"int a = 1; // note\n"_s, u"cpp"_s, true);
        QTRY_COMPARE(spy.count(), 1);
        QCOMPARE(spy[0][0].toInt(), 3);
        QVERIFY(spy[0][1].value<Colors::Ranges>().size() >= 2);
        spy.clear();
        colors.ask(1, u"x"_s, u"no-such-language"_s, true); // nothing happens, or no colors
        QTest::qWait(100);
        QVERIFY(spy.isEmpty() || spy[0][1].value<Colors::Ranges>().isEmpty());
    }

    void large() // 12 MB: opens, and no step of reading it is long
    {
        QByteArray text;
        for (int i = 0; text.size() < 12'000'000; ++i)
            text += "## Part " + QByteArray::number(i) + "\n\nSome *words* about the [part](#x) and `code`, long enough to be a paragraph that takes more than one line in the window.\n\n- one\n- two\n\n| a | b |\n|---|---|\n| 1 | 2 |\n\n";
        put(at("large.md"), text);
        Desk desk;
        QElapsedTimer timer;
        timer.start();
        QVERIFY(desk.open(at("large.md")));
        const qint64 open = timer.elapsed();
        qint64 longest = 0;
        for (int i = 0; i < 300; ++i) {
            timer.restart();
            if (i % 10)
                desk.page.scrollBy(120);
            else
                desk.page.scrollTo(i / 300.0);
            desk.draw();
            longest = qMax(longest, timer.elapsed());
        }
        qInfo("opened in %lld ms, the longest step %lld ms, %d blocks laid out of %zu", open, longest, desk.page.laidOut(), desk.page.book()->blocks.size());
        QVERIFY(open < 5000);
        QVERIFY(longest < 200);
        QVERIFY(desk.page.laidOut() < 2000);
    }
};

// What the process that opens images can still do. All of it has to fail.
static int confinedSelf(const char *mine)
{
    const auto open1 = [](const char *path, int flags) { const int fd = open(path, flags, 0600); if (fd >= 0) close(fd); return fd >= 0; };
    if (!open1(mine, O_RDONLY) || !Decoder::confine()) { // could before, can't after
        puts("nothing to see");
        return 1;
    }
    QByteArray can;
    for (const int family : {AF_INET, AF_INET6, AF_UNIX, AF_NETLINK})
        if (socket(family, SOCK_STREAM, 0) >= 0 || socket(family, SOCK_DGRAM, 0) >= 0)
            can += "socket ";
    if (open1(mine, O_RDONLY))
        can += "read ";
    if (open1(mine, O_WRONLY) || open1((QByteArray(mine) + ".new").constData(), O_WRONLY | O_CREAT))
        can += "write ";
    if (!unlink(mine))
        can += "delete ";
    if (!kill(getppid(), 0))
        can += "signal ";
    if (!open1("/etc/fonts/fonts.conf", O_RDONLY) && !access("/etc/fonts/fonts.conf", R_OK))
        can += "(no fonts) ";
    fflush(stdout);
    char *none[] = {nullptr};
    char name[] = "true";
    char *arguments[] = {name, nullptr};
    execve("/usr/bin/true", arguments, none);
    puts(can.isEmpty() ? "confined" : can.constData());
    return can.isEmpty() ? 0 : 1;
}

int main(int argc, char *argv[])
{
    if (argc == 2 && !qstrcmp(argv[1], "--decoder"))
        return Decoder::run(argc, argv);
    if (argc == 3 && !qstrcmp(argv[1], "--confined"))
        return confinedSelf(argv[2]);
    QStandardPaths::setTestModeEnabled(true);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(u"waldrich-markdown-test"_s);
    QCoreApplication::setApplicationName(u"waldrich-markdown-test"_s);
    TestMarkdown tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_markdown.moc"
