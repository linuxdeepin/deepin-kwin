/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later

    Demo application for the "center modal windows on parent" DConfig switch
    (org.kde.kwin.modal / centerOnParent).

    The window creates a modal dialog whose parent is the main window. With the
    switch enabled the dialog must stay centered on the parent frame: moving the
    dialog is refused and moving the parent re-centers the dialog.

    Interactive:
        modalcenterdemo

    Scripted verification (prints PARENT/DIALOG state lines to stdout):
        modalcenterdemo --auto [--parent x,y,w,h] [--dialog w,h]
                        [--attempt-move] [--move-parent] [--duration ms]
*/

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDialog>
#include <QLabel>
#include <QList>
#include <QMainWindow>
#include <QPushButton>
#include <QRect>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <cstdio>

namespace
{
QList<int> parseInts(const QString &value, int count)
{
    const QStringList parts = value.split(QLatin1Char(','));
    if (parts.size() != count) {
        return {};
    }
    QList<int> numbers;
    numbers.reserve(count);
    for (const QString &part : parts) {
        bool ok = true;
        const int number = part.toInt(&ok);
        if (!ok) {
            return {};
        }
        numbers.append(number);
    }
    return numbers;
}

QRect parseRect(const QString &value, const QRect &fallback)
{
    const QList<int> numbers = parseInts(value, 4);
    return numbers.isEmpty() ? fallback : QRect(numbers.at(0), numbers.at(1), numbers.at(2), numbers.at(3));
}

QSize parseSize(const QString &value, const QSize &fallback)
{
    const QList<int> numbers = parseInts(value, 2);
    return numbers.isEmpty() ? fallback : QSize(numbers.at(0), numbers.at(1));
}

// Client geometry in global screen coordinates.
QRect globalClientRect(const QWidget *widget)
{
    const QPoint origin = widget->mapToGlobal(QPoint(0, 0));
    return QRect(origin, widget->size());
}

void printRect(const char *tag, const QRect &rect)
{
    std::printf("%s %d %d %d %d\n", tag, rect.x(), rect.y(), rect.width(), rect.height());
    std::fflush(stdout);
}

class DemoDialog : public QDialog
{
public:
    DemoDialog(QWidget *parent, const QSize &size, bool resizable)
        : QDialog(parent)
    {
        setWindowTitle(QStringLiteral("Modal Center Demo - Modal"));
        setModal(true);
        if (resizable) {
            resize(size);
        } else {
            setFixedSize(size);
        }
    }
};

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("modalcenterdemo"));
    app.setApplicationDisplayName(QStringLiteral("Modal Center Demo"));

    QCommandLineParser parser;
    parser.addHelpOption();
    QCommandLineOption autoOption(QStringLiteral("auto"), QStringLiteral("Run scripted verification and print state lines."));
    QCommandLineOption parentOption(QStringLiteral("parent"), QStringLiteral("Initial parent geometry x,y,w,h."), QStringLiteral("rect"), QStringLiteral("200,120,800,560"));
    QCommandLineOption dialogOption(QStringLiteral("dialog"), QStringLiteral("Modal dialog size w,h."), QStringLiteral("size"), QStringLiteral("400,300"));
    QCommandLineOption resizableOption(QStringLiteral("resizable"), QStringLiteral("Let the modal dialog be resized and tiled (fixed size by default)."));
    QCommandLineOption attemptMoveOption(QStringLiteral("attempt-move"), QStringLiteral("The dialog repeatedly tries to move itself to 20,20."));
    QCommandLineOption moveParentOption(QStringLiteral("move-parent"), QStringLiteral("After 1500ms the parent window moves by +180,+120."));
    QCommandLineOption durationOption(QStringLiteral("duration"), QStringLiteral("Quit after ms in auto mode."), QStringLiteral("ms"), QStringLiteral("6000"));
    parser.addOption(autoOption);
    parser.addOption(parentOption);
    parser.addOption(dialogOption);
    parser.addOption(resizableOption);
    parser.addOption(attemptMoveOption);
    parser.addOption(moveParentOption);
    parser.addOption(durationOption);
    parser.process(app);

    const bool autoMode = parser.isSet(autoOption);
    const QRect parentRect = parseRect(parser.value(parentOption), QRect(200, 120, 800, 560));
    const QSize dialogSize = parseSize(parser.value(dialogOption), QSize(400, 300));

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("Modal Center Demo - Parent"));
    auto *central = new QWidget(&window);
    auto *layout = new QVBoxLayout(central);
    auto *label = new QLabel(central);
    auto *openButton = new QPushButton(QStringLiteral("Open modal dialog"), central);
    auto *moveDialogButton = new QPushButton(QStringLiteral("Try moving the dialog to 20,20"), central);
    auto *moveParentButton = new QPushButton(QStringLiteral("Move parent +180,+120"), central);
    layout->addWidget(label);
    layout->addWidget(openButton);
    layout->addWidget(moveDialogButton);
    layout->addWidget(moveParentButton);
    window.setCentralWidget(central);
    window.setGeometry(parentRect);
    window.show();

    auto *dialog = new DemoDialog(&window, dialogSize, parser.isSet(resizableOption));

    auto updateLabel = [&]() {
        const QRect parentClient = globalClientRect(&window);
        const QRect dialogClient = globalClientRect(dialog);
        label->setText(QStringLiteral("Parent: %1,%2 %3x%4\nDialog: %5,%6 %7x%8")
                           .arg(parentClient.x())
                           .arg(parentClient.y())
                           .arg(parentClient.width())
                           .arg(parentClient.height())
                           .arg(dialogClient.x())
                           .arg(dialogClient.y())
                           .arg(dialogClient.width())
                           .arg(dialogClient.height()));
    };

    auto printState = [&]() {
        const QRect parentClient = globalClientRect(&window);
        const QRect dialogClient = globalClientRect(dialog);
        printRect("PARENT", parentClient);
        printRect("DIALOG", dialogClient);
        updateLabel();
    };

    QObject::connect(openButton, &QPushButton::clicked, &window, [&]() {
        dialog->show();
        printState();
    });
    QObject::connect(moveDialogButton, &QPushButton::clicked, &window, [&]() {
        std::printf("ATTEMPT_MOVE dialog -> 20 20\n");
        std::fflush(stdout);
        dialog->move(20, 20);
    });
    QObject::connect(moveParentButton, &QPushButton::clicked, &window, [&]() {
        const QPoint target = window.pos() + QPoint(180, 120);
        std::printf("MOVE_PARENT parent -> %d %d\n", target.x(), target.y());
        std::fflush(stdout);
        window.move(target);
    });

    if (autoMode) {
        // Scripted run: the modal dialog opens right away.
        dialog->show();
        printState();

        if (parser.isSet(attemptMoveOption)) {
            auto *moveTimer = new QTimer(&app);
            QObject::connect(moveTimer, &QTimer::timeout, &app, [&]() {
                std::printf("ATTEMPT_MOVE dialog -> 20 20\n");
                std::fflush(stdout);
                dialog->move(20, 20);
            });
            moveTimer->start(700);
        }

        if (parser.isSet(moveParentOption)) {
            QTimer::singleShot(1500, &app, [&]() {
                const QPoint target = window.pos() + QPoint(180, 120);
                std::printf("MOVE_PARENT parent -> %d %d\n", target.x(), target.y());
                std::fflush(stdout);
                window.move(target);
            });
        }

        auto *stateTimer = new QTimer(&app);
        QObject::connect(stateTimer, &QTimer::timeout, &app, [&]() { printState(); });
        stateTimer->start(250);

        QTimer::singleShot(parser.value(durationOption).toInt(), &app, &QApplication::quit);
    }

    return app.exec();
}
