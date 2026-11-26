/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "data/workspacemodel.h"

#include <QTest>

using namespace KWin;

namespace
{

void renumber(WorkspaceModel &model)
{
    for (int i = 0; i < model.count(); ++i) {
        model.setNum(model.idAt(i), i + 1);
    }
}

WorkspaceModel makeThreeWorkspaces(const QString &currentId)
{
    WorkspaceModel model;
    model.addWorkspace(QStringLiteral("A"), 1);
    model.addWorkspace(QStringLiteral("B"), 2);
    model.addWorkspace(QStringLiteral("C"), 3);
    model.setCurrent(currentId);
    return model;
}

void expectCurrentNumberTracksRow(const WorkspaceModel &model, const QString &currentId)
{
    for (int i = 0; i < model.count(); ++i) {
        if (model.idAt(i) == currentId) {
            QCOMPARE(model.currentNumber(), model.numAt(i));
            return;
        }
    }
    QFAIL("current id not found");
}

}

class TestWorkspaceModel : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void reorderCurrentToFrontUpdatesCurrentNumber();
    void reorderCurrentToLaterPositionUpdatesCurrentNumber();
    void reorderNonCurrentAcrossCurrentUpdatesCurrentNumber();
    void reorderNonCurrentAfterCurrentKeepsCurrentNumber();
    void removeNonCurrentBeforeCurrentUpdatesCurrentNumber();
};

void TestWorkspaceModel::reorderCurrentToFrontUpdatesCurrentNumber()
{
    WorkspaceModel model = makeThreeWorkspaces(QStringLiteral("B"));

    model.moveWorkspace(1, 0);
    renumber(model);
    model.setCurrent(QStringLiteral("B"));

    QCOMPARE(model.idAt(0), QStringLiteral("B"));
    QCOMPARE(model.numAt(0), 1);
    QCOMPARE(model.currentNumber(), 1);
    expectCurrentNumberTracksRow(model, QStringLiteral("B"));
}

void TestWorkspaceModel::reorderCurrentToLaterPositionUpdatesCurrentNumber()
{
    WorkspaceModel model = makeThreeWorkspaces(QStringLiteral("A"));

    model.moveWorkspace(0, 1);
    renumber(model);
    model.setCurrent(QStringLiteral("A"));

    QCOMPARE(model.idAt(1), QStringLiteral("A"));
    QCOMPARE(model.numAt(1), 2);
    QCOMPARE(model.currentNumber(), 2);
    expectCurrentNumberTracksRow(model, QStringLiteral("A"));
}

void TestWorkspaceModel::reorderNonCurrentAcrossCurrentUpdatesCurrentNumber()
{
    WorkspaceModel model = makeThreeWorkspaces(QStringLiteral("A"));

    model.moveWorkspace(2, 0);
    renumber(model);
    model.setCurrent(QStringLiteral("A"));

    QCOMPARE(model.idAt(0), QStringLiteral("C"));
    QCOMPARE(model.idAt(1), QStringLiteral("A"));
    QCOMPARE(model.numAt(1), 2);
    QCOMPARE(model.currentNumber(), 2);
    expectCurrentNumberTracksRow(model, QStringLiteral("A"));
}

void TestWorkspaceModel::reorderNonCurrentAfterCurrentKeepsCurrentNumber()
{
    WorkspaceModel model = makeThreeWorkspaces(QStringLiteral("A"));

    model.moveWorkspace(2, 1);
    renumber(model);
    model.setCurrent(QStringLiteral("A"));

    QCOMPARE(model.idAt(0), QStringLiteral("A"));
    QCOMPARE(model.numAt(0), 1);
    QCOMPARE(model.currentNumber(), 1);
    expectCurrentNumberTracksRow(model, QStringLiteral("A"));
}

void TestWorkspaceModel::removeNonCurrentBeforeCurrentUpdatesCurrentNumber()
{
    WorkspaceModel model = makeThreeWorkspaces(QStringLiteral("C"));

    model.removeWorkspace(QStringLiteral("A"));
    renumber(model);
    model.setCurrent(QStringLiteral("C"));

    QCOMPARE(model.count(), 2);
    QCOMPARE(model.idAt(0), QStringLiteral("B"));
    QCOMPARE(model.idAt(1), QStringLiteral("C"));
    QCOMPARE(model.numAt(1), 2);
    QCOMPARE(model.currentNumber(), 2);
    expectCurrentNumberTracksRow(model, QStringLiteral("C"));
}

QTEST_MAIN(TestWorkspaceModel)
#include "tst_workspacemodel.moc"
