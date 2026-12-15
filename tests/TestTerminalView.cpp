#include "TerminalView.h"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QTest>
#include <QWidget>

class TestTerminalView : public QObject
{
    Q_OBJECT

private slots:
    void writesTextAndMovesTheCursor();
    void followsCursorAddressingAndErasing();
    void keepsColours();
    void keepsArabicInGridOrder();
    void wideCharactersTakeTwoCells();
    void alternateScreenRestoresTheShell();
    void scrollbackKeepsLinesThatScrollOff();
    void reportsGridSizeChanges();
    void encodesKeysAsATerminalDoes();
    void answersTerminalQueries();
    void bracketsPastesWhenAsked();
    void drawsCellsWhereTheGridSaysTheyAre();
    void drawsBracketsAsTheGridHoldsThemInARightToLeftApp();
    void copiesADraggedSelectionAsText();
    void copiesCorpusClipboardRows_data();
    void copiesCorpusClipboardRows();

private:
    static QByteArray sent(QSignalSpy &spy);
};

QByteArray TestTerminalView::sent(QSignalSpy &spy)
{
    QByteArray bytes;
    for (const QList<QVariant> &arguments : std::as_const(spy)) bytes += arguments.first().toByteArray();
    spy.clear();
    return bytes;
}

void TestTerminalView::writesTextAndMovesTheCursor()
{
    TerminalView view;
    view.feed("hello\r\nworld");
    QCOMPARE(view.lineText(0), QStringLiteral("hello"));
    QCOMPARE(view.lineText(1), QStringLiteral("world"));
    QCOMPARE(view.cursorPosition(), QPoint(5, 1));
    QVERIFY(view.cursorVisible());
}

void TestTerminalView::followsCursorAddressingAndErasing()
{
    TerminalView view;
    view.feed("abcdef\x1b[1;3HX");
    QCOMPARE(view.lineText(0), QStringLiteral("abXdef"));
    view.feed("\x1b[3;5HZ");
    QCOMPARE(view.lineText(2), QStringLiteral("    Z"));
    view.feed("\x1b[1;1H\x1b[2K");
    QCOMPARE(view.lineText(0), QString());
    view.feed("\x1b[?25l");
    QVERIFY(not view.cursorVisible());
}

void TestTerminalView::keepsColours()
{
    TerminalView view;
    view.feed("\x1b[31mR\x1b[0mN\x1b[48;2;10;20;30mB\x1b[0m\x1b[7mV");
    const QColor red = view.foregroundAt(0, 0);
    QVERIFY(red.isValid());
    QVERIFY(red.red() > 150 and red.green() < 100 and red.blue() < 100);
    QVERIFY(not view.foregroundAt(0, 1).isValid());
    QCOMPARE(view.backgroundAt(0, 2), QColor(10, 20, 30));
    // Reverse video keeps default colours; drawing swaps them.
    QVERIFY(not view.backgroundAt(0, 3).isValid());
}

void TestTerminalView::keepsArabicInGridOrder()
{
    TerminalView view;
    // What ArbSh writes for "سلام" on a terminal: shaped forms, already in display order.
    const QString display = QStringLiteral("ﻡﻼﺳ");
    view.feed(display.toUtf8());
    QCOMPARE(view.lineText(0), display);
    QCOMPARE(view.cursorPosition(), QPoint(3, 0));

    // A mark stays in its letter's cell.
    view.feed(QStringLiteral("\r\nبَب").toUtf8());
    QCOMPARE(view.lineText(1), QStringLiteral("بَب"));
    QCOMPARE(view.cursorPosition(), QPoint(2, 1));
}

void TestTerminalView::wideCharactersTakeTwoCells()
{
    TerminalView view;
    view.feed(QStringLiteral("中a").toUtf8());
    QCOMPARE(view.lineText(0), QStringLiteral("中a"));
    QCOMPARE(view.cursorPosition(), QPoint(3, 0));
}

void TestTerminalView::alternateScreenRestoresTheShell()
{
    TerminalView view;
    view.feed("shell$ ");
    view.feed("\x1b[?1049h\x1b[H\x1b[2Jfull screen");
    QVERIFY(view.alternateScreen());
    QCOMPARE(view.lineText(0), QStringLiteral("full screen"));
    view.feed("\x1b[?1049l");
    QVERIFY(not view.alternateScreen());
    QCOMPARE(view.lineText(0), QStringLiteral("shell$"));
    QCOMPARE(view.cursorPosition(), QPoint(7, 0));
}

void TestTerminalView::scrollbackKeepsLinesThatScrollOff()
{
    TerminalView view;
    view.setGridSize(20, 3);
    view.feed("l1\r\nl2\r\nl3\r\nl4\r\nl5");
    QCOMPARE(view.scrollbackLines(), 2);
    QCOMPARE(view.lineText(-1), QStringLiteral("l2"));
    QCOMPARE(view.lineText(-2), QStringLiteral("l1"));
    QCOMPARE(view.lineText(0), QStringLiteral("l3"));
    QCOMPARE(view.lineText(2), QStringLiteral("l5"));

    // Growing the screen brings scrolled-off lines back.
    view.setGridSize(20, 5);
    QCOMPARE(view.scrollbackLines(), 0);
    QCOMPARE(view.lineText(0), QStringLiteral("l1"));
    QCOMPARE(view.lineText(4), QStringLiteral("l5"));
}

void TestTerminalView::reportsGridSizeChanges()
{
    TerminalView view;
    QSignalSpy changed(&view, &TerminalView::gridSizeChanged);
    view.setGridSize(40, 10);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.first().at(0).toInt(), 40);
    QCOMPARE(changed.first().at(1).toInt(), 10);
    view.setGridSize(40, 10);
    QCOMPARE(changed.count(), 1);

    // The widget's size decides the grid once it is shown.
    const QSize cell = view.cellSize();
    view.resize(cell.width() * 50 + cell.width() / 2, cell.height() * 12 + 1);
    view.setAttribute(Qt::WA_DontShowOnScreen); // runs on the real Windows plugin; no window on the desktop
    view.show();
    QTRY_COMPARE(view.columns(), 50);
    QCOMPARE(view.rows(), 12);
    QCOMPARE(changed.last().at(0).toInt(), 50);
    QCOMPARE(changed.last().at(1).toInt(), 12);
}

void TestTerminalView::encodesKeysAsATerminalDoes()
{
    TerminalView view;
    QSignalSpy input(&view, &TerminalView::inputReady);

    QTest::keyClick(&view, Qt::Key_Return);
    QCOMPARE(sent(input), QByteArray("\r"));
    QTest::keyClick(&view, Qt::Key_Tab);
    QCOMPARE(sent(input), QByteArray("\t"));
    QTest::keyClick(&view, Qt::Key_Backtab, Qt::ShiftModifier);
    QCOMPARE(sent(input), QByteArray("\x1b[Z"));
    QTest::keyClick(&view, Qt::Key_Backspace);
    QCOMPARE(sent(input), QByteArray("\x7f"));
    QTest::keyClick(&view, Qt::Key_Up);
    QCOMPARE(sent(input), QByteArray("\x1b[A"));
    QTest::keyClick(&view, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(sent(input), QByteArray("\x03"));
    QTest::keyClick(&view, Qt::Key_B, Qt::AltModifier);
    QCOMPARE(sent(input), QByteArray("\x1b" "b"));
    // What an Arabic keyboard layout delivers (keyClicks only types ASCII).
    QKeyEvent arabic(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, QStringLiteral("سلام"));
    QCoreApplication::sendEvent(&view, &arabic);
    QCOMPARE(sent(input), QStringLiteral("سلام").toUtf8());

    // Programs that switch the cursor keys to application mode get that form.
    view.feed("\x1b[?1h");
    QTest::keyClick(&view, Qt::Key_Up);
    QCOMPARE(sent(input), QByteArray("\x1bOA"));
}

void TestTerminalView::answersTerminalQueries()
{
    TerminalView view;
    QSignalSpy input(&view, &TerminalView::inputReady);
    view.feed("ab\x1b[6n");
    QCOMPARE(sent(input), QByteArray("\x1b[1;3R"));
}

void TestTerminalView::bracketsPastesWhenAsked()
{
    TerminalView view;
    QSignalSpy input(&view, &TerminalView::inputReady);
    view.paste(QStringLiteral("a\r\nب"));
    QCOMPARE(sent(input), QStringLiteral("a\rب").toUtf8());
    view.feed("\x1b[?2004h");
    view.paste(QStringLiteral("x\ny"));
    QCOMPARE(sent(input), QByteArray("\x1b[200~x\ry\x1b[201~"));
}

void TestTerminalView::drawsCellsWhereTheGridSaysTheyAre()
{
    TerminalView view;
    const QSize cell = view.cellSize();
    view.resize(cell.width() * 20, cell.height() * 4);
    view.feed("\x1b[2;3H\x1b[48;2;200;0;0m  \x1b[0m");
    view.feed(QStringLiteral("\r\nﻡﻼﺳ ok").toUtf8());
    const QImage image = view.grab().toImage();

    const QPoint inside(cell.width() * 3 + cell.width() / 2, cell.height() + cell.height() / 2);
    QCOMPARE(image.pixelColor(inside), QColor(200, 0, 0));
    const QPoint outside(cell.width() * 6 + cell.width() / 2, cell.height() + cell.height() / 2);
    QCOMPARE(image.pixelColor(outside), view.palette().color(QPalette::Base));

    // The Arabic row was drawn: something other than the background in its cells.
    bool inked = false;
    for (int x = 0; x < cell.width() * 3 and not inked; ++x) {
        for (int y = cell.height() * 2; y < cell.height() * 3 and not inked; ++y) {
            inked = image.pixelColor(x, y) != view.palette().color(QPalette::Base);
        }
    }
    QVERIFY(inked);
}

void TestTerminalView::drawsBracketsAsTheGridHoldsThemInARightToLeftApp()
{
    // Qalam runs right-to-left; the shell already put brackets in display order, so a
    // cell holding "(" must not be mirrored to ")" when drawn.
    const auto render = [](Qt::LayoutDirection direction) {
        QApplication::setLayoutDirection(direction);
        QWidget panel;
        auto *view = new TerminalView(&panel);
        const QSize size(view->cellSize().width() * 4, view->cellSize().height());
        panel.resize(size);
        view->resize(size);
        view->feed("(");
        return panel.grab().toImage();
    };
    const QImage rightToLeft = render(Qt::RightToLeft);
    const QImage leftToRight = render(Qt::LeftToRight);
    QCOMPARE(rightToLeft, leftToRight);
}

void TestTerminalView::copiesADraggedSelectionAsText()
{
    TerminalView view;
    view.setGridSize(30, 4);
    // Rows as ArbSh draws «كتبَ (abc 12)» and «لا 12 34»: shaped, brackets mirrored, display order.
    view.feed(QStringLiteral(u"(abc 12) \uFE90\u064E\uFE98\uFEDB\r\nls -la\r\n34 12 \uFEFB").toUtf8());
    const QSizeF cell = view.cellSize();
    const auto mouse = [&](QEvent::Type type, int column, int row, Qt::MouseButtons buttons) {
        const QPointF at((column + 0.5) * cell.width(), (row + 0.5) * cell.height());
        QMouseEvent event(type, at, view.mapToGlobal(at), Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(&view, &event);
    };

    mouse(QEvent::MouseButtonPress, 0, 0, Qt::LeftButton);
    mouse(QEvent::MouseMove, 9, 2, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, 9, 2, Qt::NoButton);
    QCOMPARE(view.selectedText(), QStringLiteral(u"كتبَ (abc 12)\nls -la\nلا 12 34"));

    mouse(QEvent::MouseButtonPress, 3, 1, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, 3, 1, Qt::NoButton);
    QCOMPARE(view.selectedText(), QString());
}

// clipboard.json is copied from ArbSh's corpus/eco-arabic-text-corpus-v1 (draft.2, ArbSh d0322ec).
void TestTerminalView::copiesCorpusClipboardRows_data()
{
    QTest::addColumn<QString>("row");
    QTest::addColumn<QStringList>("accepted");
    QFile file(QStringLiteral(QALAM_CORPUS_DIR "/clipboard.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject corpus = QJsonDocument::fromJson(file.readAll()).object();
    QCOMPARE(corpus.value(QStringLiteral("category")).toString(), QStringLiteral("clipboard"));
    const QJsonArray cases = corpus.value(QStringLiteral("cases")).toArray();
    QVERIFY(not cases.isEmpty());
    for (const QJsonValue &value : cases) {
        const QJsonObject c = value.toObject();
        // The panel holds only rows, so any text ArbSh writes as the same row is an honest copy.
        QStringList accepted{c.value(QStringLiteral("logical")).toString()};
        for (const QJsonValue &equivalent : c.value(QStringLiteral("equivalent")).toArray())
            accepted.append(equivalent.toString());
        QTest::newRow(c.value(QStringLiteral("id")).toString().toUtf8().constData())
            << c.value(QStringLiteral("row")).toString() << accepted;
    }
}

void TestTerminalView::copiesCorpusClipboardRows()
{
    QFETCH(QString, row);
    QFETCH(QStringList, accepted);
    TerminalView view;
    view.setGridSize(40, 2);
    view.feed(row.toUtf8());
    const QSizeF cell = view.cellSize();
    const auto mouse = [&](QEvent::Type type, int column, Qt::MouseButtons buttons) {
        const QPointF at((column + 0.5) * cell.width(), 0.5 * cell.height());
        QMouseEvent event(type, at, view.mapToGlobal(at), Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(&view, &event);
    };
    mouse(QEvent::MouseButtonPress, 0, Qt::LeftButton);
    mouse(QEvent::MouseMove, 39, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, 39, Qt::NoButton);
    const QString copied = view.selectedText();
    QVERIFY2(accepted.contains(copied), qPrintable(QStringLiteral("copied «%1», expected one of «%2»").arg(copied, accepted.join(QStringLiteral("», «")))));
}

QTEST_MAIN(TestTerminalView)

#include "TestTerminalView.moc"
