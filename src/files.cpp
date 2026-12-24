// SPDX-License-Identifier: GPL-3.0-or-later
#include "files.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QUrl>
#include <cerrno>
#include <fcntl.h>
#include <ftw.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace Files
{
static Error errorOf(int number)
{
    return number == EACCES || number == EPERM ? Denied : number == EXDEV ? Outside : Missing;
}

static int reach(const QString &folder, const QString &path, bool anywhere, int flags) // -1 and errno
{
    if (path.contains(QChar::Null)) {
        errno = ENOENT;
        return -1;
    }
    const QString real = QFileInfo(folder).canonicalFilePath(), whole = QDir::cleanPath(path.startsWith(u'/') ? path : real + u'/' + path);
    if (anywhere)
        return ::open(QFile::encodeName(whole).constData(), flags | O_CLOEXEC);
    const int from = ::open(QFile::encodeName(real).constData(), O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (from < 0)
        return -1;
    // from the folder, as "/" may be another disk
    const QByteArray relative = QFile::encodeName(QDir(real).relativeFilePath(whole));
    open_how how{};
    how.flags = quint64(flags | O_CLOEXEC);
    how.resolve = RESOLVE_NO_XDEV | RESOLVE_NO_MAGICLINKS;
    const int fd = int(syscall(SYS_openat2, from, relative.isEmpty() ? "." : relative.constData(), &how, sizeof how));
    const int error = errno;
    close(from);
    errno = error;
    return fd;
}

Opened open(const QString &folder, const QString &path, bool anywhere, qint64 most)
{
    const int fd = reach(folder, path, anywhere, O_RDONLY | O_NONBLOCK | O_NOCTTY); // a pipe doesn't wait for its other end
    if (fd < 0)
        return {-1, errorOf(errno)};
    struct stat about;
    const Error error = fstat(fd, &about) || !S_ISREG(about.st_mode) ? NotFile : about.st_size > most ? TooBig : None;
    if (error == None)
        return {fd, None};
    close(fd);
    return {-1, error};
}

Error look(const QString &folder, const QString &path, bool anywhere)
{
    const int fd = reach(folder, path, anywhere, O_PATH);
    if (fd < 0)
        return errorOf(errno);
    struct stat about;
    const bool file = !fstat(fd, &about) && S_ISREG(about.st_mode);
    close(fd);
    return file ? None : NotFile;
}

QString root(const QString &folder)
{
    QDir dir(folder);
    for (const QString &sign : {u".obsidian"_s, u".git"_s}) {
        for (dir.setPath(folder); !dir.isRoot(); dir.setPath(QFileInfo(dir.path()).path()))
            if (QFileInfo::exists(dir.filePath(sign)) && dir.path() != QDir::homePath())
                return dir.path();
    }
    return folder;
}

namespace
{
struct Hunt {
    QByteArray name, end; // in small letters; the end of the path, for [[folder/name]]
    QByteArray best;
    int seen = 0;
    QElapsedTimer timer;
};
thread_local Hunt *s_hunt = nullptr;

int visit(const char *path, const struct stat *, int type, FTW *at)
{
    Hunt &hunt = *s_hunt;
    if (++hunt.seen > 200'000 || hunt.timer.elapsed() > 4000)
        return FTW_STOP;
    const char *name = path + at->base;
    if (at->level && name[0] == '.')
        return type == FTW_D ? FTW_SKIP_SUBTREE : FTW_CONTINUE;
    if (type != FTW_F || (!hunt.best.isEmpty() && qstrlen(path) >= size_t(hunt.best.size())))
        return FTW_CONTINUE;
    if (qstricmp(name, hunt.name.constData()) && QFile::decodeName(name).toLower().toUtf8() != hunt.name)
        return FTW_CONTINUE;
    if (hunt.end.isEmpty() || QFile::decodeName(path).toLower().toUtf8().endsWith(hunt.end))
        hunt.best = path;
    return FTW_CONTINUE;
}
}

QString find(const QString &folder, const QString &given, bool image)
{
    QString name = QDir::cleanPath(given.trimmed());
    if (name.isEmpty() || name.contains(QChar::Null) || name.startsWith(".."_L1))
        return {};
    while (name.startsWith(u'/'))
        name.remove(0, 1);
    const QString top = root(folder);
    QStringList names{name};
    if (!image && !isMarkdown(name))
        names.prepend(name + u".md"_s);
    for (const QString &one : std::as_const(names))
        for (const QString &place : {folder, top})
            if (look(folder, place + u'/' + one, false) == None)
                return QDir::cleanPath(place + u'/' + one);
    for (const QString &one : std::as_const(names)) { // links and other disks aren't followed
        Hunt hunt;
        hunt.name = one.section(u'/', -1).toLower().toUtf8();
        if (one.contains(u'/'))
            hunt.end = (u'/' + one).toLower().toUtf8();
        hunt.timer.start();
        s_hunt = &hunt;
        nftw(QFile::encodeName(top).constData(), visit, 32, FTW_PHYS | FTW_MOUNT | FTW_ACTIONRETVAL);
        s_hunt = nullptr;
        if (!hunt.best.isEmpty())
            return QFile::decodeName(hunt.best);
    }
    return {};
}

Address address(const QString &written)
{
    const QString s = written.trimmed();
    if (s.isEmpty())
        return {};
    if (s.startsWith(u'#'))
        return {Address::Here, {}, s.at(1 % s.size()) == u'\1' ? s.sliced(1) : QUrl::fromPercentEncoding(s.sliced(1).toUtf8())};
    static const QRegularExpression scheme(u"^([a-zA-Z][a-zA-Z0-9+.-]*):"_s);
    const auto match = scheme.match(s);
    const QString kind = match.captured(1).toLower();
    if (kind == "http"_L1 || kind == "https"_L1 || s.startsWith("//"_L1) || s.startsWith("\\\\"_L1)) { // "//host/" has no kind of its own
        const QUrl url(kind.isEmpty() ? u"https:"_s + QString(s).replace(u'\\', u'/') : s, QUrl::TolerantMode);
        if (!url.isValid() || url.host().isEmpty())
            return {Address::Refused, s, {}};
        return {Address::Web, QString::fromLatin1(url.toEncoded()), {}};
    }
    if (kind == "mailto"_L1) {
        const QUrl url(s);
        return {url.isValid() ? Address::Web : Address::Refused, QString::fromLatin1(url.toEncoded()), {}};
    }
    if (kind == "data"_L1)
        return {Address::Data, s, {}};
    QString path = s;
    if (kind == "file"_L1) {
        const QUrl url(s);
        if (!url.host().isEmpty() && url.host() != "localhost"_L1) // another computer
            return {Address::Refused, s, {}};
        path = s.sliced(5);
        if (path.startsWith("//"_L1))
            path = path.sliced(qMax<qsizetype>(0, path.indexOf(u'/', 2)));
        if (!path.startsWith(u'/') || path.startsWith("//"_L1))
            return {Address::Refused, s, {}};
    } else if (match.hasMatch()) {
        return {Address::Refused, s, {}};
    }
    const qsizetype hash = path.indexOf(u'#'), query = path.first(hash < 0 ? path.size() : hash).indexOf(u'?');
    const QString part = hash < 0 ? QString() : QUrl::fromPercentEncoding(path.sliced(hash + 1).toUtf8());
    path = QUrl::fromPercentEncoding(path.first(query >= 0 ? query : hash < 0 ? path.size() : hash).toUtf8());
    if (path.isEmpty())
        return {hash < 0 ? Address::Nothing : Address::Here, {}, part};
    if (path.startsWith("//"_L1)) // it was hidden by its encoding
        return {Address::Refused, s, {}};
    return {Address::Local, path, part};
}

bool isMarkdown(const QString &path)
{
    static const QStringList Kinds{u"md"_s, u"markdown"_s, u"mdown"_s, u"mkd"_s, u"mkdn"_s, u"mdwn"_s, u"mdx"_s};
    return path.section(u'/', -1).contains(u'.') && Kinds.contains(path.section(u'.', -1).toLower());
}

bool isProgram(const QString &path)
{
    const QFileInfo file(QFileInfo(path).canonicalFilePath());
    if (!file.isFile() || file.isExecutable())
        return true;
    const QMimeDatabase base;
    for (const auto mode : {QMimeDatabase::MatchExtension, QMimeDatabase::MatchContent}) {
        const QMimeType type = base.mimeTypeForFile(file, mode);
        for (const char *kind : {"application/x-desktop", "application/x-executable", "application/x-sharedlib", "application/x-shellscript", "application/x-ms-dos-executable", "application/x-msdownload", "application/vnd.microsoft.portable-executable", "application/x-msi", "application/x-bat", "application/x-ms-shortcut", "application/x-mswinurl", "application/x-java-archive", "application/java-archive", "application/x-java-jnlp-file", "application/vnd.appimage", "application/x-iso9660-appimage", "application/vnd.flatpak", "application/vnd.flatpak.ref", "application/vnd.flatpak.repo", "application/x-rpm", "application/vnd.debian.binary-package", "application/x-perl", "text/x-python", "application/x-ruby", "application/x-php"})
            if (type.inherits(QLatin1String(kind)))
                return true;
    }
    return false;
}
}
