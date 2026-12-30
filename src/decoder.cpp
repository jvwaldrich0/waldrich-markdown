// SPDX-License-Identifier: GPL-3.0-or-later
#include "decoder.h"

#include <QColorSpace>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QStandardPaths>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

using namespace Qt::StringLiterals;

namespace Decoder
{
static constexpr qint64 MostPixels = 16'000'000; // that are given back

static About wrong(const QImageReader &reader)
{
    return {.wrong = reader.error() == QImageReader::UnsupportedFormatError ? Unknown : Broken};
}

Picture load(QIODevice *file, QSize box)
{
    QImageReader reader(file);
    reader.setAutoTransform(true);
    if (!reader.canRead())
        return {{}, wrong(reader)};
    const bool vector = reader.format().startsWith("svg");
    const bool sideways = reader.transformation() & QImageIOHandler::TransformationRotate90;
    const auto upright = [&](QSize size) { return sideways ? size.transposed() : size; };
    QSize whole = upright(reader.size());
    if (whole.isValid() && !whole.isEmpty()) {
        QSize wanted = vector || whole.width() > box.width() || whole.height() > box.height() ? whole.scaled(box, Qt::KeepAspectRatio) : whole;
        if (const qint64 pixels = qint64(wanted.width()) * wanted.height(); pixels > MostPixels)
            wanted *= std::sqrt(double(MostPixels) / pixels);
        if (wanted != whole)
            reader.setScaledSize(upright(wanted.expandedTo(QSize(1, 1))));
    }
    QImage image = reader.read();
    if (image.isNull())
        return {{}, wrong(reader)};
    if (!whole.isValid() || whole.isEmpty())
        whole = image.size();
    if (image.width() > box.width() || image.height() > box.height())
        image = image.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const QImage::Format format = image.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32;
    if (image.colorSpace().isValid() && image.colorSpace() != QColorSpace(QColorSpace::SRgb))
        if (const QImage turned = image.convertedToColorSpace(QColorSpace::SRgb, format); !turned.isNull())
            image = turned;
    image.convertTo(format);
    return {image, {.width = whole.width(), .height = whole.height()}};
}

// No files of the user, and no writing at all.
static bool confineFiles()
{
    const int abi = int(syscall(SYS_landlock_create_ruleset, nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION));
    if (abi < 1)
        return false;
    landlock_ruleset_attr all{};
    all.handled_access_fs = LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR | LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_CHAR
        | LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM;
    const int rules = int(syscall(SYS_landlock_create_ruleset, &all, sizeof(all.handled_access_fs), 0));
    if (rules < 0)
        return false;
    QStringList readable{u"/usr"_s, u"/lib"_s, u"/lib64"_s, u"/etc"_s, u"/opt"_s, u"/nix/store"_s, u"/var/cache/fontconfig"_s, u"/proc/self"_s, u"/sys/devices/system/cpu"_s};
    readable += QStandardPaths::standardLocations(QStandardPaths::FontsLocation);
    readable += QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + u"/fontconfig"_s;
    readable += QFileInfo(QFile::symLinkTarget(u"/proc/self/exe"_s)).path() + u"/qt.conf"_s; // Qt gives up when it sees one that it can't read
    for (const QString &path : std::as_const(readable)) {
        landlock_path_beneath_attr rule{};
        rule.allowed_access = LANDLOCK_ACCESS_FS_READ_FILE | (QFileInfo(path).isDir() ? LANDLOCK_ACCESS_FS_READ_DIR : 0);
        rule.parent_fd = open(QFile::encodeName(path).constData(), O_PATH | O_CLOEXEC);
        if (rule.parent_fd < 0)
            continue;
        syscall(SYS_landlock_add_rule, rules, LANDLOCK_RULE_PATH_BENEATH, &rule, 0);
        close(rule.parent_fd);
    }
    const bool good = !syscall(SYS_landlock_restrict_self, rules, 0);
    close(rules);
    return good;
}

// No new sockets and no programs.
static bool confineCalls()
{
#if defined(__x86_64__)
    constexpr unsigned Arch = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
    constexpr unsigned Arch = AUDIT_ARCH_AARCH64;
#elif defined(__riscv) && __riscv_xlen == 64
    constexpr unsigned Arch = AUDIT_ARCH_RISCV64;
#else
    return false;
    constexpr unsigned Arch = 0;
#endif
    static constexpr unsigned Refused[] = {SYS_socket, SYS_connect, SYS_bind, SYS_execve, SYS_execveat, SYS_ptrace, SYS_process_vm_readv, SYS_process_vm_writev, SYS_io_uring_setup, SYS_kill, SYS_tkill};
    std::vector<sock_filter> code{
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, Arch, 1, 0), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)), BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM), // x32
    };
    for (const unsigned call : Refused) {
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, call, 0, 1));
        code.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM));
    }
    code.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    const sock_fprog program{static_cast<unsigned short>(code.size()), code.data()};
    return !prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program);
}

bool confine()
{
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
        return false;
    const bool files = confineFiles();
    return confineCalls() && files;
}

// Puts the image in memory that both processes see.
static int share(const QImage &image, About &about)
{
    const qint64 size = image.sizeInBytes();
    const int fd = memfd_create("waldrich-markdown", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0)
        return -1;
    void *memory = ftruncate(fd, size) ? MAP_FAILED : mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (memory == MAP_FAILED) {
        close(fd);
        return -1;
    }
    memcpy(memory, image.constBits(), size);
    munmap(memory, size);
    fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
    about.sheetWidth = image.width();
    about.sheetHeight = image.height();
    about.line = int(image.bytesPerLine());
    about.alpha = image.format() != QImage::Format_RGB32;
    return fd;
}

int run(int argc, char *argv[])
{
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    // a broken file isn't a crash to report, and none may eat all of the memory
    prctl(PR_SET_DUMPABLE, 0); // the limit of 1 can't be set where the session allows 0, and 0 still reports
    const rlimit none{1, 1};
    setrlimit(RLIMIT_CORE, &none);
    const qint64 memory = qint64(sysconf(_SC_PHYS_PAGES)) * sysconf(_SC_PAGESIZE);
    const rlimit most{rlim_t(qMin<qint64>(memory / 2, 4ll << 30)), rlim_t(qMin<qint64>(memory / 2, 4ll << 30))};
#ifndef __SANITIZE_ADDRESS__ // that takes terabytes of addresses
    setrlimit(RLIMIT_AS, &most);
#endif
    // what the libraries say about a broken file helps nobody
    if (const int nowhere = open("/dev/null", O_WRONLY | O_CLOEXEC); nowhere >= 0)
        dup2(nowhere, STDERR_FILENO);
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qunsetenv("DBUS_SESSION_BUS_ADDRESS");
    // before there is a second thread; an old kernel can't, then it is still another process with an open file and limits
    const bool confined = confine();
    QGuiApplication app(argc, argv);
    QImageReader::setAllocationLimit(1024);

    for (;;) {
        int box[2] = {};
        iovec asked{box, sizeof box};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
        msghdr message{};
        message.msg_iov = &asked;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = sizeof control;
        if (recvmsg(Socket, &message, MSG_CMSG_CLOEXEC) != sizeof box)
            return 0; // the window is gone
        int given = -1;
        if (const cmsghdr *header = CMSG_FIRSTHDR(&message); header && header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS)
            memcpy(&given, CMSG_DATA(header), sizeof given);
        About about{.wrong = Broken};
        int fd = -1;
        QFile file;
        if (given >= 0 && file.open(given, QFile::ReadOnly, QFile::AutoCloseHandle)) {
            try {
                const Picture picture = load(&file, QSize(box[0], box[1]));
                about = picture.about;
                if (!picture.image.isNull())
                    fd = share(picture.image, about);
            } catch (const std::exception &) {
                about = {.wrong = Broken};
            }
        }
        file.close();
        about.confined = confined;
        iovec bytes{&about, sizeof about};
        message = {};
        message.msg_iov = &bytes;
        message.msg_iovlen = 1;
        if (fd >= 0) {
            message.msg_control = control;
            message.msg_controllen = sizeof control;
            cmsghdr *header = CMSG_FIRSTHDR(&message);
            header->cmsg_level = SOL_SOCKET;
            header->cmsg_type = SCM_RIGHTS;
            header->cmsg_len = CMSG_LEN(sizeof(int));
            memcpy(CMSG_DATA(header), &fd, sizeof fd);
        }
        if (sendmsg(Socket, &message, MSG_NOSIGNAL) < 0)
            return 1;
        if (fd >= 0)
            close(fd);
    }
}
}
