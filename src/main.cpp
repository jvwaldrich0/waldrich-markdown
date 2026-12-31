// SPDX-License-Identifier: GPL-3.0-or-later
#include "access.h"
#include "decoder.h"
#include "reader.h"
#include "recent.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QIcon>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QSettings>
#include <QTranslator>
#include <unistd.h>

using namespace Qt::StringLiterals;

// waldrich-markdown --service: answers the search of the desktop, without a window. The bus starts it.
static int serve(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName(u"waldrich-markdown"_s);
    app.setApplicationName(u"waldrich-markdown"_s);
    RecentFiles files;
    return Answers(&files, QStringLiteral(APP_ID)).serve(QStringLiteral(APP_ID ".Search"));
}

int main(int argc, char *argv[])
{
    if (argc == 2 && !qstrcmp(argv[1], "--decoder"))
        return Decoder::run(argc, argv);
    if (argc == 2 && !qstrcmp(argv[1], "--service"))
        return serve(argc, argv);

    QApplication app(argc, argv); // the file dialog of KDE is only for programs with widgets
    app.setOrganizationName(u"waldrich-markdown"_s);
    app.setApplicationName(u"waldrich-markdown"_s);
    app.setApplicationVersion(QStringLiteral(APP_VERSION));
    app.setDesktopFileName(QStringLiteral(APP_ID));
    app.setApplicationDisplayName(u"Markdown"_s);
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral(APP_ID), QIcon(u":/icon.svg"_s)));

    QTranslator translator;
    if (translator.load(QLocale(), u"waldrich-markdown"_s, u"_"_s, u":/i18n"_s))
        app.installTranslator(&translator);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(u"file"_s, QCoreApplication::translate("main", "The document to open. #a-heading after its name goes to that heading."), u"[file]"_s);
    parser.process(app);

    Reader reader;
    if (const QString given = parser.positionalArguments().value(0); !given.isEmpty()) { // it is read while the window is made
        const QUrl url = given.startsWith("file:"_L1) ? QUrl(given) : QUrl();
        const QString path = QDir::current().absoluteFilePath(url.isLocalFile() ? url.toLocalFile() : given);
        const qsizetype hash = url.isLocalFile() || QFileInfo::exists(path) ? -1 : path.lastIndexOf(u'#');
        reader.openPath(hash < 0 ? path : path.first(hash), hash < 0 ? url.fragment(QUrl::FullyDecoded) : path.sliced(hash + 1));
    }
    QObject::connect(&app, &QGuiApplication::applicationStateChanged, &reader, [&reader](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive)
            reader.check();
    });

    installAccess();
    int result;
    {
        QQmlApplicationEngine engine;
        QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
        engine.setInitialProperties({{u"reader"_s, QVariant::fromValue(&reader)}});
        engine.loadFromModule("WaldrichMarkdown", "Main");
        result = engine.rootObjects().isEmpty() ? 1 : app.exec();
    }
    if (!reader.finish(300)) { // a document that takes long to read doesn't hold the end
        QSettings().sync();
        reader.images()->pool()->stop();
        _exit(result);
    }
    return result;
}
