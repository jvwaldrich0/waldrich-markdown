// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "decoder.h"

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QSocketNotifier>
#include <QTimer>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

// The helper processes that open images, and what waits for them. Lives in the thread of the window.
class Pool : public QObject
{
    Q_OBJECT

public:
    using Done = std::function<void(const Decoder::About &about, const QImage &image)>;

    explicit Pool(int most, QObject *parent = nullptr);
    ~Pool() override;
    void ask(int fd, QSize box, Done done); // takes the open file
    void stop(); // forget everything and end the processes

    int limit = 20000; // ms for one job, before its process is ended
    int running() const { return int(m_workers.size()); }

private:
    struct Job {
        Job(QSize box, int fd, Done done)
            : box(box)
            , fd(fd)
            , done(std::move(done))
        {
        }
        ~Job();
        QSize box;
        int fd;
        Done done;
    };
    struct Worker {
        ~Worker();
        int pid = 0, socket = -1;
        std::unique_ptr<QSocketNotifier> notifier;
        std::unique_ptr<Job> job;
        QElapsedTimer since;
    };
    Worker *start();
    void dispatch();
    void read(Worker *worker);
    void lose(Worker *worker, Decoder::Wrong why);
    void look(); // for what takes too long, and for who has nothing to do

    const int m_most;
    std::deque<std::unique_ptr<Job>> m_queue;
    std::vector<std::unique_ptr<Worker>> m_workers;
    QTimer m_clock;
};
