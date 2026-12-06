#include "QalamConsole.h"
#include "Constants.h"
#include "tooling/ToolchainDiscovery.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QTextCursor>
#include <QToolButton>
#include <QtTest>
#include <utility>

namespace {
QPlainTextEdit *consoleOutput(QalamConsole &console)
{
    return console.findChild<QPlainTextEdit *>(QStringLiteral("consoleOutput"));
}

void flushConsole(QalamConsole &console)
{
    QVERIFY(QMetaObject::invokeMethod(&console, "flushPending", Qt::DirectConnection));
}

QTextCharFormat formatAt(QPlainTextEdit *output, int position)
{
    QTextCursor cursor(output->document());
    cursor.setPosition(position);
    cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
    return cursor.charFormat();
}
}

class TestQalamConsole : public QObject
{
    Q_OBJECT

private slots:
    void preservesArabicAcrossSplitAnsiSequences();
    void rendersStandard256AndTrueColorSgr();
    void resetsFormattingAndClearsPendingSequences();
    void boundsLargeOutputWithoutLosingTheTail();
    void presentsAnIntegratedInteractiveTerminal();
    void fallsBackToTheSystemShellWithoutArbSh();
    void startsTheArbShProfileWhenSelected();
    void restartsTheShellInTheOpenFolder();
    void runsATakweenProjectThroughArbSh();
    void stoppingArbShLeavesNoChildProcess();
    void matchesStandaloneArbShOutputAndExitCode();
};

void TestQalamConsole::preservesArabicAcrossSplitAnsiSequences()
{
    QalamConsole console;
    QPlainTextEdit *output = consoleOutput(console);
    QVERIFY(output);

    console.appendPlainTextThreadSafe(QStringLiteral("قبل \x1b[38;2;10"));
    flushConsole(console);
    QCOMPARE(output->toPlainText(), QStringLiteral("قبل "));

    console.appendPlainTextThreadSafe(QStringLiteral(";20;30mنص\x1b[0m بعد"));
    flushConsole(console);
    QCOMPARE(output->toPlainText(), QStringLiteral("قبل نص بعد"));
    QVERIFY(not output->toPlainText().contains(QChar(0x1b)));

    const int coloredPosition = output->toPlainText().indexOf(QStringLiteral("نص"));
    QCOMPARE(formatAt(output, coloredPosition).foreground().color(), QColor(10, 20, 30));
}

void TestQalamConsole::rendersStandard256AndTrueColorSgr()
{
    QalamConsole console;
    QPlainTextEdit *output = consoleOutput(console);
    QVERIFY(output);

    console.appendPlainTextThreadSafe(
        QStringLiteral("\x1b[1;91mأ\x1b[22;38;5;196mب"
                       "\x1b[48;2;12;34;56mج\x1b[0mد"));
    flushConsole(console);

    QCOMPARE(output->toPlainText(), QStringLiteral("أبجد"));
    const QTextCharFormat bright = formatAt(output, 0);
    QCOMPARE(bright.fontWeight(), static_cast<int>(QFont::Bold));
    QCOMPARE(bright.foreground().color(), QColor(241, 76, 76));

    const QTextCharFormat indexed = formatAt(output, 1);
    QCOMPARE(indexed.fontWeight(), static_cast<int>(QFont::Normal));
    QCOMPARE(indexed.foreground().color(), QColor(255, 0, 0));

    const QTextCharFormat trueColor = formatAt(output, 2);
    QCOMPARE(trueColor.foreground().color(), QColor(255, 0, 0));
    QCOMPARE(trueColor.background().color(), QColor(12, 34, 56));

    const QTextCharFormat reset = formatAt(output, 3);
    QVERIFY(not reset.hasProperty(QTextFormat::ForegroundBrush));
    QVERIFY(not reset.hasProperty(QTextFormat::BackgroundBrush));
}

void TestQalamConsole::resetsFormattingAndClearsPendingSequences()
{
    QalamConsole console;
    QPlainTextEdit *output = consoleOutput(console);
    QVERIFY(output);

    console.appendPlainTextThreadSafe(QStringLiteral("\x1b[32mقديم\x1b["));
    flushConsole(console);
    QCOMPARE(output->toPlainText(), QStringLiteral("قديم"));

    console.clear();
    console.appendPlainTextThreadSafe(QStringLiteral("جديد"));
    flushConsole(console);
    QCOMPARE(output->toPlainText(), QStringLiteral("جديد"));
    QVERIFY(not formatAt(output, 0).hasProperty(QTextFormat::ForegroundBrush));
}

void TestQalamConsole::boundsLargeOutputWithoutLosingTheTail()
{
    QalamConsole console;
    QPlainTextEdit *output = consoleOutput(console);
    QVERIFY(output);

    QString largeOutput;
    for (int index = 0; index < 10500; ++index) {
        largeOutput += QStringLiteral("\x1b[38;5;33mسطر %1\x1b[0m\n").arg(index);
    }
    console.appendPlainTextThreadSafe(largeOutput);
    flushConsole(console);

    QVERIFY(output->document()->blockCount() <= 10000);
    QVERIFY(not output->toPlainText().contains(QStringLiteral("سطر 0\n")));
    QVERIFY(output->toPlainText().contains(QStringLiteral("سطر 10499")));
    QVERIFY(not output->toPlainText().contains(QChar(0x1b)));
}

void TestQalamConsole::presentsAnIntegratedInteractiveTerminal()
{
    QalamConsole console;
    auto *toolbar = console.findChild<QWidget *>(QStringLiteral("consoleToolbar"));
    auto *inputFrame = console.findChild<QFrame *>(QStringLiteral("consoleInputFrame"));
    auto *input = console.findChild<QLineEdit *>(QStringLiteral("consoleInput"));
    auto *session = console.findChild<QLabel *>(QStringLiteral("consoleSessionLabel"));
    auto *state = console.findChild<QLabel *>(QStringLiteral("consoleStateLabel"));
    auto *prompt = console.findChild<QLabel *>(QStringLiteral("consolePrompt"));
    auto *clearButton =
        console.findChild<QToolButton *>(QStringLiteral("consoleClearButton"));
    auto *restartButton =
        console.findChild<QToolButton *>(QStringLiteral("consoleRestartButton"));
    auto *stopButton =
        console.findChild<QToolButton *>(QStringLiteral("consoleStopButton"));

    QVERIFY(toolbar);
    QVERIFY(inputFrame);
    QVERIFY(input);
    QVERIFY(session);
    QVERIFY(state);
    QVERIFY(prompt);
    QVERIFY(clearButton);
    QVERIFY(restartButton);
    QVERIFY(stopButton);
    QCOMPARE(console.focusProxy(), input);
    QVERIFY(not input->placeholderText().isEmpty());
    QCOMPARE(input->alignment(), Qt::Alignment(Qt::AlignRight));
    QVERIFY(not input->placeholderText().contains(QStringLiteral("Enter")));
    QVERIFY(not clearButton->icon().isNull());
    QVERIFY(not restartButton->icon().isNull());
    QVERIFY(not stopButton->icon().isNull());

    console.resize(760, 320);
    console.show();
    QTest::qWait(20);
    // The RTL input caret belongs beside the prompt on the physical right.
    QVERIFY(prompt->geometry().left() > input->geometry().left());
    QVERIFY(session->geometry().left() > restartButton->geometry().left());

    console.beginTask(QStringLiteral("تشغيل ملف باء"));
    QCOMPARE(session->text(), QStringLiteral("تشغيل ملف باء"));
    QCOMPARE(state->property("state").toString(), QStringLiteral("busy"));
    QVERIFY(input->placeholderText().contains(QStringLiteral("بيانات البرنامج")));

    console.appendPlainTextThreadSafe(QStringLiteral("ناتج\n"));
    flushConsole(console);
    QVERIFY(not consoleOutput(console)->toPlainText().isEmpty());
    clearButton->click();
    QVERIFY(consoleOutput(console)->toPlainText().isEmpty());
}

void TestQalamConsole::fallsBackToTheSystemShellWithoutArbSh()
{
    qputenv("QALAM_ARBSH_PATH", QByteArrayLiteral("/لا/يوجد/arbsh"));
    Constants::settings().setValue(Constants::SettingsKeyConsoleShell, QStringLiteral("arbsh"));
    QalamConsole console;
    console.startCmd();
    flushConsole(console);

    QVERIFY(not console.usesArbSh());
    QVERIFY(consoleOutput(console)->toPlainText().contains(QStringLiteral("لم يُعثر على أربش")));
    QCOMPARE(console.findChild<QLabel *>(QStringLiteral("consoleSessionLabel"))->text(),
             QStringLiteral("طرفية النظام"));
    console.stopCmd();
    Constants::settings().remove(Constants::SettingsKeyConsoleShell);
    qunsetenv("QALAM_ARBSH_PATH");
}

void TestQalamConsole::startsTheArbShProfileWhenSelected()
{
    // Any executable stands in for arbsh; the profile choice is what is under test.
    qputenv("QALAM_ARBSH_PATH", QCoreApplication::applicationFilePath().toUtf8());
    QalamConsole console;
    QVERIFY(console.findChild<QToolButton *>(QStringLiteral("consoleShellButton")));

    console.setUseArbSh(true);
    QVERIFY(console.usesArbSh());
    QCOMPARE(Constants::settings().value(Constants::SettingsKeyConsoleShell).toString(),
             QStringLiteral("arbsh"));
    QCOMPARE(console.findChild<QLabel *>(QStringLiteral("consoleSessionLabel"))->text(),
             QStringLiteral("أربش"));

    console.setUseArbSh(false);
    QVERIFY(not console.usesArbSh());
    console.stopCmd();
    Constants::settings().remove(Constants::SettingsKeyConsoleShell);
    qunsetenv("QALAM_ARBSH_PATH");
}

void TestQalamConsole::restartsTheShellInTheOpenFolder()
{
    QTemporaryDir folder(QDir::tempPath() + QStringLiteral("/مجلد قلم XXXXXX"));
    QVERIFY(folder.isValid());
    QalamConsole console;
    console.startCmd();
    console.setWorkingDirectory(folder.path());

    auto *input = console.findChild<QLineEdit *>(QStringLiteral("consoleInput"));
#if defined(Q_OS_WIN)
    input->setText(QStringLiteral("cd"));
#else
    input->setText(QStringLiteral("pwd"));
#endif
    QTest::keyClick(input, Qt::Key_Return);
    const QString expected = QFileInfo(folder.path()).fileName();
    QTRY_VERIFY_WITH_TIMEOUT(
        (flushConsole(console), consoleOutput(console)->toPlainText().contains(expected)), 10000);
    console.stopCmd();
}

void TestQalamConsole::runsATakweenProjectThroughArbSh()
{
    // Needs a real arbsh at QALAM_ARBSH_PATH and baa, نظم and تكوين on PATH; CI's eco job sets them.
    if (qEnvironmentVariable("QALAM_ECO_INTEGRATION") != QStringLiteral("1")) {
        QSKIP("Set QALAM_ECO_INTEGRATION=1 with a real arbsh and the Eco toolchain.");
    }
    QVERIFY2(not QalamConsole::findArbSh().isEmpty(), "QALAM_ARBSH_PATH must name arbsh");

    QTemporaryDir root(QDir::tempPath() + QStringLiteral("/قلم أربش XXXXXX"));
    QVERIFY(root.isValid());
    const QString project = root.filePath(QStringLiteral("مشروع"));
    QVERIFY(QDir().mkpath(project + QStringLiteral("/المصدر")));
    const auto write = [](const QString &path, const QString &text) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(text.toUtf8());
    };
    write(project + QStringLiteral("/مشروع.تكوين"),
          QStringLiteral("الاسم: مشروع_قلم\nالإصدار: 1.0.0\nالنوع: تنفيذي\n"
                         "المصدر: المصدر/\nالمخرج: بناء/\nملفات: الرئيسية.baa\n"));
    write(project + QStringLiteral("/المصدر/الرئيسية.baa"),
          QStringLiteral("صحيح الرئيسية() {\n    اطبع \"مرحباً من لوحة قلم\".\n    إرجع ٠.\n}\n"));

    QalamConsole console;
    console.setWorkingDirectory(project);
    console.setUseArbSh(true);
    QVERIFY(console.usesArbSh());

    auto *input = console.findChild<QLineEdit *>(QStringLiteral("consoleInput"));
    input->setText(QStringLiteral("تشغيل"));
    QTest::keyClick(input, Qt::Key_Return);
    QTRY_VERIFY2_WITH_TIMEOUT(
        (flushConsole(console),
         consoleOutput(console)->toPlainText().contains(QStringLiteral("مرحباً من لوحة قلم"))),
        qPrintable(consoleOutput(console)->toPlainText()), 120000);

    console.setUseArbSh(false);
    console.stopCmd();
    Constants::settings().remove(Constants::SettingsKeyConsoleShell);
}

namespace {
// Whether a process whose command line contains marker is running.
bool processWithMarkerRunning(const QString &marker)
{
    QProcess probe;
#if defined(Q_OS_WIN)
    probe.start(QStringLiteral("powershell"),
                {QStringLiteral("-NoProfile"), QStringLiteral("-Command"),
                 QStringLiteral("@(Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -like '*%1*' "
                                "-and $_.Name -ne 'powershell.exe' }).Count").arg(marker)});
    probe.waitForFinished(30000);
    return QString::fromUtf8(probe.readAllStandardOutput()).trimmed().toInt() > 0;
#else
    probe.start(QStringLiteral("pgrep"), {QStringLiteral("-f"), marker});
    probe.waitForFinished(10000);
    return probe.exitCode() == 0;
#endif
}
}

void TestQalamConsole::stoppingArbShLeavesNoChildProcess()
{
    if (qEnvironmentVariable("QALAM_ECO_INTEGRATION") != QStringLiteral("1")) {
        QSKIP("Set QALAM_ECO_INTEGRATION=1 with a real arbsh.");
    }
#if defined(Q_OS_WIN)
    const QString command = QStringLiteral("ping -n 4242 127.0.0.1");
    const QString marker = QStringLiteral("-n 4242 127.0.0.1");
#else
    const QString command = QStringLiteral("sleep 4242");
    const QString marker = command;
#endif
    QVERIFY(not processWithMarkerRunning(marker));

    QalamConsole console;
    console.setUseArbSh(true);
    QVERIFY(console.usesArbSh());
    auto *input = console.findChild<QLineEdit *>(QStringLiteral("consoleInput"));
    input->setText(command);
    QTest::keyClick(input, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(processWithMarkerRunning(marker), 30000);

    console.stopCmd();
    QTRY_VERIFY_WITH_TIMEOUT(not processWithMarkerRunning(marker), 15000);

    console.setUseArbSh(false);
    console.stopCmd();
    Constants::settings().remove(Constants::SettingsKeyConsoleShell);
}

void TestQalamConsole::matchesStandaloneArbShOutputAndExitCode()
{
    if (qEnvironmentVariable("QALAM_ECO_INTEGRATION") != QStringLiteral("1")) {
        QSKIP("Set QALAM_ECO_INTEGRATION=1 with a real arbsh and the Eco toolchain.");
    }

    QTemporaryDir root(QDir::tempPath() + QStringLiteral("/تطابق أربش XXXXXX"));
    QVERIFY(root.isValid());
    const QString project = root.filePath(QStringLiteral("مشروع"));
    QVERIFY(QDir().mkpath(project + QStringLiteral("/المصدر")));
    for (const auto &[path, text] : {
             std::pair{project + QStringLiteral("/مشروع.تكوين"),
                       QStringLiteral("الاسم: مشروع_تطابق\nالإصدار: 1.0.0\nالنوع: تنفيذي\n"
                                      "المصدر: المصدر/\nالمخرج: بناء/\nملفات: الرئيسية.baa\n")},
             std::pair{project + QStringLiteral("/المصدر/الرئيسية.baa"),
                       QStringLiteral("صحيح الرئيسية() {\n    اطبع \"سطر أول\".\n"
                                      "    اطبع \"سطر ثان\".\n    إرجع ٣.\n}\n")}}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(text.toUtf8());
    }
    const QString command = QStringLiteral("تشغيل; رمز-الخروج");

    // The same ArbSh session, standalone: its whole stdout is what the panel must show.
    QProcess standalone;
    standalone.setProcessEnvironment(ToolchainDiscovery::processEnvironment(
        QCoreApplication::applicationDirPath()));
    standalone.start(QalamConsole::findArbSh(),
                     {QStringLiteral("--working-dir"), project, QStringLiteral("--command"), command});
    QVERIFY(standalone.waitForFinished(120000));
    QCOMPARE(standalone.exitCode(), 0);
    QString expected = QString::fromUtf8(standalone.readAllStandardOutput());
    expected.remove(QLatin1Char('\r'));
    QVERIFY2(expected.contains(QStringLiteral("سطر أول\nسطر ثان\n")), qPrintable(expected));
    QVERIFY2(expected.endsWith(QStringLiteral("\n3\n")), qPrintable(expected));

    // Rebuild from clean so the panel run prints the same build messages.
    QVERIFY(QDir(project + QStringLiteral("/بناء")).removeRecursively());

    QalamConsole console;
    console.setWorkingDirectory(project);
    console.setUseArbSh(true);
    QVERIFY(console.usesArbSh());
    auto *input = console.findChild<QLineEdit *>(QStringLiteral("consoleInput"));
    input->setText(command);
    QTest::keyClick(input, Qt::Key_Return);
    const auto panelText = [&console]() {
        flushConsole(console);
        return consoleOutput(console)->toPlainText().remove(QLatin1Char('\r'));
    };
    QTRY_VERIFY2_WITH_TIMEOUT(panelText().contains(expected),
                              qPrintable(QStringLiteral("standalone:\n%1\npanel:\n%2")
                                             .arg(expected, panelText())),
                              120000);

    console.setUseArbSh(false);
    console.stopCmd();
    Constants::settings().remove(Constants::SettingsKeyConsoleShell);
}

QTEST_MAIN(TestQalamConsole)
#include "TestQalamConsole.moc"
