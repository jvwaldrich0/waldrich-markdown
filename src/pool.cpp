// SPDX-License-Identifier: GPL-3.0-or-later
#include "pool.h"

#include <algorithm>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

Pool::Pool(int most, QObject *parent)
    : QObject(parent)
    , m_most(most)
{
    m_clock.setInterval(1000);
    connect(&m_clock, &QTimer::timeout, this, &Pool::look);
}

Pool::~Pool() = default;

Pool::Job::~Job()
{
    if (fd >= 0)
        close(fd);
}

Pool::Worker::~Worker()
{
    notifier.reset();
    if (socket >= 0)
        close(socket);
    if (pid > 0) {
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
    }
}

Pool::Worker *Pool::start()
{
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, ends))
        return nullptr;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (ends[1] == Decoder::Socket) { // dup2 to itself would leave it closed on exec
        const int other = fcntl(ends[1], F_DUPFD_CLOEXEC, Decoder::Socket + 1);
        close(ends[1]);
        ends[1] = other;
    }
    posix_spawn_file_actions_adddup2(&actions, ends[1], Decoder::Socket);
    char name[] = "waldrich-markdown", flag[] = "--decoder";
    char *arguments[] = {name, flag, nullptr};
    auto worker = std::make_unique<Worker>();
    const int wrong = posix_spawn(&worker->pid, "/proc/self/exe", &actions, nullptr, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    worker->socket = ends[0];
    if (wrong) {
        worker->pid = 0;
        return nullptr;
    }
    worker->notifier = std::make_unique<QSocketNotifier>(ends[0], QSocketNotifier::Read);
    Worker *raw = worker.get();
    connect(raw->notifier.get(), &QSocketNotifier::activated, this, [this, raw] { read(raw); });
    raw->since.start();
    m_workers.push_back(std::move(worker));
    m_clock.start();
    return raw;
}

void Pool::ask(int fd, QSize box, Done done)
{
    m_queue.push_back(std::make_unique<Job>(box, fd, std::move(done)));
    dispatch();
}

void Pool::stop()
{
    m_queue.clear();
    m_workers.clear();
    m_clock.stop();
}

static bool give(int socket, QSize box, int fd)
{
    int sides[2] = {box.width(), box.height()};
    iovec part{sides, sizeof sides};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
    msghdr message{};
    message.msg_iov = &part;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(header), &fd, sizeof fd);
    return sendmsg(socket, &message, MSG_NOSIGNAL) == sizeof sides;
}

void Pool::dispatch()
{
    while (!m_queue.empty()) {
        const auto idle = std::ranges::find_if(m_workers, [](const auto &worker) { return !worker->job; });
        if (idle == m_workers.end() && int(m_workers.size()) >= m_most)
            return;
        Worker *worker = idle == m_workers.end() ? start() : idle->get();
        std::unique_ptr<Job> job = std::move(m_queue.front());
        m_queue.pop_front();
        if (!worker) {
            QTimer::singleShot(0, this, [done = job->done] { done({.wrong = Decoder::Broken}, {}); });
            continue;
        }
        worker->since.start();
        const bool sent = give(worker->socket, job->box, job->fd);
        worker->job = std::move(job);
        if (!sent)
            QTimer::singleShot(0, this, [this, worker] { lose(worker, Decoder::Broken); });
        else
            m_clock.start();
    }
}

void Pool::read(Worker *worker)
{
    Decoder::About about;
    iovec bytes{&about, sizeof about};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
    msghdr message{};
    message.msg_iov = &bytes;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    const ssize_t got = recvmsg(worker->socket, &message, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
    if (got < 0 && (errno == EAGAIN || errno == EINTR))
        return;
    int fd = -1;
    if (const cmsghdr *header = got > 0 ? CMSG_FIRSTHDR(&message) : nullptr; header && header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS)
        memcpy(&fd, CMSG_DATA(header), sizeof fd);
    if (got != sizeof about || !worker->job) {
        if (fd >= 0)
            close(fd);
        lose(worker, Decoder::Broken);
        return;
    }

    // Nothing that comes from there is believed: a hostile file may have taken over the process.
    QImage image;
    if (fd >= 0) {
        const qint64 size = lseek(fd, 0, SEEK_END);
        const bool sealed = (fcntl(fd, F_GET_SEALS) & (F_SEAL_SHRINK | F_SEAL_WRITE)) == (F_SEAL_SHRINK | F_SEAL_WRITE);
        void *memory = size > 0 && sealed ? mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
        close(fd);
        if (memory != MAP_FAILED) {
            const qint64 line = about.line, w = about.sheetWidth, h = about.sheetHeight;
            if (w > 0 && h > 0 && line >= w * 4 && line % 4 == 0 && line <= size && h <= size / line)
                image = QImage(static_cast<const uchar *>(memory), w, h, line, about.alpha ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32).copy();
            munmap(memory, size);
        }
    }
    if (image.isNull())
        about.wrong = about.wrong == Decoder::Unknown ? Decoder::Unknown : Decoder::Broken;
    const std::unique_ptr<Job> job = std::move(worker->job);
    worker->since.start();
    dispatch();
    job->done(about, image);
}

void Pool::lose(Worker *worker, Decoder::Wrong why)
{
    const auto it = std::ranges::find_if(m_workers, [&](const auto &one) { return one.get() == worker; });
    if (it == m_workers.end())
        return;
    const std::unique_ptr<Job> job = std::move(worker->job);
    // it may be on the stack, of its own notifier
    worker->notifier->setEnabled(false);
    worker->notifier.release()->deleteLater();
    m_workers.erase(it);
    dispatch();
    if (job)
        job->done({.wrong = why}, {});
}

void Pool::look()
{
    for (bool again = true; again;) {
        again = false;
        for (const auto &worker : m_workers)
            if (worker->job && worker->since.elapsed() > limit) {
                lose(worker.get(), Decoder::Slow);
                again = true;
                break;
            }
    }
    std::erase_if(m_workers, [](const auto &worker) { return !worker->job && worker->since.elapsed() > 5000; });
    if (m_workers.empty())
        m_clock.stop();
}
