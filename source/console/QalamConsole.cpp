#include "QalamConsole.h"
#include "EmbeddedProcess.h"
#include "PseudoTerminal.h"
#include "TerminalView.h"
#include "Constants.h"
#include "tooling/ToolchainDiscovery.h"
#include "ui/QalamTheme.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QScrollBar>
#include <QStyle>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QKeyEvent>
#include <QTextBlockFormat>
#include <QApplication>
#include <QMutexLocker>
#include <QFontDatabase>
#include <QTextBlock>
#include <QTextOption>
#include <QProcessEnvironment>
#include <QCoreApplication>
#include <QFileInfo>
#include <QMenu>
#include <QStandardPaths>
#include <QDeadlineTimer>
#include <QUuid>
#include <utility>

namespace {
QColor ansiBaseColor(int index)
{
    static const QColor colors[] = {
        QColor(0, 0, 0),
        QColor(205, 49, 49),
        QColor(13, 188, 121),
        QColor(229, 229, 16),
        QColor(36, 114, 200),
        QColor(188, 63, 188),
        QColor(17, 168, 205),
        QColor(229, 229, 229),
        QColor(102, 102, 102),
        QColor(241, 76, 76),
        QColor(35, 209, 139),
        QColor(245, 245, 67),
        QColor(59, 142, 234),
        QColor(214, 112, 214),
        QColor(41, 184, 219),
        QColor(255, 255, 255),
    };
    return colors[qBound(0, index, 15)];
}

QColor ansi256Color(int index)
{
    index = qBound(0, index, 255);
    if (index < 16) return ansiBaseColor(index);

    if (index < 232) {
        static const int levels[] = {0, 95, 135, 175, 215, 255};
        const int cubeIndex = index - 16;
        return QColor(levels[cubeIndex / 36],
                      levels[(cubeIndex / 6) % 6],
                      levels[cubeIndex % 6]);
    }

    const int gray = 8 + ((index - 232) * 10);
    return QColor(gray, gray, gray);
}

QString decodeProcessBytes(const QByteArray &data)
{
#if defined(Q_OS_WIN)
    const QString utf8 = QString::fromUtf8(data);
    if (!utf8.contains(QChar::ReplacementCharacter)) {
        return utf8;
    }
    return QString::fromLocal8Bit(data);
#else
    return QString::fromUtf8(data);
#endif
}
}

QalamConsole::QalamConsole(QWidget *parent)
    : QWidget(parent),
    m_output(new QPlainTextEdit(this)),
    m_input(new QLineEdit(this)),
    m_toolbar(new QWidget(this)),
    m_inputFrame(new QFrame(this)),
    m_sessionLabel(new QLabel(this)),
    m_stateLabel(new QLabel(this)),
    m_promptLabel(new QLabel(this)),
    m_clearButton(new QToolButton(this)),
    m_restartButton(new QToolButton(this)),
    m_stopButton(new QToolButton(this)),
    m_shellButton(new QToolButton(this)),
    m_process(new QProcess(this)),
    m_flushTimer(new QTimer(this)),
    m_terminal(new TerminalView(this)),
    m_pty(new PseudoTerminal(this)),
    m_historyIndex(-1),
    m_autoscroll(true),
    m_expectedStop(false),
    m_maxLines(Constants::Console::MaxBufferLines)
{
    // UI
    m_output->setObjectName(QStringLiteral("consoleOutput"));
    m_input->setObjectName(QStringLiteral("consoleInput"));
    m_toolbar->setObjectName(QStringLiteral("consoleToolbar"));
    m_inputFrame->setObjectName(QStringLiteral("consoleInputFrame"));
    m_sessionLabel->setObjectName(QStringLiteral("consoleSessionLabel"));
    m_stateLabel->setObjectName(QStringLiteral("consoleStateLabel"));
    m_promptLabel->setObjectName(QStringLiteral("consolePrompt"));
    m_clearButton->setObjectName(QStringLiteral("consoleClearButton"));
    m_restartButton->setObjectName(QStringLiteral("consoleRestartButton"));
    m_stopButton->setObjectName(QStringLiteral("consoleStopButton"));
    m_shellButton->setObjectName(QStringLiteral("consoleShellButton"));
    m_output->setReadOnly(true);
    m_output->setUndoRedoEnabled(false);
    m_output->setWordWrapMode(QTextOption::WordWrap);
    m_output->setFrameShape(QFrame::NoFrame);
    m_output->setContextMenuPolicy(Qt::DefaultContextMenu);
    // simple monospace font
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPixelSize(Constants::Fonts::ConsoleSize);
    m_output->setFont(f);
    m_input->setFont(f);
    m_input->setFrame(false);
    m_input->setClearButtonEnabled(true);
    m_input->setPlaceholderText(QStringLiteral("اكتب أمرًا ثم اضغط إدخال"));
    m_input->setAlignment(Qt::AlignRight);

    m_sessionLabel->setText(QStringLiteral("طرفية النظام"));
    m_stateLabel->setText(QStringLiteral("● جارٍ البدء"));
    m_stateLabel->setProperty("state", QStringLiteral("busy"));
    m_promptLabel->setText(QStringLiteral("❮"));
    m_promptLabel->setAlignment(Qt::AlignCenter);

    const auto configureToolButton = [](QToolButton *button,
                                        const QString &icon,
                                        const QString &toolTip) {
        button->setAutoRaise(true);
        button->setFixedSize(28, 26);
        button->setIcon(QIcon(icon));
        button->setIconSize(QSize(15, 15));
        button->setToolTip(toolTip);
        button->setCursor(Qt::PointingHandCursor);
    };
    configureToolButton(m_clearButton,
                        QStringLiteral(":/icons/resources/trash.svg"),
                        QStringLiteral("مسح الطرفية (Ctrl+L)"));
    configureToolButton(m_restartButton,
                        QStringLiteral(":/icons/resources/restart.svg"),
                        QStringLiteral("إعادة تشغيل طرفية النظام"));
    configureToolButton(m_stopButton,
                        QStringLiteral(":/icons/resources/stop.svg"),
                        QStringLiteral("إيقاف العملية الحالية"));

    auto *shellMenu = new QMenu(m_shellButton);
    shellMenu->addAction(QStringLiteral("طرفية النظام"), this, [this]() { setUseArbSh(false); });
    shellMenu->addAction(QStringLiteral("أربش"), this, [this]() { setUseArbSh(true); });
    m_shellButton->setMenu(shellMenu);
    m_shellButton->setPopupMode(QToolButton::InstantPopup);
    m_shellButton->setAutoRaise(true);
    m_shellButton->setCursor(Qt::PointingHandCursor);
    m_shellButton->setToolTip(QStringLiteral("اختيار الصدفة"));
    m_shellButton->setText(QStringLiteral("الصدفة"));

    setStyleSheet(QalamTheme::consoleStyleSheet());

    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0,0,0,0);
    lay->setSpacing(0);

    auto *toolbarLayout = new QHBoxLayout(m_toolbar);
    toolbarLayout->setContentsMargins(10, 2, 6, 2);
    toolbarLayout->setSpacing(6);
    // Keep the shell geometry explicit. The action buttons live on the left,
    // while the Arabic session identity and status form a group on the right.
    m_toolbar->setLayoutDirection(Qt::LeftToRight);
    toolbarLayout->setDirection(QBoxLayout::LeftToRight);
    toolbarLayout->addWidget(m_clearButton);
    toolbarLayout->addWidget(m_stopButton);
    toolbarLayout->addWidget(m_restartButton);
    toolbarLayout->addWidget(m_shellButton);
    toolbarLayout->addStretch(1);
    toolbarLayout->addWidget(m_stateLabel);
    toolbarLayout->addWidget(m_sessionLabel);

    auto *inputLayout = new QHBoxLayout(m_inputFrame);
    inputLayout->setContentsMargins(10, 3, 10, 3);
    inputLayout->setSpacing(8);
    // Use physical LTR geometry so the field always stretches first and the
    // prompt remains attached to its right edge. The input itself stays RTL.
    m_inputFrame->setLayoutDirection(Qt::LeftToRight);
    inputLayout->setDirection(QBoxLayout::LeftToRight);
    inputLayout->addWidget(m_input, 1);
    inputLayout->addWidget(m_promptLabel);

    lay->addWidget(m_toolbar);
    lay->addWidget(m_output);
    lay->addWidget(m_terminal, 1);
    lay->addWidget(m_inputFrame);
    m_terminal->setObjectName(QStringLiteral("consoleTerminal"));
    m_terminal->hide();
    setLayout(lay);

    setLayoutDirection(Qt::RightToLeft);
    m_input->setLayoutDirection(Qt::RightToLeft);
    setFocusProxy(m_input);

    QalamProcess::configureForEmbeddedConsole(m_process);

    connect(m_process, &QProcess::readyReadStandardOutput, this, &QalamConsole::processStdout);
    connect(m_process, &QProcess::readyReadStandardError, this, &QalamConsole::processStderr);
    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &QalamConsole::processFinished);
    connect(m_process, &QProcess::started, this, [this]() {
        setSessionState(shellTitle(),
                        QStringLiteral("● جاهزة"),
                        QStringLiteral("ready"));
        m_input->setPlaceholderText(QStringLiteral("اكتب أمرًا ثم اضغط إدخال"));
    });
    connect(m_process, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        setSessionState(shellTitle(),
                        QStringLiteral("● تعذر البدء"),
                        QStringLiteral("error"));
        appendPlainTextThreadSafe(
            QStringLiteral("تعذر تشغيل %1: %2\n").arg(shellTitle(), m_process->errorString()));
    });

    connect(m_terminal, &TerminalView::inputReady, m_pty, &PseudoTerminal::write);
    connect(m_terminal, &TerminalView::gridSizeChanged, m_pty, &PseudoTerminal::resize);
    connect(m_pty, &PseudoTerminal::outputReceived, m_terminal, &TerminalView::feed);
    connect(m_pty, &PseudoTerminal::finished, this, &QalamConsole::ptyFinished);

    connect(m_input, &QLineEdit::returnPressed, this, &QalamConsole::onInputReturn);
    connect(m_clearButton, &QToolButton::clicked, this, &QalamConsole::clear);
    connect(m_restartButton, &QToolButton::clicked, this, &QalamConsole::restartShell);
    connect(m_stopButton, &QToolButton::clicked, this, [this]() {
        stopCmd();
        setSessionState(shellTitle(),
                        QStringLiteral("● متوقفة"),
                        QStringLiteral("stopped"));
    });

    m_input->installEventFilter(this);

    m_flushTimer->setInterval(Constants::Timing::FlushInterval);
    connect(m_flushTimer, &QTimer::timeout, this, &QalamConsole::flushPending);
    m_flushTimer->start();
}

QalamConsole::~QalamConsole()
{
    stopCmd();
}

void QalamConsole::startCmd()
{
    if (m_process->state() != QProcess::NotRunning or m_pty->isRunning()) return;

    m_expectedStop = false;
    m_arbshActive = false;
    m_process->setWorkingDirectory(m_workingDirectory);
    if (Constants::settings().value(Constants::SettingsKeyConsoleShell).toString()
        == QStringLiteral("arbsh")) {
        const QString arbsh = findArbSh();
        if (arbsh.isEmpty()) {
            appendPlainTextThreadSafe(QStringLiteral(
                "لم يُعثر على أربش (arbsh) في PATH أو QALAM_ARBSH_PATH؛ تُستخدم طرفية النظام.\n"));
        } else {
            m_arbshActive = true;
        }
        if (m_arbshActive) {
            setSessionState(shellTitle(), QStringLiteral("● جارٍ البدء"), QStringLiteral("busy"));
            QProcessEnvironment env = ToolchainDiscovery::processEnvironment(
                QCoreApplication::applicationDirPath());
            if (PseudoTerminal::isSupported()) {
                // In a terminal ArbSh edits its own line (completion, history) and
                // writes Arabic shaped and in display order, which m_terminal draws as is.
                env.insert("TERM", "xterm-256color");
                // ArbSh before 0.9.3 relaunches itself in Windows Terminal unless it sees WT_SESSION;
                // this panel is the terminal it wants. shortcut: borrows WT's marker, drop it once
                // the kit pins ArbSh 0.9.3, which trusts any host that sets TERM.
                env.insert("WT_SESSION", QUuid::createUuid().toString(QUuid::WithoutBraces));
                showTerminal(not m_taskShown);
                if (m_pty->start(arbsh, {QStringLiteral("--interactive")}, m_workingDirectory,
                                 env, m_terminal->columns(), m_terminal->rows())) {
                    setSessionState(shellTitle(), QStringLiteral("● جاهزة"),
                                    QStringLiteral("ready"));
                    m_input->setPlaceholderText(QStringLiteral("اكتب أمرًا ثم اضغط إدخال"));
                } else {
                    setSessionState(shellTitle(), QStringLiteral("● تعذر البدء"),
                                    QStringLiteral("error"));
                    showTerminal(false);
                    appendPlainTextThreadSafe(QStringLiteral("تعذر تشغيل %1: %2\n")
                                                  .arg(shellTitle(), m_pty->errorString()));
                }
                return;
            }
            // Without a pseudo-terminal ArbSh writes logical-order text and the input row is its prompt.
            env.insert("TERM", "dumb");
            m_process->setProcessEnvironment(env);
            m_process->start(arbsh, {QStringLiteral("--interactive")});
            return;
        }
    }

    showTerminal(false);
    setSessionState(shellTitle(),
                    QStringLiteral("● جارٍ البدء"),
                    QStringLiteral("busy"));
    m_input->setPlaceholderText(QStringLiteral("اكتب أمرًا ثم اضغط إدخال"));

#if defined(Q_OS_WIN)
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("TERM", "dumb");
    m_process->setProcessEnvironment(env);
    // The input row is Qalam's visible prompt, so keep cmd.exe's native path
    // prompt quiet instead of duplicating it in the output viewport.
    m_process->start("cmd.exe", {"/Q", "/K",
                                  "chcp 65001 > nul & prompt $S"});
#elif defined(Q_OS_MACOS)
    QStringList args;
    args << "-i" << "-l"; // Interactive login shell
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PROMPT_EOL_MARK", ""); // Remove '%' mark from zsh
    m_process->setProcessEnvironment(env);
    m_process->start("zsh", args);
#elif defined(Q_OS_LINUX)
    QStringList args;
    args << "-i"; // Interactive mode
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("TERM", "dumb"); // Disable advanced terminal features
    env.insert("PS1", "\\u@\\h:\\w$ "); // Simple prompt
    m_process->setProcessEnvironment(env);
    m_process->start("/bin/bash", args);
#endif
}

void QalamConsole::stopCmd()
{
    if (m_pty->isRunning()) {
        m_expectedStop = true;
        m_pty->terminate();
        // Same grace as below; finished() arrives through the event loop.
#if defined(Q_OS_WIN)
        const int grace = 500;
#else
        const int grace = 8000;
#endif
        QDeadlineTimer deadline(grace);
        while (m_pty->isRunning() and not deadline.hasExpired()) {
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 20);
        }
        if (m_pty->isRunning()) {
            m_pty->kill();
            QDeadlineTimer killDeadline(200);
            while (m_pty->isRunning() and not killDeadline.hasExpired()) {
                QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 20);
            }
        }
    }
    if (m_process->state() != QProcess::NotRunning) {
        m_expectedStop = true;
        m_process->terminate();
        // On Linux terminate() sends SIGTERM and ArbSh ends the running command's process
        // group before exiting; on Windows killing it closes its Job Objects, which ends them.
#if defined(Q_OS_WIN)
        const int grace = 500;
#else
        const int grace = m_arbshActive ? 8000 : 500;
#endif
        if (!m_process->waitForFinished(grace)) {
            m_process->kill();
            m_process->waitForFinished(200);
        }
    }
}

void QalamConsole::clear()
{
    // shortcut: wipes only the view; ArbSh redraws its prompt at its next line, not at the top.
    if (m_terminal->isVisible()) m_terminal->feed(QByteArrayLiteral("\x1b[2J\x1b[3J\x1b[H"));
    m_output->clear();
    m_ansiRemainder.clear();
    m_ansiFormat = QTextCharFormat{};
    QMutexLocker locker(&m_pendingMutex);
    m_pending.clear();
}

void QalamConsole::setConsoleRTL()
{
    setLayoutDirection(Qt::RightToLeft);

    QTextOption opt = m_output->document()->defaultTextOption();
    // Let each paragraph choose its own bidi direction. Arabic diagnostics
    // stay RTL, while Windows paths and shell prompts remain readable LTR.
    opt.setTextDirection(Qt::LayoutDirectionAuto);
    opt.setAlignment(Qt::AlignRight);
    m_output->document()->setDefaultTextOption(opt);
}

void QalamConsole::beginTask(const QString &title)
{
    m_taskShown = true;
    showTerminal(false);
    setSessionState(title.trimmed().isEmpty() ? QStringLiteral("تشغيل البرنامج")
                                               : title.trimmed(),
                    QStringLiteral("● قيد التشغيل"),
                    QStringLiteral("busy"));
    m_input->setPlaceholderText(QStringLiteral("أدخل بيانات البرنامج ثم اضغط إدخال"));
    m_input->setFocus(Qt::OtherFocusReason);
}

void QalamConsole::appendPlainTextThreadSafe(const QString &text)
{
    if (text.isEmpty()) return;

    QMutexLocker locker(&m_pendingMutex);
    m_pending.append(text);
}

void QalamConsole::processStdout()
{
    QByteArray d = m_process->readAllStandardOutput();
    QString s = decodeProcessBytes(d);
    appendPlainTextThreadSafe(s);

}

void QalamConsole::processStderr()
{
    QByteArray d = m_process->readAllStandardError();
    QString s = decodeProcessBytes(d);
    appendPlainTextThreadSafe(s);
}

void QalamConsole::processFinished(int code, QProcess::ExitStatus status)
{
    if (m_expectedStop) {
        m_expectedStop = false;
        return;
    }

    const bool crashed = status == QProcess::CrashExit;
    setSessionState(shellTitle(),
                    crashed ? QStringLiteral("● توقفت بخطأ")
                            : QStringLiteral("● انتهت"),
                    crashed ? QStringLiteral("error")
                            : QStringLiteral("stopped"));
    appendPlainTextThreadSafe(
        QStringLiteral("\nانتهت %1 (رمز الخروج %2).\n").arg(shellTitle()).arg(code));
}

QString QalamConsole::shellTitle() const
{
    return m_arbshActive ? QStringLiteral("أربش") : QStringLiteral("طرفية النظام");
}

QString QalamConsole::findArbSh()
{
    const QString configured = qEnvironmentVariable("QALAM_ARBSH_PATH").trimmed();
    if (not configured.isEmpty()) {
        return QFileInfo(configured).isExecutable() ? configured : QString();
    }
    return QStandardPaths::findExecutable(QStringLiteral("arbsh"));
}

void QalamConsole::setWorkingDirectory(const QString &path)
{
    if (path == m_workingDirectory) return;
    m_workingDirectory = path;
    // A stopped shell means a build or run owns the panel; it restarts here when that ends.
    if (m_process->state() != QProcess::NotRunning or m_pty->isRunning()) restartShell();
}

void QalamConsole::setUseArbSh(bool useArbSh)
{
    Constants::settings().setValue(Constants::SettingsKeyConsoleShell,
                                   useArbSh ? QStringLiteral("arbsh") : QStringLiteral("system"));
    restartShell();
}

void QalamConsole::restartShell()
{
    stopCmd();
    m_taskShown = false;
    startCmd();
    focusProxy()->setFocus(Qt::ShortcutFocusReason);
}

void QalamConsole::showTerminal(bool shown)
{
    m_terminal->setVisible(shown);
    m_output->setVisible(not shown);
    m_inputFrame->setVisible(not shown);
    setFocusProxy(shown ? static_cast<QWidget *>(m_terminal) : m_input);
}

void QalamConsole::ptyFinished(int code)
{
    if (m_expectedStop) {
        m_expectedStop = false;
        return;
    }
    // The terminal keeps ArbSh's last screen; the state label says it ended.
    setSessionState(shellTitle(),
                    QStringLiteral("● انتهت (رمز الخروج %1)").arg(code),
                    QStringLiteral("stopped"));
}

void QalamConsole::setSessionState(const QString &title,
                                   const QString &status,
                                   const QString &state)
{
    m_sessionLabel->setText(title);
    m_stateLabel->setText(status);
    m_stateLabel->setProperty("state", state);
    m_stateLabel->style()->unpolish(m_stateLabel);
    m_stateLabel->style()->polish(m_stateLabel);
    m_stateLabel->update();
}

void QalamConsole::onInputReturn()
{
    QString cmd = m_input->text();
    if (m_pty->isRunning()) {
        // A task's log was on screen; the typed line goes to ArbSh and its terminal returns.
        m_taskShown = false;
        showTerminal(true);
        m_terminal->setFocus(Qt::OtherFocusReason);
        m_pty->write(cmd.toUtf8() + "\r");
        m_input->clear();
        return;
    }
    if (cmd.isEmpty()) {
        if (m_process->state() != QProcess::NotRunning) {
#if defined(Q_OS_WIN)
            m_process->write("\r\n");
#else
            m_process->write("\n");
#endif
        }
        return;
    }

    if (m_history.isEmpty() || m_history.last() != cmd) {
        m_history.append(cmd);
    }
    m_historyIndex = -1;

// echo the command locally (like terminal)
// appendPlainTextThreadSafe(cmd + "\n");
#if defined(Q_OS_WIN)
    appendPlainTextThreadSafe(cmd + "\n");
#else
    if (m_arbshActive) appendPlainTextThreadSafe(cmd + "\n");
#endif

    // send to process (CRLF on Windows)
#if defined(Q_OS_WIN)
    if (m_process->state() != QProcess::NotRunning) {
        m_process->write((cmd + "\r\n").toUtf8());
    }
#else
    if (m_process->state() != QProcess::NotRunning) {
        m_process->write((cmd + "\n").toUtf8());
    }
#endif

    emit commandEntered(cmd);
    m_input->clear();
}

void QalamConsole::flushPending()
{
    QString chunk;
    {
        QMutexLocker locker(&m_pendingMutex);
        if (m_pending.isEmpty()) return;
        chunk = std::move(m_pending);
        m_pending.clear();
    }

    appendAnsiText(chunk);

    const int excessBlocks = m_output->document()->blockCount() - m_maxLines;
    if (excessBlocks > 0) {
        QTextCursor trimCursor(m_output->document());
        trimCursor.movePosition(QTextCursor::Start);
        for (int i = 0; i < excessBlocks; ++i) {
            trimCursor.movePosition(QTextCursor::NextBlock, QTextCursor::KeepAnchor);
        }
        trimCursor.removeSelectedText();
        trimCursor.deleteChar();
    }

    if (m_autoscroll) {
        QScrollBar *sb = m_output->verticalScrollBar();
        sb->setValue(sb->maximum());
    }
}

void QalamConsole::appendAnsiText(const QString &text)
{
    const QString input = std::exchange(m_ansiRemainder, QString{}) + text;
    QTextCursor cursor(m_output->document());
    cursor.movePosition(QTextCursor::End);

    int plainStart = 0;
    int index = 0;
    while (index < input.size()) {
        if (input.at(index) != QChar(0x1b)) {
            ++index;
            continue;
        }

        if (index > plainStart) {
            cursor.insertText(input.mid(plainStart, index - plainStart), m_ansiFormat);
        }

        if (index + 1 >= input.size()) {
            m_ansiRemainder = input.mid(index);
            return;
        }

        if (input.at(index + 1) != QLatin1Char('[')) {
            ++index;
            plainStart = index;
            continue;
        }

        int sequenceEnd = index + 2;
        while (sequenceEnd < input.size()) {
            const ushort value = input.at(sequenceEnd).unicode();
            if (value >= 0x40 and value <= 0x7e) break;
            ++sequenceEnd;
        }

        if (sequenceEnd >= input.size()) {
            m_ansiRemainder = input.mid(index);
            return;
        }

        if (input.at(sequenceEnd) == QLatin1Char('m')) {
            applySgr(input.mid(index + 2, sequenceEnd - index - 2));
        }
        index = sequenceEnd + 1;
        plainStart = index;
    }

    if (plainStart < input.size()) {
        cursor.insertText(input.mid(plainStart), m_ansiFormat);
    }
}

void QalamConsole::applySgr(const QString &parameters)
{
    const QStringList parts = parameters.isEmpty()
        ? QStringList{QStringLiteral("0")}
        : parameters.split(QLatin1Char(';'), Qt::KeepEmptyParts);

    for (int index = 0; index < parts.size(); ++index) {
        bool ok = false;
        const int code = parts.at(index).isEmpty() ? 0 : parts.at(index).toInt(&ok);
        if (not ok and not parts.at(index).isEmpty()) continue;

        if (code == 0) {
            m_ansiFormat = QTextCharFormat{};
        } else if (code == 1) {
            m_ansiFormat.setFontWeight(QFont::Bold);
        } else if (code == 3) {
            m_ansiFormat.setFontItalic(true);
        } else if (code == 4) {
            m_ansiFormat.setFontUnderline(true);
        } else if (code == 22) {
            m_ansiFormat.setFontWeight(QFont::Normal);
        } else if (code == 23) {
            m_ansiFormat.setFontItalic(false);
        } else if (code == 24) {
            m_ansiFormat.setFontUnderline(false);
        } else if (code >= 30 and code <= 37) {
            m_ansiFormat.setForeground(ansiBaseColor(code - 30));
        } else if (code == 39) {
            m_ansiFormat.clearForeground();
        } else if (code >= 40 and code <= 47) {
            m_ansiFormat.setBackground(ansiBaseColor(code - 40));
        } else if (code == 49) {
            m_ansiFormat.clearBackground();
        } else if (code >= 90 and code <= 97) {
            m_ansiFormat.setForeground(ansiBaseColor(code - 90 + 8));
        } else if (code >= 100 and code <= 107) {
            m_ansiFormat.setBackground(ansiBaseColor(code - 100 + 8));
        } else if ((code == 38 or code == 48) and index + 1 < parts.size()) {
            const bool foreground = code == 38;
            bool modeOk = false;
            const int mode = parts.at(++index).toInt(&modeOk);
            QColor color;

            if (modeOk and mode == 5 and index + 1 < parts.size()) {
                bool colorOk = false;
                const int colorIndex = parts.at(++index).toInt(&colorOk);
                if (colorOk and colorIndex >= 0 and colorIndex <= 255) {
                    color = ansi256Color(colorIndex);
                }
            } else if (modeOk and mode == 2 and index + 3 < parts.size()) {
                bool redOk = false;
                bool greenOk = false;
                bool blueOk = false;
                const int red = parts.at(++index).toInt(&redOk);
                const int green = parts.at(++index).toInt(&greenOk);
                const int blue = parts.at(++index).toInt(&blueOk);
                if (redOk and greenOk and blueOk
                    and red >= 0 and red <= 255
                    and green >= 0 and green <= 255
                    and blue >= 0 and blue <= 255) {
                    color = QColor(red, green, blue);
                }
            }

            if (color.isValid()) {
                if (foreground) m_ansiFormat.setForeground(color);
                else m_ansiFormat.setBackground(color);
            }
        }
    }
}

bool QalamConsole::eventFilter(QObject *obj, QEvent *ev)
{
    if (obj == m_input && ev->type() == QEvent::KeyPress) {
        QKeyEvent *ke = static_cast<QKeyEvent*>(ev);
        if (ke->key() == Qt::Key_Up) {
            if (m_history.isEmpty()) return true;
            if (m_historyIndex == -1) m_historyIndex = m_history.size() - 1;
            else m_historyIndex = qMax(0, m_historyIndex - 1);
            m_input->setText(m_history[m_historyIndex]);
            return true;
        } else if (ke->key() == Qt::Key_Down) {
            if (m_history.isEmpty()) return true;
            if (m_historyIndex == -1) return true;
            if (m_historyIndex >= m_history.size() - 1) {
                m_historyIndex = -1;
                m_input->clear();
            } else {
                ++m_historyIndex;
                m_input->setText(m_history[m_historyIndex]);
            }
            return true;
        } else if (ke->matches(QKeySequence::Copy)) {
            return QWidget::eventFilter(obj, ev);
        } else if (ke->key() == Qt::Key_C && (ke->modifiers() & Qt::ControlModifier)) {
            return false;
        } else if (ke->key() == Qt::Key_L && (ke->modifiers() & Qt::ControlModifier)) {
            clear();
            return true;
        } else if (ke->key() == Qt::Key_Tab) {
            return true;
        }
    }
    return QWidget::eventFilter(obj, ev);
}
