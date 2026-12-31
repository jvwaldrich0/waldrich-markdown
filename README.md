<div align="center">

<img src="data/icon.svg" alt="" width="96">

# Waldrich Markdown

**A reader for Markdown that opens nothing behind your back, in dark and light glass, for KDE Plasma 6.**

![KDE Plasma 6](https://img.shields.io/badge/KDE_Plasma-6-1D99F3?logo=kde&logoColor=white)
![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?logo=qt&logoColor=white)
[![GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-green)](LICENSE)

<img src="docs/dark.webp" alt="A guide in dark glass, with its contents at the side, a warning, a table and a list of tasks" width="860">
<img src="docs/light.webp" alt="The same guide in light glass, at a piece of colored code and an image" width="860">

</div>

Made to sit next to [Vitro](https://github.com/jvwaldrich0/vitro) and [Waldrich Notepad](https://github.com/jvwaldrich0/waldrich-notepad). It works with any Plasma theme, and follows your colors and accent.

- **GitHub's Markdown**: tables, task lists, footnotes, callouts, and code in more than 300 languages, with a button to copy it.
- **Notes too**: `[[links]]` and `![[images]]` are looked for in the vault, the repository or the folder of the document. The properties at the start are a small table.
- **Contents at the side**, find, back and forward, and zoom.
- **It follows the file**: when another program saves it, you see the new version at the same place.
- **An edit button** opens it in [Waldrich Notepad](https://github.com/jvwaldrich0/waldrich-notepad), at the line you are reading, or in your editor for text.
- **Big documents**: 50 MB open in half a second, and scroll like small ones.
- **Any width**: a narrow window has everything too.

## What a document can't do

A document may come from anywhere, so none of this is up to it:

- **Run something.** There is no browser inside. HTML is taken apart into the few things that have a meaning on paper; scripts, frames and forms are shown as the text they are.
- **Call home.** Nothing is fetched from the internet until you press "Show", and that counts for the document that is open, not for the next one. Until then an image from outside is a label with its address. Images are asked for without cookies, without your language, and without saying where they were linked.
- **Open something.** A link to a web page shows its real address and asks first (you can turn that off). So does one to a file. Programs, scripts and `.desktop` files are never opened from here, only shown in their folder. `javascript:`, `data:` and other schemes are refused.
- **Reach another computer through a path.** What isn't on the disk of the document isn't touched before you say yes, so a path to a network folder doesn't connect. Addresses such as `file://host/` are refused.
- **Break it with an image.** Images are opened by a separate process that has no network, can't read your files, write or start programs, and is ended when it takes too long.

The tests check each of these, with a server that counts who comes, and with thousands of broken documents.

## How light

Measured against Okular 26.12 and Obsidian 1.15.1 (reading view), one after the other in the same virtual screen, without a graphics card, from the start of the program to the text on the screen:

| | Waldrich Markdown | Okular | Obsidian |
|---|---|---|---|
| Start, 13 KB | 0.14 s | 0.36 s | 0.64 s |
| Start, 1 MB | 0.16 s | 1.0 s | 0.8 s |
| Start, 10 MB | 0.17 s | 35 s | 1.6 s |
| Start, 52 MB | 0.53 s | | |
| Memory (PSS), 13 KB | 61 MB | **51 MB** | 371 MB |
| Memory, 1 MB | 66 MB | 108 MB | 638 MB |
| Memory, 10 MB | 101 MB | 604 MB | 1434 MB |
| Memory, 52 MB | 234 MB | | |
| Processor, doing nothing | 0% | 0% | about 0% |

The first start was slower: 0.20 s. Okular is lighter with small documents, and lays all of the pages out, as it prints them too; Obsidian is a whole notebook, not only a reader. The empty cells weren't measured. One line of 10 MB, a table with 150,000 rows and 11 MB of code each open in less than 0.2 s, and answer to the wheel in about 0.05 s or less.

A document of 10 MB scrolls at 60 frames per second or more with software rendering.

## Good to know

- **Formulas and diagrams** (LaTeX, Mermaid) are shown as their source, in color. Drawing them needs a browser or a large library.
- **Your default app stays as it is**, see [Install](#install).
- A document over 256 MB isn't opened. Images over 256 MB, or over 32 MB from the internet, aren't either.
- Animated images show their first frame.
- Code wraps instead of scrolling sideways. Tables that are wider than the window scroll with `Shift` + mouse wheel.
- An absolute symbolic link may count as another disk, and then it asks.
- The list of recent documents is in `~/.config/waldrich-markdown`. "Forget these" in that list empties it.
- **Recent documents are found in Plasma's search**, by name, and in what else follows the [protocol of Waldrich](https://github.com/jvwaldrich0/waldrich/blob/main/docs/protocol.md). The window doesn't have to be open: a process without one answers, and ends 10 seconds after the last question. It reads only the list, never the files. *Preferences → Remember recent documents* turns the list off, and with it these results.
- From a terminal: `waldrich-markdown 'notes.md#a-heading'` opens it there.

## Not here

Editing, printing, tabs, plugins, drawn formulas and diagrams, more than one document in a window, and files on the network through KIO. Okular prints, and Obsidian has the others.

## Install

You need Qt 6.9 or later, KConfig 6, KWindowSystem 6, KSyntaxHighlighting 6, MD4C 0.6, CMake and a C++20 compiler. On Arch Linux:

```sh
sudo pacman -S --needed base-devel git cmake qt6-declarative qt6-svg qt6-tools kconfig kwindowsystem syntax-highlighting md4c
git clone https://github.com/jvwaldrich0/waldrich-markdown
cd waldrich-markdown
./install.sh
```

It installs for your user only, in `~/.local`. **What opens your Markdown files stays as it is.** So that this is true even where no default was ever chosen, the app doesn't announce itself for any type: open documents from its window, by dragging, or with "Open with" and "Other application" in Dolphin. To make it the default:

```sh
xdg-mime default lu.waldrich.Markdown.desktop text/markdown
```

`./install.sh --remove` takes it out, and leaves the preferences.

## Keyboard

| Keys | |
|---|---|
| `Ctrl+O`, `Ctrl+R` | Open, recent documents |
| `Alt+Left`, `Alt+Right` | Back, forward |
| `Tab`, `Shift+Tab`, `Enter` | Next and previous link, image or code; use it |
| `F9` | Contents |
| `Ctrl+F` | Find |
| `F3` or `Ctrl+G`, `Shift+F3` or `Ctrl+Shift+G` | Next match, previous match |
| `Ctrl+E` | Edit in another program |
| `F5` | Load the file again |
| `Ctrl++`, `Ctrl+-`, `Ctrl+0`, `Ctrl` + mouse wheel | Size of the text |
| `Alt+Z` | Text as wide as the window |
| `F10`, `F11` | Menu, full screen |
| `Ctrl+,` | Preferences |
| `Ctrl+W`, `Ctrl+Q` | Close |

## Status

Early, and developed on one machine: Arch Linux, Plasma 6.7, Qt 6.12.

- Tested on X11 and on Wayland (KWin), in virtual screens, with software rendering and with OpenGL on the processor.
- The tests open hostile documents and images, change, replace and delete the file while it is open, and count connections, in three locales. They also passed with the address and undefined behaviour checks of the compiler.
- Not tried: a file dragged onto the window, a real network folder, a real touchpad, a real graphics card, a screen reader, right-to-left text beyond simple lines.

The interface is in English, Portuguese and Spanish; the languages are in `i18n/`. To run the tests: `cmake --build build --target waldrich-markdown tst_markdown tst_look tst_answers && ctest --test-dir build`. `tst_answers` is there when KRunner is.

## License

[GPL-3.0-or-later](LICENSE). See [AUTHORS](AUTHORS).
