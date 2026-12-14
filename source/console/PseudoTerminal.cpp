#include "PseudoTerminal.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#if defined(Q_OS_WIN)
#include <QWinEventNotifier>
#include <qt_windows.h>
#include <thread>
#include <vector>
#else
#include <QSocketNotifier>
#include <QTimer>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <vector>
#if defined(Q_OS_MACOS)
#include <util.h>
#else
#include <pty.h>
#endif
#endif

namespace {

QString resolveProgram(const QString &program, const QProcessEnvironment &environment)
{
    if (program.contains(QLatin1Char('/')) or program.contains(QLatin1Char('\\'))) {
        const QFileInfo info(program);
        return info.isFile() ? info.absoluteFilePath() : QString();
    }
    const QProcessEnvironment effective = environment.isEmpty()
        ? QProcessEnvironment::systemEnvironment() : environment;
    const QStringList paths = effective.value(QStringLiteral("PATH"))
        .split(QDir::listSeparator(), Qt::SkipEmptyParts);
    return QStandardPaths::findExecutable(program, paths);
}

int clampSize(int value)
{
    return qBound(1, value, 32767);
}

} // namespace

#if defined(Q_OS_WIN)

namespace {

// Loaded at run time so the build does not depend on the SDK declaring ConPTY.
using CreatePseudoConsoleFn = HRESULT(WINAPI *)(COORD, HANDLE, HANDLE, DWORD, void **);
using ResizePseudoConsoleFn = HRESULT(WINAPI *)(void *, COORD);
using ClosePseudoConsoleFn = void(WINAPI *)(void *);
constexpr DWORD_PTR PseudoConsoleAttribute = 0x00020016;

struct ConPtyApi {
    CreatePseudoConsoleFn create{};
    ResizePseudoConsoleFn resize{};
    ClosePseudoConsoleFn close{};
};

const ConPtyApi &conPty()
{
    static const ConPtyApi api = [] {
        ConPtyApi loaded;
        if (HMODULE kernel = GetModuleHandleW(L"kernel32.dll")) {
            loaded.create = reinterpret_cast<CreatePseudoConsoleFn>(
                reinterpret_cast<void *>(GetProcAddress(kernel, "CreatePseudoConsole")));
            loaded.resize = reinterpret_cast<ResizePseudoConsoleFn>(
                reinterpret_cast<void *>(GetProcAddress(kernel, "ResizePseudoConsole")));
            loaded.close = reinterpret_cast<ClosePseudoConsoleFn>(
                reinterpret_cast<void *>(GetProcAddress(kernel, "ClosePseudoConsole")));
        }
        return loaded;
    }();
    return api;
}

// The quoting CommandLineToArgvW and the C runtime undo.
QString quoteArgument(const QString &argument)
{
    if (not argument.isEmpty() and not argument.contains(QLatin1Char(' '))
        and not argument.contains(QLatin1Char('\t')) and not argument.contains(QLatin1Char('"'))) {
        return argument;
    }
    QString quoted = QStringLiteral("\"");
    int backslashes = 0;
    for (const QChar c : argument) {
        if (c == QLatin1Char('\\')) {
            ++backslashes;
            continue;
        }
        if (c == QLatin1Char('"')) {
            quoted += QString(backslashes * 2 + 1, QLatin1Char('\\'));
        } else {
            quoted += QString(backslashes, QLatin1Char('\\'));
        }
        quoted += c;
        backslashes = 0;
    }
    quoted += QString(backslashes * 2, QLatin1Char('\\'));
    quoted += QLatin1Char('"');
    return quoted;
}

void closeHandle(HANDLE &handle)
{
    if (handle and handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    handle = nullptr;
}

// Programs in the console then write UTF-8, which is what the host decodes.
void selectUtf8CodePage(LPPROC_THREAD_ATTRIBUTE_LIST attributes)
{
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
                             OPEN_EXISTING, 0, nullptr);
    if (nul == INVALID_HANDLE_VALUE) return;

    wchar_t systemDirectory[MAX_PATH]{};
    GetSystemDirectoryW(systemDirectory, MAX_PATH);
    std::wstring commandLine = L"\"" + std::wstring(systemDirectory) + L"\\chcp.com\" 65001";

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = nul;
    startup.StartupInfo.hStdOutput = nul;
    startup.StartupInfo.hStdError = nul;
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION helper{};
    if (CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE,
                       EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                       &startup.StartupInfo, &helper)) {
        WaitForSingleObject(helper.hProcess, 5000);
        CloseHandle(helper.hThread);
        CloseHandle(helper.hProcess);
    }
    CloseHandle(nul);
}

} // namespace

struct PseudoTerminal::Private {
    PseudoTerminal *q{};
    QString error{};
    int columns{80};
    int rows{24};
    bool running{};
    bool processExited{};
    bool outputClosed{};
    int exitCode{};
    HANDLE input{};
    HANDLE output{};
    HANDLE process{};
    DWORD processId{};
    void *console{};
    QWinEventNotifier *exitNotifier{};
    std::thread reader{};

    void closeConsole()
    {
        if (console) {
            // Ends the console's clients and, once drained, the output pipe.
            conPty().close(console);
            console = nullptr;
        }
    }

    void onProcessExited()
    {
        DWORD code = 0;
        GetExitCodeProcess(process, &code);
        exitCode = static_cast<int>(code);
        processExited = true;
        if (exitNotifier) exitNotifier->setEnabled(false);
        closeConsole();
        finishIfDone();
    }

    void onOutputClosed()
    {
        outputClosed = true;
        finishIfDone();
    }

    void finishIfDone()
    {
        if (not running or not processExited or not outputClosed) return;
        running = false;
        if (reader.joinable()) reader.join();
        closeHandle(input);
        closeHandle(output);
        closeHandle(process);
        emit q->finished(exitCode);
    }

    void shutDown()
    {
        if (process and not processExited) TerminateProcess(process, 1);
        closeConsole();
        if (output) CancelIoEx(output, nullptr);
        if (reader.joinable()) reader.join();
        closeHandle(input);
        closeHandle(output);
        closeHandle(process);
        running = false;
    }
};

bool PseudoTerminal::isSupported()
{
    const ConPtyApi &api = conPty();
    return api.create and api.resize and api.close;
}

bool PseudoTerminal::start(const QString &program, const QStringList &arguments,
                           const QString &workingDirectory,
                           const QProcessEnvironment &environment, int columns, int rows)
{
    if (d->running) {
        d->error = tr("الطرفية الزائفة تشغّل برنامجًا بالفعل.");
        return false;
    }
    if (not isSupported()) {
        d->error = tr("تحتاج الطرفية الزائفة إلى Windows 10 الإصدار 1809 أو أحدث.");
        return false;
    }
    const QString path = resolveProgram(program, environment);
    if (path.isEmpty()) {
        d->error = tr("لم يُعثر على البرنامج: %1").arg(program);
        return false;
    }

    d->columns = clampSize(columns);
    d->rows = clampSize(rows);
    d->processExited = false;
    d->outputClosed = false;
    d->exitCode = 0;

    HANDLE inputRead{}, inputWrite{}, outputRead{}, outputWrite{};
    if (not CreatePipe(&inputRead, &inputWrite, nullptr, 0)) {
        d->error = tr("تعذر إنشاء أنابيب الطرفية الزائفة.");
        return false;
    }
    if (not CreatePipe(&outputRead, &outputWrite, nullptr, 0)) {
        closeHandle(inputRead);
        closeHandle(inputWrite);
        d->error = tr("تعذر إنشاء أنابيب الطرفية الزائفة.");
        return false;
    }

    const COORD size{static_cast<SHORT>(d->columns), static_cast<SHORT>(d->rows)};
    if (FAILED(conPty().create(size, inputRead, outputWrite, 0, &d->console))) {
        d->console = nullptr;
        closeHandle(inputRead);
        closeHandle(inputWrite);
        closeHandle(outputRead);
        closeHandle(outputWrite);
        d->error = tr("تعذر إنشاء الطرفية الزائفة ConPTY.");
        return false;
    }

    SIZE_T attributeSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
    std::vector<char> attributeBuffer(attributeSize);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeBuffer.data());
    InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize);
    UpdateProcThreadAttribute(attributes, 0, PseudoConsoleAttribute, d->console,
                              sizeof(void *), nullptr, nullptr);

    selectUtf8CodePage(attributes);

    QString commandLine = quoteArgument(QDir::toNativeSeparators(path));
    for (const QString &argument : arguments) {
        commandLine += QLatin1Char(' ') + quoteArgument(argument);
    }
    std::wstring commandLineBuffer = commandLine.toStdWString();

    std::wstring environmentBlock;
    if (not environment.isEmpty()) {
        for (const QString &entry : environment.toStringList()) {
            environmentBlock += entry.toStdWString();
            environmentBlock.push_back(L'\0');
        }
        environmentBlock.push_back(L'\0');
    }
    const std::wstring directory = QDir::toNativeSeparators(workingDirectory).toStdWString();

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    // Empty standard handles keep the host's own redirected ones away from the program.
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION information{};
    const BOOL created = CreateProcessW(
        nullptr, commandLineBuffer.data(), nullptr, nullptr, FALSE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
        environmentBlock.empty() ? nullptr : environmentBlock.data(),
        workingDirectory.isEmpty() ? nullptr : directory.c_str(),
        &startup.StartupInfo, &information);
    DeleteProcThreadAttributeList(attributes);
    // The console holds its own copies of these ends.
    closeHandle(inputRead);
    closeHandle(outputWrite);
    if (not created) {
        d->closeConsole();
        closeHandle(inputWrite);
        closeHandle(outputRead);
        d->error = tr("تعذر تشغيل البرنامج: %1").arg(program);
        return false;
    }
    CloseHandle(information.hThread);

    d->input = inputWrite;
    d->output = outputRead;
    d->process = information.hProcess;
    d->processId = information.dwProcessId;
    d->running = true;
    d->error.clear();

    delete d->exitNotifier;
    d->exitNotifier = new QWinEventNotifier(d->process, this);
    connect(d->exitNotifier, &QWinEventNotifier::activated, this,
            [this]() { d->onProcessExited(); });

    d->reader = std::thread([this, output = d->output]() {
        char buffer[8192];
        DWORD count = 0;
        while (ReadFile(output, buffer, sizeof(buffer), &count, nullptr) and count > 0) {
            const QByteArray chunk(buffer, static_cast<qsizetype>(count));
            QMetaObject::invokeMethod(this, [this, chunk]() { emit outputReceived(chunk); },
                                      Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(this, [this]() { d->onOutputClosed(); }, Qt::QueuedConnection);
    });
    return true;
}

qint64 PseudoTerminal::processId() const
{
    return d->running ? static_cast<qint64>(d->processId) : 0;
}

void PseudoTerminal::write(const QByteArray &data)
{
    if (not d->running or not d->input) return;
    // shortcut: a blocking write; a program that stops reading input stalls the caller
    // once the pipe buffer fills. Move to an overlapped write if that ever shows up.
    qsizetype offset = 0;
    while (offset < data.size()) {
        DWORD written = 0;
        if (not WriteFile(d->input, data.constData() + offset,
                          static_cast<DWORD>(data.size() - offset), &written, nullptr)) {
            return;
        }
        offset += written;
    }
}

void PseudoTerminal::resize(int columns, int rows)
{
    if (not d->console) return;
    const COORD size{static_cast<SHORT>(clampSize(columns)), static_cast<SHORT>(clampSize(rows))};
    if (SUCCEEDED(conPty().resize(d->console, size))) {
        d->columns = size.X;
        d->rows = size.Y;
    }
}

void PseudoTerminal::terminate()
{
    if (d->running and not d->processExited) TerminateProcess(d->process, 1);
}

void PseudoTerminal::kill()
{
    terminate();
}

#else

struct PseudoTerminal::Private {
    PseudoTerminal *q{};
    QString error{};
    int columns{80};
    int rows{24};
    bool running{};
    int master{-1};
    pid_t pid{-1};
    int exitCode{};
    QByteArray pending{};
    QSocketNotifier *readNotifier{};
    QSocketNotifier *writeNotifier{};
    QTimer *reapTimer{};

    void readAvailable()
    {
        char buffer[8192];
        for (;;) {
            const ssize_t count = ::read(master, buffer, sizeof(buffer));
            if (count > 0) {
                emit q->outputReceived(QByteArray(buffer, static_cast<qsizetype>(count)));
                continue;
            }
            if (count < 0 and errno == EINTR) continue;
            if (count < 0 and errno == EAGAIN) return;
            // EIO once the last process holding the terminal has closed it.
            if (readNotifier) readNotifier->setEnabled(false);
            return;
        }
    }

    void flushPending()
    {
        while (not pending.isEmpty()) {
            const ssize_t count = ::write(master, pending.constData(),
                                          static_cast<size_t>(pending.size()));
            if (count > 0) {
                pending.remove(0, count);
                continue;
            }
            if (count < 0 and errno == EINTR) continue;
            if (count < 0 and errno == EAGAIN) break;
            pending.clear();
        }
        if (writeNotifier) writeNotifier->setEnabled(not pending.isEmpty());
    }

    void reap()
    {
        int status = 0;
        const pid_t result = ::waitpid(pid, &status, WNOHANG);
        if (result != pid) return;
        reapTimer->stop();
        exitCode = WIFEXITED(status) ? WEXITSTATUS(status)
                 : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
        // Whatever the program wrote before it exited is still in the terminal.
        readAvailable();
        closeMaster();
        running = false;
        pid = -1;
        emit q->finished(exitCode);
    }

    void closeMaster()
    {
        delete readNotifier;
        readNotifier = nullptr;
        delete writeNotifier;
        writeNotifier = nullptr;
        pending.clear();
        if (master >= 0) ::close(master);
        master = -1;
    }

    void shutDown()
    {
        if (running and pid > 0) {
            ::kill(-pid, SIGKILL);
            ::waitpid(pid, nullptr, 0);
        }
        closeMaster();
        running = false;
        pid = -1;
    }
};

bool PseudoTerminal::isSupported()
{
    return true;
}

bool PseudoTerminal::start(const QString &program, const QStringList &arguments,
                           const QString &workingDirectory,
                           const QProcessEnvironment &environment, int columns, int rows)
{
    if (d->running) {
        d->error = tr("الطرفية الزائفة تشغّل برنامجًا بالفعل.");
        return false;
    }
    const QString path = resolveProgram(program, environment);
    if (path.isEmpty()) {
        d->error = tr("لم يُعثر على البرنامج: %1").arg(program);
        return false;
    }

    d->columns = clampSize(columns);
    d->rows = clampSize(rows);

    // Everything the child needs is prepared before fork: after it, only
    // async-signal-safe calls until exec.
    QList<QByteArray> argumentBytes{QFile::encodeName(path)};
    for (const QString &argument : arguments) argumentBytes << argument.toUtf8();
    std::vector<char *> argv;
    for (QByteArray &argument : argumentBytes) argv.push_back(argument.data());
    argv.push_back(nullptr);

    const QStringList environmentEntries = (environment.isEmpty()
        ? QProcessEnvironment::systemEnvironment() : environment).toStringList();
    QList<QByteArray> environmentBytes;
    for (const QString &entry : environmentEntries) environmentBytes << entry.toUtf8();
    std::vector<char *> envp;
    for (QByteArray &entry : environmentBytes) envp.push_back(entry.data());
    envp.push_back(nullptr);

    const QByteArray directory = QFile::encodeName(workingDirectory);

    struct winsize size{};
    size.ws_col = static_cast<unsigned short>(d->columns);
    size.ws_row = static_cast<unsigned short>(d->rows);
    int master = -1;
    const pid_t pid = ::forkpty(&master, nullptr, nullptr, &size);
    if (pid < 0) {
        d->error = tr("تعذر إنشاء الطرفية الزائفة.");
        return false;
    }
    if (pid == 0) {
        // The child is the session leader; the terminal is its controlling one.
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        for (const int signal : {SIGPIPE, SIGINT, SIGQUIT, SIGTERM, SIGCHLD, SIGHUP}) {
            ::signal(signal, SIG_DFL);
        }
        if (not directory.isEmpty() and ::chdir(directory.constData()) != 0) ::_exit(127);
        ::execve(argv[0], argv.data(), envp.data());
        ::_exit(127);
    }

    ::fcntl(master, F_SETFL, ::fcntl(master, F_GETFL) | O_NONBLOCK);
    ::fcntl(master, F_SETFD, FD_CLOEXEC);
    d->master = master;
    d->pid = pid;
    d->running = true;
    d->exitCode = 0;
    d->error.clear();

    d->readNotifier = new QSocketNotifier(master, QSocketNotifier::Read, this);
    connect(d->readNotifier, &QSocketNotifier::activated, this, [this]() { d->readAvailable(); });
    d->writeNotifier = new QSocketNotifier(master, QSocketNotifier::Write, this);
    d->writeNotifier->setEnabled(false);
    connect(d->writeNotifier, &QSocketNotifier::activated, this, [this]() { d->flushPending(); });
    if (not d->reapTimer) {
        d->reapTimer = new QTimer(this);
        d->reapTimer->setInterval(50);
        connect(d->reapTimer, &QTimer::timeout, this, [this]() { d->reap(); });
    }
    d->reapTimer->start();
    return true;
}

qint64 PseudoTerminal::processId() const
{
    return d->running ? static_cast<qint64>(d->pid) : 0;
}

void PseudoTerminal::write(const QByteArray &data)
{
    if (not d->running or d->master < 0) return;
    d->pending += data;
    d->flushPending();
}

void PseudoTerminal::resize(int columns, int rows)
{
    if (d->master < 0) return;
    struct winsize size{};
    size.ws_col = static_cast<unsigned short>(clampSize(columns));
    size.ws_row = static_cast<unsigned short>(clampSize(rows));
    // The kernel sends SIGWINCH to the terminal's foreground process group.
    if (::ioctl(d->master, TIOCSWINSZ, &size) == 0) {
        d->columns = size.ws_col;
        d->rows = size.ws_row;
    }
}

void PseudoTerminal::terminate()
{
    if (d->running and d->pid > 0) ::kill(-d->pid, SIGTERM);
}

void PseudoTerminal::kill()
{
    if (d->running and d->pid > 0) ::kill(-d->pid, SIGKILL);
}

#endif

PseudoTerminal::PseudoTerminal(QObject *parent)
    : QObject(parent)
    , d(std::make_unique<Private>())
{
    d->q = this;
}

PseudoTerminal::~PseudoTerminal()
{
    d->shutDown();
}

bool PseudoTerminal::isRunning() const
{
    return d->running;
}

QString PseudoTerminal::errorString() const
{
    return d->error;
}

int PseudoTerminal::columns() const
{
    return d->columns;
}

int PseudoTerminal::rows() const
{
    return d->rows;
}
