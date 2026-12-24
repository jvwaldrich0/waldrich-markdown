// SPDX-License-Identifier: GPL-3.0-or-later
#include "access.h"
#include "page.h"

#include <QAccessible>
#include <QAccessibleObject>
#include <QQuickWindow>

namespace
{
class Access : public QAccessibleObject, public QAccessibleTextInterface
{
public:
    explicit Access(Page *page)
        : QAccessibleObject(page)
    {
    }
    Page *page() const { return static_cast<Page *>(object()); }
    QString all() const { return page()->book() ? page()->book()->text : QString(); }

    QAccessibleInterface *parent() const override { return QAccessible::queryAccessibleInterface(page()->parentItem()); }
    QAccessibleInterface *child(int) const override { return nullptr; }
    int childCount() const override { return 0; }
    int indexOfChild(const QAccessibleInterface *) const override { return -1; }
    QWindow *window() const override { return page()->window(); }
    QRect onScreen(const QRectF &box) const
    {
        const QRectF r = page()->mapRectToScene(box);
        return window() && !box.isEmpty() ? QRect(window()->mapToGlobal(r.topLeft().toPoint()), r.size().toSize()) : QRect();
    }
    QRect rect() const override { return onScreen(page()->boundingRect()); }
    QAccessible::Role role() const override { return QAccessible::Document; }
    QAccessible::State state() const override
    {
        QAccessible::State state;
        state.focusable = state.multiLine = state.selectableText = state.readOnly = true;
        state.focused = page()->hasActiveFocus();
        return state;
    }
    QString text(QAccessible::Text what) const override
    {
        if (what == QAccessible::Name && page()->reader())
            return page()->reader()->title();
        return what == QAccessible::Value ? all().left(100'000) : QString();
    }
    void *interface_cast(QAccessible::InterfaceType type) override { return type == QAccessible::TextInterface ? static_cast<QAccessibleTextInterface *>(this) : nullptr; }

    void selection(int, int *start, int *end) const override
    {
        *start = page()->selectionStart();
        *end = page()->selectionEnd();
    }
    int selectionCount() const override { return page()->selected() ? 1 : 0; }
    void addSelection(int start, int end) override { page()->select(start, end); }
    void removeSelection(int) override { page()->select(0, 0); }
    void setSelection(int, int start, int end) override { page()->select(start, end); }
    int cursorPosition() const override { return page()->selectionEnd(); }
    void setCursorPosition(int position) override { page()->select(position, position); }
    QString text(int start, int end) const override
    {
        const QString s = all();
        start = qBound(0, start, int(s.size()));
        return s.sliced(start, qBound(start, end, int(s.size())) - start);
    }
    int characterCount() const override { return page()->book() ? int(page()->book()->text.size()) : 0; }
    QRect characterRect(int offset) const override { return onScreen(page()->boxOf(offset)); }
    int offsetAtPoint(const QPoint &point) const override { return window() ? page()->positionAt(page()->mapFromScene(window()->mapFromGlobal(point))) : 0; }
    void scrollToSubstring(int start, int) override { page()->reveal(start); }
    QString attributes(int offset, int *start, int *end) const override
    {
        *start = offset;
        *end = characterCount();
        return {};
    }
};
}

void installAccess()
{
    QAccessible::installFactory([](const QString &, QObject *object) -> QAccessibleInterface * {
        auto *page = qobject_cast<Page *>(object);
        return page ? new Access(page) : nullptr;
    });
}
