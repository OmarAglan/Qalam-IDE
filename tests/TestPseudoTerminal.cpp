#include "PseudoTerminal.h"

#include <QDir>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

namespace {

// The terminal's text without its control sequences (CSI, OSC, and the
// two-byte escapes ConPTY and terminals emit around it).
QString visibleText(const QByteArray &output)
{
    static const QRegularExpression sequences(QStringLiteral(
        "\x1b\\[[0-?]*[ -/]*[@-~]|\x1b\\][^\x07\x1b]*(\x07|\x1b\\\\)|\x1b[@-Z\\\\-_]"));
    QString text = QString::fromUtf8(output);
    text.remove(sequences);
    return text;
}

} // namespace

class TestPseudoTerminal : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void startsTheProgramInATerminalOfTheGivenSize();
    void resizeReachesTheProgram();
    void carriesArabicBothWays();
    void startsInTheGivenFolder();
    void reportsTheProgramsExitCode();
    void terminateEndsTheProgram();
    void reportsAMissingProgram();

private:
    bool startProbe(PseudoTerminal &terminal, const QStringList &arguments = {},
                    const QString &folder = QString(), int columns = 100, int rows = 30);
    QByteArray m_output{};
};

void TestPseudoTerminal::initTestCase()
{
    QVERIFY2(PseudoTerminal::isSupported(), "this Windows has no ConPTY");
}

bool TestPseudoTerminal::startProbe(PseudoTerminal &terminal, const QStringList &arguments,
                                    const QString &folder, int columns, int rows)
{
    m_output.clear();
    connect(&terminal, &PseudoTerminal::outputReceived, this,
            [this](const QByteArray &data) { m_output += data; });
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("QALAM_PTY_PROBE"), QStringLiteral("قيمة من البيئة"));
    const bool started = terminal.start(QStringLiteral(QALAM_PTY_PROBE_PATH), arguments,
                                        folder, environment, columns, rows);
    if (not started) qWarning() << terminal.errorString();
    return started;
}

void TestPseudoTerminal::startsTheProgramInATerminalOfTheGivenSize()
{
    PseudoTerminal terminal;
    QVERIFY(startProbe(terminal, {QStringLiteral("وسيط فيه مسافات")}));
    QVERIFY(terminal.isRunning());
    QVERIFY(terminal.processId() > 0);
    QTRY_VERIFY2_WITH_TIMEOUT(
        visibleText(m_output).contains(QStringLiteral(
            "probe|tty=1|size=100x30|arg=وسيط_فيه_مسافات|env=قيمة_من_البيئة|")),
        qPrintable(visibleText(m_output)), 15000);
    terminal.write("exit 0\r");
}

void TestPseudoTerminal::resizeReachesTheProgram()
{
    PseudoTerminal terminal;
    QVERIFY(startProbe(terminal));
    QTRY_VERIFY_WITH_TIMEOUT(visibleText(m_output).contains(QStringLiteral("probe|")), 15000);
    terminal.resize(120, 40);
    QCOMPARE(terminal.columns(), 120);
    QCOMPARE(terminal.rows(), 40);
    terminal.write("size\r");
    QTRY_VERIFY2_WITH_TIMEOUT(visibleText(m_output).contains(QStringLiteral("size=120x40|")),
                              qPrintable(visibleText(m_output)), 15000);
    terminal.write("exit 0\r");
}

void TestPseudoTerminal::carriesArabicBothWays()
{
    PseudoTerminal terminal;
    QVERIFY(startProbe(terminal));
    QTRY_VERIFY_WITH_TIMEOUT(visibleText(m_output).contains(QStringLiteral("probe|")), 15000);
    terminal.write(QStringLiteral("echo سلام عليكم\r").toUtf8());
    QTRY_VERIFY2_WITH_TIMEOUT(
        visibleText(m_output).contains(QStringLiteral("echoed:سلام_عليكم|")),
        qPrintable(visibleText(m_output)), 15000);
    terminal.write("exit 0\r");
}

void TestPseudoTerminal::startsInTheGivenFolder()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString folder = temporary.filePath(QStringLiteral("مجلد عمل"));
    QVERIFY(QDir().mkpath(folder));
    PseudoTerminal terminal;
    QVERIFY(startProbe(terminal, {}, folder));
    QTRY_VERIFY_WITH_TIMEOUT(visibleText(m_output).contains(QStringLiteral("probe|")), 15000);
    terminal.write("cwd\r");
    // The program may report the folder as given or with links resolved.
    const auto reported = [](const QString &path) {
        return QStringLiteral("cwd=%1|").arg(
            QDir::toNativeSeparators(path).replace(QLatin1Char(' '), QLatin1Char('_')));
    };
    const QString given = reported(folder);
    const QString canonical = reported(QDir(folder).canonicalPath());
    QTRY_VERIFY2_WITH_TIMEOUT(
        visibleText(m_output).contains(given, Qt::CaseInsensitive)
            or visibleText(m_output).contains(canonical, Qt::CaseInsensitive),
        qPrintable(given + QStringLiteral(" in ") + visibleText(m_output)), 15000);
    terminal.write("exit 0\r");
}

void TestPseudoTerminal::reportsTheProgramsExitCode()
{
    PseudoTerminal terminal;
    QSignalSpy finished(&terminal, &PseudoTerminal::finished);
    QVERIFY(startProbe(terminal));
    QTRY_VERIFY_WITH_TIMEOUT(visibleText(m_output).contains(QStringLiteral("probe|")), 15000);
    terminal.write("echo قبل الخروج\r");
    terminal.write("exit 7\r");
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
    QCOMPARE(finished.first().first().toInt(), 7);
    QVERIFY(not terminal.isRunning());
    // finished() comes after the program's last output.
    QVERIFY2(visibleText(m_output).contains(QStringLiteral("echoed:قبل_الخروج|")),
             qPrintable(visibleText(m_output)));
}

void TestPseudoTerminal::terminateEndsTheProgram()
{
    PseudoTerminal terminal;
    QSignalSpy finished(&terminal, &PseudoTerminal::finished);
    QVERIFY(startProbe(terminal));
    QTRY_VERIFY_WITH_TIMEOUT(visibleText(m_output).contains(QStringLiteral("probe|")), 15000);
    terminal.terminate();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
    QVERIFY(finished.first().first().toInt() != 0);
    QVERIFY(not terminal.isRunning());
}

void TestPseudoTerminal::reportsAMissingProgram()
{
    PseudoTerminal terminal;
    QVERIFY(not terminal.start(QStringLiteral("qalam-no-such-program-4242"), {}, QString(),
                               QProcessEnvironment::systemEnvironment(), 80, 24));
    QVERIFY(not terminal.isRunning());
    QVERIFY(terminal.errorString().contains(QStringLiteral("qalam-no-such-program-4242")));
}

QTEST_GUILESS_MAIN(TestPseudoTerminal)

#include "TestPseudoTerminal.moc"
