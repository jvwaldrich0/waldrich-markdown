// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "book.h"
#include "images.h"

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QQmlEngine>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

// The headings, for the panel.
class Outline : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("")
    Q_PROPERTY(int count READ count NOTIFY changed)

public:
    using QAbstractListModel::QAbstractListModel;
    void setBook(std::shared_ptr<const Book> book);
    int count() const { return m_book ? int(m_book->heads.size()) : 0; }
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : count(); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override { return {{Qt::DisplayRole, "name"}, {Qt::UserRole, "level"}}; }

Q_SIGNALS:
    void changed();

private:
    std::shared_ptr<const Book> m_book;
};

// The open document: where it comes from, where one was before, and what happens with its links.
class Reader : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("one for the window")
    Q_PROPERTY(QString path READ path NOTIFY pathChanged)
    Q_PROPERTY(QString title READ title NOTIFY pathChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool gone MEMBER m_gone NOTIFY goneChanged) // the file isn't there any more
    Q_PROPERTY(bool canBack READ canBack NOTIFY pathChanged)
    Q_PROPERTY(bool canForward READ canForward NOTIFY pathChanged)
    Q_PROPERTY(QStringList recent MEMBER m_recent NOTIFY recentChanged)
    Q_PROPERTY(bool remembers READ remembers WRITE setRemembers NOTIFY recentChanged) // the recent ones, which the search of the desktop finds too
    Q_PROPERTY(int blocked READ blocked NOTIFY blockedChanged) // images that wait for permission
    Q_PROPERTY(Outline *outline READ outline CONSTANT)
    Q_PROPERTY(int section MEMBER m_section NOTIFY sectionChanged) // the heading that is read now

public:
    struct Place { // of the reading
        int block = 0;
        qreal y = 0; // from the top of the block
    };

    explicit Reader(QObject *parent = nullptr);
    ~Reader() override;

    const std::shared_ptr<const Book> &book() const { return m_book; }
    Images *images() { return &m_images; }
    QString path() const { return m_path; }
    QString title() const;
    bool busy() const { return m_loading; }
    bool canBack() const { return !m_back.isEmpty(); }
    bool canForward() const { return !m_forward.isEmpty(); }
    int blocked() const { return m_images.blocked(); }
    Outline *outline() { return &m_outline; }
    void seen(int block); // the first one in sight
    bool finish(int ms); // before the end of the program: false if something still works

    void openPath(const QString &path, const QString &part = {});
    Q_INVOKABLE void open(const QUrl &url);
    Q_INVOKABLE void back() { turn(m_back, m_forward); }
    Q_INVOKABLE void forward() { turn(m_forward, m_back); }
    Q_INVOKABLE void reload() { load(m_path, Again); }
    Q_INVOKABLE void allowImages() { m_images.allow(); }
    Q_INVOKABLE void forgetRecent();
    bool remembers() const;
    void setRemembers(bool on);
    Q_INVOKABLE QUrl folder() const;
    Q_INVOKABLE QString address(int link) const; // for people to read
    Q_INVOKABLE void follow(int link);
    Q_INVOKABLE void openOutside(const QString &address); // after the person said yes
    Q_INVOKABLE void showFolder(const QString &path) const;
    Q_INVOKABLE void copyText(const QString &text) const;
    Q_INVOKABLE void openEditor();
    Q_INVOKABLE void toHead(int head);
    Q_INVOKABLE void check(); // did the file change?

    Place place; // the page writes it

Q_SIGNALS:
    void pathChanged();
    void busyChanged();
    void goneChanged();
    void recentChanged();
    void blockedChanged();
    void sectionChanged();
    void bookChanged(bool again); // the same document, in a newer version
    void moved(); // to another place in it
    void unopened(const QString &name, const QString &why); // missing, denied, notfile, big, memory
    // something outside: "web", "file", "program", "folder" or "disk", and what it is
    void asked(const QString &kind, const QString &address, const QString &name);
    void refused(const QString &address);
    void lost(const QString &name); // a link to nothing

private:
    enum Why { New, Again, Turned };
    struct Stop {
        QString path;
        Place place;
    };
    struct Sign { // of the file, to see that it changed
        qint64 time = 0, size = -1;
        quint64 node = 0;
        bool operator==(const Sign &) const = default;
    };
    static Sign signOf(const QString &path);
    void load(const QString &path, Why why, const QString &part = {}) { load(path, why, part, Place()); }
    void load(const QString &path, Why why, const QString &part, Place place);
    void turn(QList<Stop> &from, QList<Stop> &to);
    bool jump(const QString &part);
    void remember(const QString &path);
    void readRecent();
    void keepRecent();
    void watch();

    std::shared_ptr<const Book> m_book;
    Images m_images;
    Outline m_outline;
    QString m_path;
    QList<Stop> m_back, m_forward;
    QStringList m_recent;
    QHash<QString, qint64> m_times; // of the recent ones
    Sign m_sign;
    size_t m_hash = 0;
    std::shared_ptr<std::atomic_bool> m_stop;
    bool m_loading = false, m_gone = false;
    int m_section = -1;
    QFileSystemWatcher m_watcher;
    QTimer m_check;
    QThreadPool m_threads;
};
