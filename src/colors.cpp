// SPDX-License-Identifier: GPL-3.0-or-later
#include "colors.h"

#include <KSyntaxHighlighting/AbstractHighlighter>
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/State>
#include <KSyntaxHighlighting/Theme>

using namespace KSyntaxHighlighting;
using namespace Qt::StringLiterals;

class Colors::Painter : public AbstractHighlighter
{
public:
    Ranges paint(const QString &text, const QString &language, bool dark, const std::function<bool()> &wanted)
    {
        Definition definition = m_repository.definitionForName(language);
        if (!definition.isValid()) // "py", "rs"
            definition = m_repository.definitionForFileName(u"x."_s + language);
        m_ranges.clear();
        if (!definition.isValid() || definition.formats().isEmpty())
            return {};
        setDefinition(definition);
        setTheme(m_repository.defaultTheme(dark ? Repository::DarkTheme : Repository::LightTheme));
        State state;
        for (qsizetype at = 0; at < text.size() && wanted();) {
            qsizetype end = text.indexOf(u'\n', at);
            end = end < 0 ? text.size() : end;
            m_at = int(at);
            if (end - at <= 8000)
                state = highlightLine(QStringView(text).sliced(at, end - at), state);
            at = end + 1;
        }
        return std::exchange(m_ranges, {});
    }

private:
    void applyFormat(int offset, int length, const Format &format) override
    {
        if (!length || format.isDefaultTextStyle(theme()))
            return;
        QTextCharFormat f;
        if (format.hasTextColor(theme()))
            f.setForeground(format.textColor(theme()));
        if (format.isBold(theme()))
            f.setFontWeight(QFont::Bold);
        if (format.isItalic(theme()))
            f.setFontItalic(true);
        m_ranges.append({m_at + offset, length, f});
    }
    Repository m_repository;
    Ranges m_ranges;
    int m_at = 0;
};

Colors::Colors(QObject *parent)
    : QObject(parent)
{
    m_thread.setMaxThreadCount(1);
}

Colors::~Colors()
{
    forget();
}

void Colors::forget()
{
    ++m_turn;
    m_thread.clear();
}

void Colors::ask(int code, const QString &text, const QString &language, bool dark)
{
    if (language.isEmpty() || text.size() > Most)
        return;
    if (!m_painter) // here, as it wants to hear of a new language; reading them is what takes long, and is done there
        m_painter = std::make_shared<Painter>();
    m_thread.start([this, code, text, language, dark, turn = m_turn.load()] {
        const Ranges ranges = m_painter->paint(text, language, dark, [&] { return turn == m_turn; });
        if (turn == m_turn && !ranges.isEmpty())
            QMetaObject::invokeMethod(this, [this, code, ranges, turn] {
                if (turn == m_turn)
                    Q_EMIT done(code, ranges);
            }, Qt::QueuedConnection);
    });
}
