// SPDX-License-Identifier: GPL-3.0-or-later
// Enter and Return press the focused button, check box or switch, as Space does.
#pragma once

#include <QObject>

class ButtonKeys : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
};
