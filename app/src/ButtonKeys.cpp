// SPDX-License-Identifier: GPL-3.0-or-later
#include "ButtonKeys.h"

#include <QCoreApplication>
#include <QKeyEvent>

// Qt Quick's buttons take Space only (the platform's "button press keys"), but people
// expect Enter to press the button they have tabbed to. Installed on the application,
// this sees each key event on its way to the focused item, and hands a button the
// Space it understands instead: pressed on the key's press, clicked on its release.
bool ButtonKeys::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease)
        return false;
    const auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() != Qt::Key_Return && key->key() != Qt::Key_Enter)
        return false;
    // Enter with Ctrl, Shift or Alt is left alone; the keypad's own Enter comes with
    // KeypadModifier.
    if ((key->modifiers() & ~Qt::KeypadModifier) != Qt::NoModifier)
        return false;
    if (!watched->inherits("QQuickAbstractButton"))
        return false;
    QKeyEvent space(event->type(), Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "), key->isAutoRepeat(),
                    key->count());
    QCoreApplication::sendEvent(watched, &space);
    event->setAccepted(space.isAccepted());
    return true;
}
