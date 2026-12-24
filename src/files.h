// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

// Finds and opens what a document points at, without leaving its disk: a path in a hostile document can lead to a network
// share, to a device or to a pipe that never answers. The kernel refuses these while it follows the path.
namespace Files
{
enum Error { None, Missing, Denied, Outside, NotFile, TooBig };
struct Opened {
    int fd = -1; // for reading, or -1
    Error error = None;
};
// "anywhere" leaves the disk of the folder too. It is always a plain file.
Opened open(const QString &folder, const QString &path, bool anywhere, qint64 most);
// What is at this path, that is absolute: None is a file, NotFile a folder or something else
Error look(const QString &folder, const QString &path, bool anywhere);

// [[a name]] in the notes around the document: its path, or nothing
QString find(const QString &folder, const QString &name, bool image);
QString root(const QString &folder); // of the notes: the vault or repository that it is in, or the folder itself

struct Address {
    enum Kind { Nothing, Here, Web, Local, Data, Refused } kind = Nothing;
    QString path; // in the web it is all of it, encoded
    QString part; // after the #
};
Address address(const QString &written);
bool isMarkdown(const QString &path);
bool isProgram(const QString &path); // opening it could run something
}
