// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QImage>
#include <QSize>

// Everything that opens an image. It runs in helper processes (see pool.h), so a file that breaks a library, never ends
// or asks for too much memory only takes one of them with it. They get the open file and nothing else: the kernel keeps
// them from the network, from starting programs, from writing, and from reading what isn't part of the system.
namespace Decoder
{
enum Wrong : int { Nothing, Broken, Unknown, Slow, Missing, Outside, Refused };
struct About { // only numbers, as the process that says them may have been taken over
    int width = 0, height = 0; // of the whole, upright
    int wrong = Nothing;
    int confined = 0;
    int sheetWidth = 0, sheetHeight = 0, line = 0, alpha = 0; // the memory that goes along
};
struct Picture {
    QImage image; // upright and in sRGB
    About about;
};
// "box" is the size to fit in
Picture load(QIODevice *file, QSize box);
bool confine(); // this process, for good
int run(int argc, char *argv[]); // the helper process
constexpr int Socket = 3; // where it listens
}
