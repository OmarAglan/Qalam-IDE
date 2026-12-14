#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <memory>

// Runs one program inside a pseudo-terminal: ConPTY on Windows, a POSIX PTY
// elsewhere. The program sees a real terminal of the given size, so line
// editing, completion, and full-screen programs work; the host gets the raw
// terminal output (UTF-8 with VT sequences) and sends keys and resizes back.
class PseudoTerminal : public QObject
{
    Q_OBJECT
public:
    explicit PseudoTerminal(QObject *parent = nullptr);
    ~PseudoTerminal() override;

    // ConPTY needs Windows 10 1809; POSIX PTYs are always available.
    static bool isSupported();

    // A bare program name is looked up on the PATH of `environment`.
    bool start(const QString &program, const QStringList &arguments,
               const QString &workingDirectory, const QProcessEnvironment &environment,
               int columns, int rows);
    bool isRunning() const;
    qint64 processId() const;
    QString errorString() const;
    int columns() const;
    int rows() const;

    // Bytes as a terminal would send them: Enter is "\r", Ctrl+C is "\x03".
    void write(const QByteArray &data);
    void resize(int columns, int rows);
    // Asks the program to end (SIGTERM to its process group; on Windows the
    // process is ended outright). finished() follows.
    void terminate();
    void kill();

signals:
    void outputReceived(const QByteArray &data);
    // After the last output; 128 + signal for a program a signal ended.
    void finished(int exitCode);

private:
    struct Private;
    std::unique_ptr<Private> d;
};
