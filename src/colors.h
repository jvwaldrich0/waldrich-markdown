// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QTextLayout>
#include <QThreadPool>
#include <atomic>
#include <memory>

// The colors of code, by KSyntaxHighlighting, made in a thread of their own: reading the languages and a long block take
// longer than a frame.
class Colors : public QObject
{
    Q_OBJECT

public:
    using Ranges = QList<QTextLayout::FormatRange>; // sorted
    explicit Colors(QObject *parent = nullptr);
    ~Colors() override;
    void forget(); // what was asked isn't needed any more
    void ask(int code, const QString &text, const QString &language, bool dark);

    static constexpr int Most = 2'000'000; // letters; more stay in one color

Q_SIGNALS:
    void done(int code, const Colors::Ranges &ranges);

private:
    class Painter;
    QThreadPool m_thread;
    std::shared_ptr<Painter> m_painter; // made here, used only by that thread
    std::atomic_int m_turn = 0;
};
