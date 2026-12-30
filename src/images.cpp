// SPDX-License-Identifier: GPL-3.0-or-later
#include "images.h"
#include "files.h"

#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <sys/mman.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

static constexpr qint64 MostKept = 160 << 20, MostFile = 256 << 20, MostFetched = 32 << 20;

Images::Images(QObject *parent)
    : QObject(parent)
{
    m_threads.setMaxThreadCount(2);
}

Images::~Images()
{
    m_threads.clear();
    m_threads.waitForDone(200);
}

static QString keyOf(const Book::Image &image)
{
    return (image.wiki ? u"[["_s : QString()) + image.from;
}

void Images::setBook(std::shared_ptr<const Book> book, const QString &path)
{
    const QString folder = QFileInfo(path).absolutePath();
    const bool other = path.isEmpty() || !m_book || folder != m_folder || path != m_path;
    m_path = path;
    if (other) {
        ++m_turn;
        m_all.clear();
        m_allowed = false;
        delete std::exchange(m_net, nullptr); // what it still loads is given up
        m_pool.stop();
    }
    m_book = std::move(book);
    m_folder = folder;
    m_of.clear();
    m_of.reserve(m_book ? m_book->images.size() : 0);
    QHash<QString, std::shared_ptr<One>> all;
    int blocked = 0;
    for (size_t i = 0; m_book && i < m_book->images.size(); ++i) {
        const Book::Image &image = m_book->images[i];
        const QString key = keyOf(image);
        std::shared_ptr<One> &one = all[key];
        if (!one) {
            one = m_all.value(key);
            if (one && one->state == Failed) // the file may be there by now
                one.reset();
            if (!one) {
                one = std::make_shared<One>();
                const Files::Address address = image.wiki ? Files::Address{Files::Address::Local, image.from, {}} : Files::address(image.from);
                one->address = address.kind == Files::Address::Data ? u"data:"_s : address.kind == Files::Address::Web || address.kind == Files::Address::Local ? address.path : image.from.left(300);
                one->web = address.kind == Files::Address::Web;
                if (one->web && address.path.startsWith("mailto:"_L1))
                    fail(one, Failed, Decoder::Refused);
                else if (one->web && !m_allowed)
                    one->state = Blocked;
                else if (address.kind == Files::Address::Refused || address.kind == Files::Address::Nothing || address.kind == Files::Address::Here)
                    fail(one, Failed, Decoder::Refused);
            }
            blocked += one->state == Blocked;
        }
        m_of.push_back(one);
    }
    m_all = std::move(all);
    if (blocked != m_blocked) {
        m_blocked = blocked;
        Q_EMIT blockedChanged();
    }
}

void Images::fail(const std::shared_ptr<One> &one, State state, Decoder::Wrong wrong)
{
    one->state = state;
    one->wrong = wrong;
}

const Images::One &Images::want(int i, QSize box)
{
    const std::shared_ptr<One> one = m_of[i];
    one->used = ++m_clock;
    box = box.expandedTo(QSize(1, 1)).boundedTo(QSize(16384, 16384));
    const bool small = one->state == Shown && box.width() > one->asked.width() * 1.2 && one->image.width() < one->whole.width();
    if (one->state == Idle || small)
        load(one, m_book->images[i], box);
    return *one;
}

void Images::load(const std::shared_ptr<One> &one, const Book::Image &from, QSize box)
{
    one->state = one->image.isNull() ? Loading : Shown; // the smaller one stays until then
    one->asked = box;
    const Files::Address address = from.wiki ? Files::Address{Files::Address::Local, from.from.section(u'#', 0, 0), {}} : Files::address(from.from);
    if (address.kind == Files::Address::Web) {
        fetch(one, address.path, box);
        return;
    }
    m_threads.start([this, one, address, box, wiki = from.wiki, folder = m_folder, anywhere = m_allowed, turn = m_turn] {
        Files::Opened file;
        if (address.kind == Files::Address::Data) {
            const qsizetype comma = address.path.indexOf(u',');
            const QString about = address.path.first(qMax<qsizetype>(0, comma));
            const QByteArray given = address.path.sliced(comma + 1).toLatin1(), bytes = about.endsWith(";base64"_L1, Qt::CaseInsensitive) ? QByteArray::fromBase64(QByteArray::fromPercentEncoding(given)) : QByteArray::fromPercentEncoding(given);
            file.fd = memfd_create("waldrich-markdown", MFD_CLOEXEC);
            if (file.fd >= 0 && ::write(file.fd, bytes.constData(), bytes.size()) == bytes.size())
                lseek(file.fd, 0, SEEK_SET);
        } else {
            const QString path = wiki ? Files::find(folder, address.path, true) : address.path;
            file = path.isEmpty() ? Files::Opened{-1, Files::Missing} : Files::open(folder, path, anywhere, MostFile);
        }
        QMetaObject::invokeMethod(this, [this, one, file, box, turn] {
            if (turn != m_turn) {
                if (file.fd >= 0)
                    close(file.fd);
                return;
            }
            if (file.fd >= 0) {
                decode(one, file.fd, box);
                return;
            }
            const bool outside = file.error == Files::Outside;
            fail(one, outside ? Blocked : Failed, outside ? Decoder::Outside : file.error == Files::Missing ? Decoder::Missing : file.error == Files::Denied ? Decoder::Refused : Decoder::Unknown);
            if (outside) {
                ++m_blocked;
                Q_EMIT blockedChanged();
            }
            Q_EMIT changed();
        }, Qt::QueuedConnection);
    });
}

void Images::decode(const std::shared_ptr<One> &one, int fd, QSize box)
{
    m_pool.ask(fd, box, [this, one](const Decoder::About &about, const QImage &image) {
        if (image.isNull()) {
            fail(one, Failed, Decoder::Wrong(about.wrong));
        } else {
            one->image = image;
            one->whole = QSize(about.width, about.height).boundedTo(QSize(1 << 20, 1 << 20)).expandedTo(QSize(1, 1));
            one->state = Shown;
            trim();
        }
        Q_EMIT changed();
    });
}

void Images::fetch(const std::shared_ptr<One> &one, const QString &address, QSize box)
{
    if (!m_allowed) {
        fail(one, Blocked, Decoder::Nothing);
        return;
    }
    if (!m_net) {
        m_net = new QNetworkAccessManager(this);
        m_net->setTransferTimeout(20000);
    }
    QNetworkRequest request(QUrl::fromEncoded(address.toLatin1()));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setMaximumRedirectsAllowed(5);
    request.setHeader(QNetworkRequest::UserAgentHeader, u"Mozilla/5.0"_s); // nothing about who asks
    request.setRawHeader("Accept-Language", "*");
    QNetworkReply *reply = m_net->get(request);
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 got, qint64 total) {
        if (qMax(got, total) > MostFetched)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, one, box] {
        reply->deleteLater();
        const QByteArray bytes = reply->error() ? QByteArray() : reply->readAll();
        const int fd = bytes.isEmpty() ? -1 : memfd_create("waldrich-markdown", MFD_CLOEXEC);
        if (fd >= 0 && ::write(fd, bytes.constData(), bytes.size()) == bytes.size()) {
            lseek(fd, 0, SEEK_SET);
            decode(one, fd, box);
            return;
        }
        if (fd >= 0)
            close(fd);
        fail(one, Failed, reply->error() ? Decoder::Missing : Decoder::Broken);
        Q_EMIT changed();
    });
}

void Images::allow()
{
    if (m_allowed)
        return;
    m_allowed = true;
    for (const auto &one : std::as_const(m_all))
        if (one->state == Blocked)
            one->state = Idle;
    m_blocked = 0;
    Q_EMIT blockedChanged();
    Q_EMIT changed();
}

void Images::trim()
{
    qint64 kept = 0;
    std::vector<One *> all;
    for (const auto &one : std::as_const(m_all))
        if (!one->image.isNull()) {
            kept += one->image.sizeInBytes();
            all.push_back(one.get());
        }
    std::ranges::sort(all, {}, &One::used);
    for (One *one : all) {
        if (kept <= MostKept || one->used + 64 > m_clock) // these may be on the screen
            break;
        kept -= one->image.sizeInBytes();
        one->image = {};
        one->state = Idle; // its size is still known, so nothing moves when it comes back
    }
}
