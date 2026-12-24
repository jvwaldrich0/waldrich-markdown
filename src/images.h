// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "book.h"
#include "pool.h"

#include <QHash>
#include <QThreadPool>

class QNetworkAccessManager;

// The images of a document. Each is read when it comes into sight. One that isn't on the disk of the document, or that is
// in the internet, waits until the person allows it, and that is asked again for every document.
class Images : public QObject
{
    Q_OBJECT

public:
    enum State { Idle, Loading, Shown, Blocked, Failed };
    struct One {
        QString address; // for people to read
        State state = Idle;
        Decoder::Wrong wrong = Decoder::Nothing;
        QSize whole; // empty until it is known
        QImage image;
        QSize asked;
        quint64 used = 0;
        bool web = false;
    };

    explicit Images(QObject *parent = nullptr);
    ~Images() override;

    void setBook(std::shared_ptr<const Book> book, const QString &path);
    // The image number i of the book, to be shown in this many pixels. It starts to load.
    const One &want(int i, QSize box);
    const One &at(int i) const { return *m_of[i]; }
    bool allowed() const { return m_allowed; }
    void allow(); // for this document
    int blocked() const { return m_blocked; }
    Pool *pool() { return &m_pool; }

Q_SIGNALS:
    void changed();
    void blockedChanged();

private:
    void load(const std::shared_ptr<One> &one, const Book::Image &from, QSize box);
    void fetch(const std::shared_ptr<One> &one, const QString &address, QSize box);
    void decode(const std::shared_ptr<One> &one, int fd, QSize box);
    void fail(const std::shared_ptr<One> &one, State state, Decoder::Wrong wrong);
    void trim();

    std::shared_ptr<const Book> m_book;
    QString m_path, m_folder;
    std::vector<std::shared_ptr<One>> m_of; // for each image of the book
    QHash<QString, std::shared_ptr<One>> m_all; // by address
    bool m_allowed = false;
    int m_blocked = 0;
    quint64 m_clock = 0, m_turn = 0;
    Pool m_pool{3};
    QThreadPool m_threads;
    QNetworkAccessManager *m_net = nullptr; // made when something is allowed, not before
};
