// Reports what a program sees inside PseudoTerminal: whether its standard
// streams are a terminal, the terminal size, and its argument, environment,
// and folder. Then it answers lines typed into the terminal:
//   size | cwd | echo <text> | exit <code>
// Output never contains spaces (they become '_'): ConPTY may redraw a run
// of spaces as a cursor move, and the tests look for unbroken tokens.

#include <cstdlib>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#else
#include <cstdio>
#include <iostream>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace {

std::string withoutSpaces(std::string text)
{
    for (char &c : text) {
        if (c == ' ') c = '_';
    }
    return text;
}

#if defined(_WIN32)

std::string toUtf8(const std::wstring &text)
{
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(),
                        size, nullptr, nullptr);
    return result;
}

std::wstring fromUtf8(const std::string &text)
{
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0);
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(),
                        size);
    return result;
}

void writeLine(const std::string &line)
{
    const std::wstring wide = fromUtf8(line) + L"\r\n";
    DWORD written = 0;
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), wide.data(), static_cast<DWORD>(wide.size()),
                  &written, nullptr);
}

bool readLine(std::string &line)
{
    std::wstring wide;
    wchar_t buffer[512];
    for (;;) {
        DWORD count = 0;
        if (not ReadConsoleW(GetStdHandle(STD_INPUT_HANDLE), buffer, 512, &count, nullptr)
            or count == 0) {
            return false;
        }
        wide.append(buffer, count);
        if (wide.find(L'\n') != std::wstring::npos) break;
    }
    while (not wide.empty() and (wide.back() == L'\n' or wide.back() == L'\r')) wide.pop_back();
    line = toUtf8(wide);
    return true;
}

bool isTerminal()
{
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode)
        and GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode);
}

std::string terminalSize()
{
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (not GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) return "none";
    return std::to_string(info.srWindow.Right - info.srWindow.Left + 1) + "x"
        + std::to_string(info.srWindow.Bottom - info.srWindow.Top + 1);
}

std::string firstArgument()
{
    int count = 0;
    LPWSTR *arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    std::string first = count > 1 ? toUtf8(arguments[1]) : std::string();
    LocalFree(arguments);
    return first;
}

std::string probeVariable()
{
    wchar_t buffer[1024]{};
    const DWORD size = GetEnvironmentVariableW(L"QALAM_PTY_PROBE", buffer, 1024);
    return size > 0 and size < 1024 ? toUtf8(buffer) : std::string();
}

std::string currentDirectory()
{
    wchar_t buffer[MAX_PATH * 4]{};
    GetCurrentDirectoryW(MAX_PATH * 4, buffer);
    return toUtf8(buffer);
}

#else

std::string firstArgumentValue;

void writeLine(const std::string &line)
{
    std::fputs((line + "\n").c_str(), stdout);
    std::fflush(stdout);
}

bool readLine(std::string &line)
{
    if (not std::getline(std::cin, line)) return false;
    while (not line.empty() and (line.back() == '\r' or line.back() == '\n')) line.pop_back();
    return true;
}

bool isTerminal()
{
    return isatty(STDIN_FILENO) and isatty(STDOUT_FILENO);
}

std::string terminalSize()
{
    struct winsize size{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) != 0) return "none";
    return std::to_string(size.ws_col) + "x" + std::to_string(size.ws_row);
}

std::string firstArgument()
{
    return firstArgumentValue;
}

std::string probeVariable()
{
    const char *value = std::getenv("QALAM_PTY_PROBE");
    return value ? value : "";
}

std::string currentDirectory()
{
    char buffer[4096]{};
    return getcwd(buffer, sizeof(buffer)) ? buffer : "";
}

#endif

} // namespace

int main(int argc, char **argv)
{
#if !defined(_WIN32)
    if (argc > 1) firstArgumentValue = argv[1];
#else
    (void)argc;
    (void)argv;
#endif
    writeLine("probe|tty=" + std::string(isTerminal() ? "1" : "0") + "|size=" + terminalSize()
              + "|arg=" + withoutSpaces(firstArgument()) + "|env=" + withoutSpaces(probeVariable())
              + "|");

    std::string line;
    while (readLine(line)) {
        if (line == "size") {
            writeLine("size=" + terminalSize() + "|");
        } else if (line == "cwd") {
            writeLine("cwd=" + withoutSpaces(currentDirectory()) + "|");
        } else if (line.rfind("echo ", 0) == 0) {
            writeLine("echoed:" + withoutSpaces(line.substr(5)) + "|");
        } else if (line.rfind("exit ", 0) == 0) {
            return std::atoi(line.c_str() + 5);
        }
    }
    return 0;
}
