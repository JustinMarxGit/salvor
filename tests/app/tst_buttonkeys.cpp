// SPDX-License-Identifier: GPL-3.0-or-later
// Enter and Return press the focused button or check box, as Space does; elsewhere
// (a text field, Enter with Ctrl) they're left alone.
#include "ButtonKeys.h"

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickView>
#include <QtTest>

class ButtonKeysTest : public QObject
{
    Q_OBJECT

private slots:
    void enterPresses()
    {
        qApp->installEventFilter(new ButtonKeys(qApp));
        QQuickView view;
        view.setResizeMode(QQuickView::SizeRootObjectToView);
        view.loadFromModule("QtQuick", "Item");
        QQmlComponent component(view.engine());
        component.setData(R"(
            import QtQuick
            import QtQuick.Controls
            Column {
                property int clicks: 0
                property int accepted: 0
                Button { objectName: "button"; text: "Go"; onClicked: parent.clicks++ }
                CheckBox { objectName: "check"; text: "Expert" }
                TextField { objectName: "field"; onAccepted: parent.accepted++ }
            }
        )", QUrl());
        QScopedPointer<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *column = qobject_cast<QQuickItem *>(root.data());
        column->setParentItem(view.contentItem());
        view.resize(200, 160);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));

        auto *button = column->findChild<QQuickItem *>(QStringLiteral("button"));
        auto *check = column->findChild<QQuickItem *>(QStringLiteral("check"));
        auto *field = column->findChild<QQuickItem *>(QStringLiteral("field"));
        QVERIFY(button && check && field);

        button->forceActiveFocus();
        QTest::keyClick(&view, Qt::Key_Return);
        QCOMPARE(column->property("clicks").toInt(), 1);
        QTest::keyClick(&view, Qt::Key_Enter, Qt::KeypadModifier);
        QCOMPARE(column->property("clicks").toInt(), 2);
        QTest::keyClick(&view, Qt::Key_Space);
        QCOMPARE(column->property("clicks").toInt(), 3);
        // Enter with Ctrl is someone else's shortcut.
        QTest::keyClick(&view, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(column->property("clicks").toInt(), 3);

        check->forceActiveFocus();
        QTest::keyClick(&view, Qt::Key_Return);
        QCOMPARE(check->property("checked").toBool(), true);
        QTest::keyClick(&view, Qt::Key_Return);
        QCOMPARE(check->property("checked").toBool(), false);

        // A text field keeps its Enter.
        field->forceActiveFocus();
        QTest::keyClick(&view, Qt::Key_Return);
        QCOMPARE(column->property("accepted").toInt(), 1);
        QCOMPARE(column->property("clicks").toInt(), 3);
    }
};

QTEST_MAIN(ButtonKeysTest)
#include "tst_buttonkeys.moc"
