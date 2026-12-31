// SPDX-License-Identifier: GPL-3.0-or-later
#include "reader.h"
#include "files.h"

#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

static constexpr qint64 MostFile = 256 << 20;

// ---- headings

void Outline::setBook(std::shared_ptr<const Book> book)
{
    beginResetModel();
    m_book = std::move(book);
    endResetModel();
    Q_EMIT changed();
}

QVariant Outline::data(const QModelIndex &index, int role) const
{
    if (!m_book || index.row() < 0 || index.row() >= count())
        return {};
    const Book::Head &head = m_book->heads[index.row()];
    return role == Qt::DisplayRole ? QVariant(head.text) : role == Qt::UserRole ? QVariant(head.level) : QVariant();
}

// ---- the document

Reader::Reader(QObject *parent)
    : QObject(parent)
{
    readRecent();
    m_threads.setMaxThreadCount(4); // one that is given up may still be on its way
    m_check.setSingleShot(true);
    m_check.setInterval(150);
    connect(&m_check, &QTimer::timeout, this, &Reader::check);
    const auto soon = [this] {
        if (!m_check.isActive()) // a file that never stops changing is followed too
            m_check.start();
    };
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, soon);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, soon);
    connect(&m_images, &Images::blockedChanged, this, &Reader::blockedChanged);
}

Reader::~Reader()
{
    finish(0);
}

bool Reader::finish(int ms)
{
    if (m_stop)
        *m_stop = true;
    return m_threads.waitForDone(ms);
}

QString Reader::title() const
{
    return QFileInfo(m_path).fileName();
}

Reader::Sign Reader::signOf(const QString &path)
{
    struct stat about;
    if (path.isEmpty() || stat(QFile::encodeName(path).constData(), &about))
        return {};
    return {about.st_mtim.tv_sec * 1'000'000'000ll + about.st_mtim.tv_nsec, about.st_size, about.st_ino};
}

void Reader::open(const QUrl &url)
{
    if (url.isLocalFile() && url.host().isEmpty())
        openPath(url.toLocalFile(), url.fragment(QUrl::FullyDecoded));
    else
        Q_EMIT unopened(url.toDisplayString(), u"remote"_s);
}

void Reader::openPath(const QString &given, const QString &part)
{
    const QString path = QDir::cleanPath(QFileInfo(given).absoluteFilePath());
    if (path == m_path && m_book) {
        if (part.isEmpty() || !jump(part))
            load(path, Again);
        return;
    }
    load(path, New, part);
}

void Reader::load(const QString &path, Why why, const QString &part, Place wanted)
{
    if (path.isEmpty())
        return;
    if (m_stop)
        *m_stop = true;
    m_stop = std::make_shared<std::atomic_bool>(false);
    if (!std::exchange(m_loading, true))
        Q_EMIT busyChanged();
    struct Read {
        std::shared_ptr<const Book> book;
        QString error;
        Sign sign;
        size_t hash = 0;
        bool same = false;
    };
    m_threads.start([this, path, why, part, wanted, stop = m_stop, hash = why == Again && m_book ? m_hash : 0] {
        Read read;
        read.sign = signOf(path);
        const Files::Opened file = Files::open(QFileInfo(path).absolutePath(), path, true, MostFile);
        QFile in;
        if (file.fd < 0) {
            read.error = file.error == Files::Denied ? u"denied"_s : file.error == Files::NotFile ? u"notfile"_s : file.error == Files::TooBig ? u"big"_s : u"missing"_s;
        } else if (!in.open(file.fd, QFile::ReadOnly, QFile::AutoCloseHandle)) {
            read.error = u"denied"_s;
        } else {
            try {
                const QByteArray bytes = in.read(MostFile);
                read.hash = qHash(bytes, 28) | 1;
                read.same = read.hash == hash;
                if (!read.same)
                    read.book = Book::read(bytes, stop.get());
            } catch (const std::bad_alloc &) {
                read.error = u"memory"_s;
            }
        }
        if (*stop)
            return;
        QMetaObject::invokeMethod(this, [this, read, path, why, part, wanted, stop] {
            if (*stop)
                return;
            m_loading = false;
            Q_EMIT busyChanged();
            if (!read.error.isEmpty()) {
                if (path == m_path && read.error == "missing"_L1) {
                    m_sign = {};
                    m_gone = true;
                    Q_EMIT goneChanged();
                    watch();
                    return;
                }
                readRecent();
                if (m_recent.removeAll(path))
                    keepRecent();
                Q_EMIT unopened(QFileInfo(path).fileName(), read.error);
                return;
            }
            m_sign = read.sign;
            m_hash = read.hash;
            if (std::exchange(m_gone, false))
                Q_EMIT goneChanged();
            if (read.same) {
                watch();
                return;
            }
            const std::shared_ptr<const Book> old = std::exchange(m_book, read.book);
            const bool again = path == m_path && old;
            if (again) { // the same words stay where they are
                const auto same = [&](size_t a, size_t b) {
                    const Book::Block &x = old->blocks[a], &y = m_book->blocks[b];
                    return x.kind == y.kind && x.size == y.size && QStringView(old->text).sliced(x.at, x.size) == QStringView(m_book->text).sliced(y.at, y.size);
                };
                const size_t was = old->blocks.size(), is = m_book->blocks.size(), top = qMin(size_t(place.block), was - 1);
                size_t start = 0, end = 0;
                while (start < qMin(was, is) && start <= top && same(start, start))
                    ++start;
                while (start <= top && end < qMin(was, is) - start && end < was - top && same(was - 1 - end, is - 1 - end))
                    ++end;
                if (end >= was - top) { // only what is above it changed
                    place.block = int(is - (was - top));
                } else if (start <= top) { // or it did too, or more than one part: the closest place with the same words
                    size_t best = is;
                    for (size_t next = top; next < qMin(was, top + 20) && best == is; ++next)
                        for (size_t i = start; i < is - end; ++i)
                            if (same(next, i) && (best == is || qAbs(qint64(i) - qint64(next)) < qAbs(qint64(best) - qint64(next))))
                                best = i;
                    place = {int(best < is ? best : qMin(start, is - 1)), best < is && same(top, best) ? place.y : 0};
                }
            } else {
                if (why == New && old) {
                    m_back.append({m_path, place});
                    if (m_back.size() > 100)
                        m_back.removeFirst();
                    m_forward.clear();
                }
                place = wanted;
                m_path = path;
                remember(path);
                m_section = -1;
            }
            m_images.setBook(m_book, m_path);
            m_outline.setBook(m_book);
            watch();
            if (!again)
                Q_EMIT pathChanged();
            Q_EMIT bookChanged(again);
            if (!part.isEmpty())
                if (const int at = m_book->anchor(part); at >= 0) {
                    place = {m_book->blockAt(at), 0};
                    Q_EMIT moved();
                }
            if (signOf(m_path) != m_sign) // it was still being written
                m_check.start();
        }, Qt::QueuedConnection);
    });
}

void Reader::watch()
{
    const QString folder = QFileInfo(m_path).absolutePath();
    const QStringList had = m_watcher.files() + m_watcher.directories();
    for (const QString &path : had)
        if (path != m_path && path != folder)
            m_watcher.removePath(path);
    // the folder tells of a file that comes back, or that takes the place of this one
    if (!had.contains(folder))
        m_watcher.addPath(folder);
    if (!m_watcher.files().contains(m_path) && !m_gone)
        m_watcher.addPath(m_path);
}

void Reader::check()
{
    if (m_path.isEmpty())
        return;
    if (m_loading) {
        m_check.start();
        return;
    }
    const Sign now = signOf(m_path);
    if (now.size < 0) {
        if (!std::exchange(m_gone, true)) {
            m_sign = {};
            Q_EMIT goneChanged();
        }
    } else if (now != m_sign) {
        load(m_path, Again);
    }
}

void Reader::turn(QList<Stop> &from, QList<Stop> &to)
{
    if (from.isEmpty() || m_loading)
        return;
    const Stop stop = from.takeLast();
    to.append({m_path, place});
    if (stop.path == m_path) {
        place = stop.place;
        place.block = qMin(place.block, int(m_book->blocks.size()) - 1);
        Q_EMIT moved();
        Q_EMIT pathChanged();
    } else {
        load(stop.path, Turned, {}, stop.place);
    }
}

bool Reader::jump(const QString &part)
{
    const int at = !m_book ? -1 : part.isEmpty() || part == "top"_L1 ? 0 : m_book->anchor(part);
    if (at < 0)
        return false;
    m_back.append({m_path, place});
    m_forward.clear();
    place = {m_book->blockAt(at), 0};
    Q_EMIT pathChanged();
    Q_EMIT moved();
    return true;
}

void Reader::toHead(int head)
{
    if (!m_book || head < 0 || head >= m_outline.count())
        return;
    m_back.append({m_path, place});
    m_forward.clear();
    place = {m_book->heads[head].block, 0};
    Q_EMIT pathChanged();
    Q_EMIT moved();
}

void Reader::seen(int block)
{
    const auto &heads = m_book->heads;
    const auto after = std::ranges::upper_bound(heads, block, {}, &Book::Head::block);
    const int section = int(after - heads.begin()) - 1;
    if (section == m_section)
        return;
    m_section = section;
    Q_EMIT sectionChanged();
}

void Reader::remember(const QString &path)
{
    if (!remembers())
        return;
    readRecent();
    m_recent.removeAll(path);
    m_recent.prepend(path);
    m_recent = m_recent.first(qMin<qsizetype>(15, m_recent.size()));
    m_times.insert(path, QDateTime::currentSecsSinceEpoch());
    keepRecent();
}

// Before each change: another window may have added to them, or forgotten them.
void Reader::readRecent()
{
    const QSettings settings;
    m_recent = settings.value("recent"_L1).toStringList();
    const QStringList times = settings.value("recentTimes"_L1).toStringList();
    for (int i = 0; i < m_recent.size(); ++i)
        m_times.insert(m_recent[i], times.value(i).toLongLong());
}

void Reader::keepRecent()
{
    QStringList times;
    for (const QString &path : std::as_const(m_recent))
        times << QString::number(m_times.value(path));
    QSettings settings;
    settings.setValue("recent"_L1, m_recent);
    settings.setValue("recentTimes"_L1, times);
    Q_EMIT recentChanged();
}

void Reader::forgetRecent()
{
    m_recent.clear();
    m_times.clear();
    QSettings settings;
    settings.remove("recent"_L1);
    settings.remove("recentTimes"_L1);
    Q_EMIT recentChanged();
}

bool Reader::remembers() const
{
    return QSettings().value("remember"_L1, true).toBool();
}

void Reader::setRemembers(bool on)
{
    QSettings().setValue("remember"_L1, on);
    on ? Q_EMIT recentChanged() : forgetRecent();
}

QUrl Reader::folder() const
{
    const QString path = m_path.isEmpty() ? m_recent.value(0) : m_path;
    if (!path.isEmpty() && QFileInfo(QFileInfo(path).path()).isDir())
        return QUrl::fromLocalFile(QFileInfo(path).path());
    return QUrl::fromLocalFile(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
}

// ---- links

QString Reader::address(int link) const
{
    if (!m_book || link < 0 || size_t(link) >= m_book->links.size())
        return {};
    const Book::Link &one = m_book->links[link];
    const Files::Address to = Files::address(one.to);
    return one.wiki ? one.to : to.kind == Files::Address::Web ? to.path : to.part.startsWith(u'\1') ? QString() : one.to.left(2000);
}

void Reader::follow(int link)
{
    if (!m_book || link < 0 || size_t(link) >= m_book->links.size())
        return;
    const Book::Link &one = m_book->links[link];
    if (one.wiki) {
        const QString name = one.to.section(u'#', 0, 0).trimmed(), part = one.to.section(u'#', 1).section(u'#', -1);
        if (name.isEmpty()) {
            if (!jump(part))
                Q_EMIT lost(part);
            return;
        }
        m_threads.start([this, name, part, from = m_path] {
            const QString path = Files::find(QFileInfo(from).absolutePath(), name, false);
            QMetaObject::invokeMethod(this, [this, path, part, name, from] {
                if (from != m_path)
                    return;
                if (path.isEmpty())
                    Q_EMIT lost(name);
                else if (Files::isMarkdown(path))
                    openPath(path, part);
                else
                    Q_EMIT asked(Files::isProgram(path) ? u"program"_s : u"file"_s, path, QFileInfo(path).fileName());
            }, Qt::QueuedConnection);
        });
        return;
    }
    const Files::Address to = Files::address(one.to);
    switch (to.kind) {
    case Files::Address::Here:
        if (!jump(to.part))
            Q_EMIT lost(to.part);
        break;
    case Files::Address::Web:
        Q_EMIT asked(u"web"_s, to.path, QUrl(to.path).host());
        break;
    case Files::Address::Local: {
        const QString folder = QFileInfo(m_path).absolutePath();
        QString path = QDir::cleanPath(to.path.startsWith(u'/') ? to.path : folder + u'/' + to.path);
        Files::Error error = Files::look(folder, path, false);
        if (error == Files::Missing && Files::look(folder, path + u".md"_s, false) == Files::None) {
            path += u".md"_s;
            error = Files::None;
        }
        const QString name = QFileInfo(path).fileName();
        if (error == Files::Outside) // nobody has touched it yet: it may be on another computer
            Q_EMIT asked(u"disk"_s, path, name);
        else if (error == Files::Missing || error == Files::Denied)
            Q_EMIT lost(to.path);
        else if (error == Files::NotFile)
            Q_EMIT asked(QFileInfo(path).isDir() ? u"folder"_s : u"program"_s, path, name);
        else if (Files::isMarkdown(path))
            openPath(path, to.part);
        else
            Q_EMIT asked(Files::isProgram(path) ? u"program"_s : u"file"_s, path, name);
        break;
    }
    default:
        Q_EMIT refused(one.to.left(200));
    }
}

void Reader::openOutside(const QString &address)
{
    if (!address.startsWith(u'/')) {
        const QUrl url = QUrl::fromEncoded(address.toLatin1());
        if (url.scheme() == "http"_L1 || url.scheme() == "https"_L1 || url.scheme() == "mailto"_L1)
            QDesktopServices::openUrl(url);
    } else if (QFileInfo(address).isDir()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(address));
    } else if (Files::isMarkdown(address)) {
        openPath(address);
    } else if (Files::isProgram(address)) { // looked at only now when it is on another disk, or it became one
        Q_EMIT asked(u"program"_s, address, QFileInfo(address).fileName());
    } else {
        QDesktopServices::openUrl(QUrl::fromLocalFile(address));
    }
}

void Reader::showFolder(const QString &path) const
{
    QDBusMessage message = QDBusMessage::createMethodCall(u"org.freedesktop.FileManager1"_s, u"/org/freedesktop/FileManager1"_s, u"org.freedesktop.FileManager1"_s, u"ShowItems"_s);
    message << QStringList{QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded)} << QString();
    QDBusConnection::sessionBus().send(message);
}

void Reader::copyText(const QString &text) const
{
    QGuiApplication::clipboard()->setText(text);
}

void Reader::openEditor()
{
    if (m_path.isEmpty())
        return;
    QString notepad = QStandardPaths::findExecutable(u"waldrich-notepad"_s);
    if (notepad.isEmpty())
        notepad = QStandardPaths::findExecutable(u"waldrich-notepad"_s, {QDir::homePath() + u"/.local/bin"_s});
    if (!notepad.isEmpty()) { // at the line that is read now
        QFile file(m_path);
        const int line = m_book && file.open(QFile::ReadOnly) ? Book::lineAt(file.readAll(), m_book->blocks[qMin(size_t(place.block), m_book->blocks.size() - 1)].source) : 1;
        QProcess::startDetached(notepad, {u'+' + QString::number(line), m_path});
        return;
    }
    // the default editor for text, as the one for Markdown may only show it
    auto *ask = new QProcess(this);
    connect(ask, &QProcess::finished, this, [this, ask, path = m_path] {
        const QString id = QString::fromUtf8(ask->readAllStandardOutput()).trimmed(), entry = id.isEmpty() ? QString() : QStandardPaths::locate(QStandardPaths::ApplicationsLocation, id);
        if (entry.isEmpty() || !QProcess::startDetached(u"gio"_s, {u"launch"_s, entry, path}))
            Q_EMIT unopened({}, u"editor"_s);
        ask->deleteLater();
    });
    connect(ask, &QProcess::errorOccurred, this, [this, ask] {
        Q_EMIT unopened({}, u"editor"_s);
        ask->deleteLater();
    });
    ask->start(u"xdg-mime"_s, {u"query"_s, u"default"_s, u"text/plain"_s});
}
