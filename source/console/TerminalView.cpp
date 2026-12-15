#include "TerminalView.h"
#include "Constants.h"

#include <QClipboard>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <string>

namespace {

constexpr int ScrollbackLimit = 5000;
constexpr uint32_t ContinuationCell = 0xFFFFFFFF;

VTermModifier modifiersOf(Qt::KeyboardModifiers modifiers)
{
    int result = VTERM_MOD_NONE;
    if (modifiers & Qt::ShiftModifier) result |= VTERM_MOD_SHIFT;
    if (modifiers & Qt::AltModifier) result |= VTERM_MOD_ALT;
    if (modifiers & Qt::ControlModifier) result |= VTERM_MOD_CTRL;
    return static_cast<VTermModifier>(result);
}

VTermKey terminalKey(int key)
{
    switch (key) {
    case Qt::Key_Return: return VTERM_KEY_ENTER;
    case Qt::Key_Enter: return VTERM_KEY_KP_ENTER;
    case Qt::Key_Tab:
    case Qt::Key_Backtab: return VTERM_KEY_TAB;
    case Qt::Key_Backspace: return VTERM_KEY_BACKSPACE;
    case Qt::Key_Escape: return VTERM_KEY_ESCAPE;
    case Qt::Key_Up: return VTERM_KEY_UP;
    case Qt::Key_Down: return VTERM_KEY_DOWN;
    case Qt::Key_Left: return VTERM_KEY_LEFT;
    case Qt::Key_Right: return VTERM_KEY_RIGHT;
    case Qt::Key_Insert: return VTERM_KEY_INS;
    case Qt::Key_Delete: return VTERM_KEY_DEL;
    case Qt::Key_Home: return VTERM_KEY_HOME;
    case Qt::Key_End: return VTERM_KEY_END;
    case Qt::Key_PageUp: return VTERM_KEY_PAGEUP;
    case Qt::Key_PageDown: return VTERM_KEY_PAGEDOWN;
    default: break;
    }
    if (key >= Qt::Key_F1 and key <= Qt::Key_F12) {
        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(key - Qt::Key_F1 + 1));
    }
    return VTERM_KEY_NONE;
}

// Control keys a shell needs even where Qalam binds the same keys to actions.
bool isShellControlKey(const QKeyEvent *event)
{
    if (event->modifiers() != Qt::ControlModifier) return false;
    switch (event->key()) {
    case Qt::Key_C: case Qt::Key_D: case Qt::Key_Z: case Qt::Key_L:
    case Qt::Key_A: case Qt::Key_E: case Qt::Key_K: case Qt::Key_U:
    case Qt::Key_W: case Qt::Key_R: case Qt::Key_Backslash:
        return true;
    default:
        return false;
    }
}

bool isRightToLeft(char32_t c)
{
    const QChar::Direction direction = QChar::direction(c);
    return direction == QChar::DirR or direction == QChar::DirAL;
}

bool isLeftToRightOrNumber(char32_t c)
{
    const QChar::Direction direction = QChar::direction(c);
    return direction == QChar::DirL or direction == QChar::DirEN or direction == QChar::DirAN;
}

// A row holding Arabic as ArbSh draws it (shaped, brackets mirrored, display order) back to the
// text it printed: undoes the runs (Arabic, Latin words, numbers). Some rows come from more than one
// text (ملف 12 abc and ملف abc 12 draw alike), so this returns one of them; ArbSh's
// eco-arabic-text-corpus-v1 clipboard cases list those texts and test_terminal_view checks them.
QString logicalText(const QString &row)
{
    std::u32string text = row.trimmed().toStdU32String();
    if (std::none_of(text.cbegin(), text.cend(), isRightToLeft)) return row;
    std::reverse(text.begin(), text.end());
    for (size_t i = 0; i < text.size();) {
        size_t base = i;
        while (base < text.size() and QChar::category(text[base]) == QChar::Mark_NonSpacing) ++base;
        if (base == text.size()) break;
        if (not isLeftToRightOrNumber(text[base])) {
            // Displayed, an Arabic mark follows its letter; reversed, it comes before it.
            std::rotate(text.begin() + i, text.begin() + base, text.begin() + base + 1);
            text[i] = QChar::mirroredChar(text[i]);
            i = base + 1;
            continue;
        }
        // Latin words and numbers were drawn left to right inside the row; turn them back.
        size_t spanEnd = base;
        while (spanEnd < text.size() and not isRightToLeft(text[spanEnd])) ++spanEnd;
        const bool latin = std::any_of(text.begin() + base, text.begin() + spanEnd,
                                       [](char32_t c) { return QChar::direction(c) == QChar::DirL; });
        size_t last = base;
        for (size_t j = base; j < spanEnd and (latin or not QChar::isSpace(text[j])); ++j) {
            if (isLeftToRightOrNumber(text[j])) last = j;
        }
        std::reverse(text.begin() + i, text.begin() + last + 1);
        i = last + 1;
    }
    QString logical;
    for (const QChar c : QString::fromStdU32String(text)) {
        const char16_t u = c.unicode();
        const bool presentationForm = (u >= 0xFB50 and u <= 0xFDFF) or (u >= 0xFE70 and u <= 0xFEFE);
        logical += presentationForm ? QString(c).normalized(QString::NormalizationForm_KC) : QString(c);
    }
    return logical;
}

} // namespace

struct TerminalViewCallbacks {
    static TerminalView *view(void *user) { return static_cast<TerminalView *>(user); }

    static int damage(VTermRect, void *user)
    {
        view(user)->update();
        return 1;
    }

    static int moveRect(VTermRect, VTermRect, void *user)
    {
        view(user)->update();
        return 1;
    }

    static int moveCursor(VTermPos position, VTermPos, int visible, void *user)
    {
        TerminalView *terminal = view(user);
        terminal->m_cursor = QPoint(position.col, position.row);
        terminal->m_cursorVisible = visible;
        terminal->update();
        return 1;
    }

    static int setTermProp(VTermProp property, VTermValue *value, void *user)
    {
        TerminalView *terminal = view(user);
        switch (property) {
        case VTERM_PROP_CURSORVISIBLE:
            terminal->m_cursorVisible = value->boolean;
            break;
        case VTERM_PROP_ALTSCREEN:
            terminal->m_alternateScreen = value->boolean;
            terminal->m_scrollOffset = 0;
            break;
        case VTERM_PROP_TITLE:
            if (value->string.initial) terminal->m_title.clear();
            terminal->m_title.append(value->string.str, static_cast<qsizetype>(value->string.len));
            if (value->string.final) emit terminal->titleChanged(QString::fromUtf8(terminal->m_title));
            break;
        default:
            break;
        }
        terminal->update();
        return 1;
    }

    static int pushLine(int columns, const VTermScreenCell *cells, void *user)
    {
        TerminalView *terminal = view(user);
        terminal->m_scrollback.append(QVector<VTermScreenCell>(cells, cells + columns));
        if (terminal->m_scrollback.size() > ScrollbackLimit) terminal->m_scrollback.removeFirst();
        // Every row moved up one; the selection moves with its text.
        terminal->m_selectionAnchor.ry() -= 1;
        terminal->m_selectionEnd.ry() -= 1;
        // Someone reading scrollback keeps the same lines in view as new ones arrive.
        if (terminal->m_scrollOffset > 0) {
            terminal->m_scrollOffset = qMin(terminal->m_scrollOffset + 1,
                                            static_cast<int>(terminal->m_scrollback.size()));
        }
        return 1;
    }

    // Growing the screen pulls lines back out of scrollback.
    static int popLine(int columns, VTermScreenCell *cells, void *user)
    {
        TerminalView *terminal = view(user);
        if (terminal->m_scrollback.isEmpty()) return 0;
        const QVector<VTermScreenCell> line = terminal->m_scrollback.takeLast();
        terminal->m_selectionAnchor.ry() += 1;
        terminal->m_selectionEnd.ry() += 1;
        VTermScreenCell blank{};
        blank.width = 1;
        vterm_state_get_default_colors(vterm_obtain_state(terminal->m_vterm), &blank.fg, &blank.bg);
        for (int column = 0; column < columns; ++column) {
            cells[column] = column < line.size() ? line.at(column) : blank;
        }
        terminal->m_scrollOffset = qMin(terminal->m_scrollOffset,
                                        static_cast<int>(terminal->m_scrollback.size()));
        return 1;
    }

    static int clearScrollback(void *user)
    {
        TerminalView *terminal = view(user);
        terminal->m_scrollback.clear();
        terminal->m_scrollOffset = 0;
        terminal->m_selected = false;
        terminal->update();
        return 1;
    }

    static void output(const char *bytes, size_t length, void *user)
    {
        emit view(user)->inputReady(QByteArray(bytes, static_cast<qsizetype>(length)));
    }
};

TerminalView::TerminalView(QWidget *parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled);
    setAttribute(Qt::WA_OpaquePaintEvent);
    // The program lays out the grid; a right-to-left panel must not mirror it.
    setLayoutDirection(Qt::LeftToRight);

    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPixelSize(Constants::Fonts::ConsoleSize);
    setFont(font);
    const QFontMetricsF metrics(font);
    // Whole pixels, so cells line up crisply and cellSize() is exact.
    m_cell = QSizeF(qCeil(metrics.horizontalAdvance(QLatin1Char('M'))), qCeil(metrics.height()));

    m_vterm = vterm_new(m_rows, m_columns);
    vterm_set_utf8(m_vterm, 1);
    vterm_output_set_callback(m_vterm, &TerminalViewCallbacks::output, this);
    m_screen = vterm_obtain_screen(m_vterm);
    static const VTermScreenCallbacks callbacks{
        &TerminalViewCallbacks::damage,
        &TerminalViewCallbacks::moveRect,
        &TerminalViewCallbacks::moveCursor,
        &TerminalViewCallbacks::setTermProp,
        nullptr, // bell
        nullptr, // resize
        &TerminalViewCallbacks::pushLine,
        &TerminalViewCallbacks::popLine,
        &TerminalViewCallbacks::clearScrollback,
    };
    vterm_screen_set_callbacks(m_screen, &callbacks, this);
    vterm_screen_enable_altscreen(m_screen, 1);
    vterm_screen_enable_reflow(m_screen, true);
    vterm_screen_reset(m_screen, 1);
}

TerminalView::~TerminalView()
{
    vterm_free(m_vterm);
}

void TerminalView::feed(const QByteArray &output)
{
    vterm_input_write(m_vterm, output.constData(), static_cast<size_t>(output.size()));
    vterm_screen_flush_damage(m_screen);
}

int TerminalView::columns() const
{
    return m_columns;
}

int TerminalView::rows() const
{
    return m_rows;
}

void TerminalView::setGridSize(int columns, int rows)
{
    columns = qMax(1, columns);
    rows = qMax(1, rows);
    if (columns == m_columns and rows == m_rows) return;
    m_columns = columns;
    m_rows = rows;
    m_selected = false; // reflow moves text between rows
    vterm_set_size(m_vterm, rows, columns);
    vterm_screen_flush_damage(m_screen);
    update();
    emit gridSizeChanged(columns, rows);
}

QString TerminalView::lineText(int row) const
{
    QString text;
    for (const Cell &cell : rowCells(row)) {
        if (not cell.continuation) text += cell.text.isEmpty() ? QStringLiteral(" ") : cell.text;
    }
    while (text.endsWith(QLatin1Char(' '))) text.chop(1);
    return text;
}

int TerminalView::scrollbackLines() const
{
    return static_cast<int>(m_scrollback.size());
}

QPoint TerminalView::cursorPosition() const
{
    return m_cursor;
}

bool TerminalView::cursorVisible() const
{
    return m_cursorVisible;
}

bool TerminalView::alternateScreen() const
{
    return m_alternateScreen;
}

QColor TerminalView::foregroundAt(int row, int column) const
{
    const QVector<Cell> cells = rowCells(row);
    return column >= 0 and column < cells.size() ? cells.at(column).foreground : QColor();
}

QColor TerminalView::backgroundAt(int row, int column) const
{
    const QVector<Cell> cells = rowCells(row);
    return column >= 0 and column < cells.size() ? cells.at(column).background : QColor();
}

QSize TerminalView::cellSize() const
{
    return m_cell.toSize();
}

void TerminalView::sendText(const QString &text)
{
    for (const char32_t c : text.toUcs4()) vterm_keyboard_unichar(m_vterm, c, VTERM_MOD_NONE);
}

void TerminalView::paste(const QString &text)
{
    QString normalized = text;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\r"));
    normalized.replace(QLatin1Char('\n'), QLatin1Char('\r'));
    // Bracketed when the program asked for it, so it can tell a paste from typing.
    vterm_keyboard_start_paste(m_vterm);
    sendText(normalized);
    vterm_keyboard_end_paste(m_vterm);
}

QString TerminalView::selectedText() const
{
    if (not m_selected) return {};
    const auto [from, to] = std::minmax(m_selectionAnchor, m_selectionEnd, [](QPoint a, QPoint b) {
        return std::pair(a.y(), a.x()) < std::pair(b.y(), b.x());
    });
    QStringList lines;
    for (int row = from.y(); row <= to.y(); ++row) {
        const QVector<Cell> cells = rowCells(row);
        const int last = row == to.y() ? to.x() : m_columns - 1;
        QString line;
        for (int column = row == from.y() ? from.x() : 0; column <= last and column < cells.size(); ++column) {
            const Cell &cell = cells.at(column);
            if (not cell.continuation) line += cell.text.isEmpty() ? QStringLiteral(" ") : cell.text;
        }
        while (line.endsWith(QLatin1Char(' '))) line.chop(1);
        lines.append(logicalText(line));
    }
    return lines.join(QLatin1Char('\n'));
}

TerminalView::Cell TerminalView::toCell(VTermScreenCell source) const
{
    Cell cell;
    if (source.chars[0] == ContinuationCell) {
        cell.continuation = true;
        return cell;
    }
    for (int index = 0; index < VTERM_MAX_CHARS_PER_CELL and source.chars[index]; ++index) {
        const char32_t c = source.chars[index];
        cell.text += QString::fromUcs4(&c, 1);
    }
    if (not VTERM_COLOR_IS_DEFAULT_FG(&source.fg)) {
        vterm_screen_convert_color_to_rgb(m_screen, &source.fg);
        cell.foreground = QColor(source.fg.rgb.red, source.fg.rgb.green, source.fg.rgb.blue);
    }
    if (not VTERM_COLOR_IS_DEFAULT_BG(&source.bg)) {
        vterm_screen_convert_color_to_rgb(m_screen, &source.bg);
        cell.background = QColor(source.bg.rgb.red, source.bg.rgb.green, source.bg.rgb.blue);
    }
    cell.bold = source.attrs.bold;
    cell.italic = source.attrs.italic;
    cell.underline = source.attrs.underline != VTERM_UNDERLINE_OFF;
    cell.strike = source.attrs.strike;
    cell.reverse = source.attrs.reverse;
    return cell;
}

QVector<TerminalView::Cell> TerminalView::rowCells(int row) const
{
    QVector<Cell> cells;
    if (row >= 0) {
        if (row >= m_rows) return cells;
        cells.reserve(m_columns);
        for (int column = 0; column < m_columns; ++column) {
            VTermScreenCell cell{};
            vterm_screen_get_cell(m_screen, VTermPos{row, column}, &cell);
            cells.append(toCell(cell));
        }
        return cells;
    }
    const qsizetype index = m_scrollback.size() + row;
    if (index < 0) return cells;
    for (const VTermScreenCell &cell : m_scrollback.at(index)) {
        if (cells.size() == m_columns) break;
        cells.append(toCell(cell));
    }
    cells.resize(m_columns);
    return cells;
}

void TerminalView::fitGridToWidget()
{
    setGridSize(static_cast<int>(width() / m_cell.width()),
                static_cast<int>(height() / m_cell.height()));
}

QPoint TerminalView::cellAt(const QPointF &position) const
{
    const int column = qBound(0, static_cast<int>(position.x() / m_cell.width()), m_columns - 1);
    const int row = qBound(0, static_cast<int>(position.y() / m_cell.height()), m_rows - 1);
    return QPoint(column, row - m_scrollOffset);
}

bool TerminalView::isSelected(int row, int column) const
{
    if (not m_selected) return false;
    const auto key = [](QPoint cell) { return std::pair(cell.y(), cell.x()); };
    const auto [from, to] = std::minmax(key(m_selectionAnchor), key(m_selectionEnd));
    return from <= std::pair(row, column) and std::pair(row, column) <= to;
}

bool TerminalView::event(QEvent *event)
{
    if (event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        // Tab completes in the shell instead of moving focus.
        if (key->key() == Qt::Key_Tab or key->key() == Qt::Key_Backtab) {
            keyPressEvent(key);
            return true;
        }
    } else if (event->type() == QEvent::ShortcutOverride) {
        if (isShellControlKey(static_cast<QKeyEvent *>(event))) {
            event->accept();
            return true;
        }
    }
    return QWidget::event(event);
}

void TerminalView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    // The shell already put each row in display order; a right-to-left painter would mirror
    // "(" into ")" as it draws the cell.
    painter.setLayoutDirection(Qt::LeftToRight);
    const QColor defaultForeground = palette().color(QPalette::Text);
    const QColor defaultBackground = palette().color(QPalette::Base);
    painter.fillRect(rect(), defaultBackground);

    const qreal cellWidth = m_cell.width();
    const qreal cellHeight = m_cell.height();
    QFont cellFont = font();
    QFontMetricsF metrics(cellFont);
    painter.setFont(cellFont);

    for (int y = 0; y < m_rows; ++y) {
        const QVector<Cell> cells = rowCells(y - m_scrollOffset);
        for (int x = 0; x < cells.size(); ++x) {
            const Cell &cell = cells.at(x);
            if (cell.continuation) continue;
            const int span = x + 1 < cells.size() and cells.at(x + 1).continuation ? 2 : 1;
            QColor foreground = cell.foreground.isValid() ? cell.foreground : defaultForeground;
            QColor background = cell.background.isValid() ? cell.background : defaultBackground;
            if (cell.reverse != isSelected(y - m_scrollOffset, x)) std::swap(foreground, background);
            const QRectF box(x * cellWidth, y * cellHeight, span * cellWidth, cellHeight);
            if (background != defaultBackground) painter.fillRect(box, background);
            if (cell.text.isEmpty() or cell.text == QStringLiteral(" ")) continue;

            if (cell.bold != cellFont.bold() or cell.italic != cellFont.italic()
                or cell.underline != cellFont.underline() or cell.strike != cellFont.strikeOut()) {
                cellFont.setBold(cell.bold);
                cellFont.setItalic(cell.italic);
                cellFont.setUnderline(cell.underline);
                cellFont.setStrikeOut(cell.strike);
                painter.setFont(cellFont);
                metrics = QFontMetricsF(cellFont);
            }
            painter.setPen(foreground);
            // One glyph per cell, so nothing is reordered; a glyph from a wider
            // fallback font is narrowed to its cell instead of covering the next.
            // shortcut: one drawText per cell; batch same-style runs if large panels repaint slowly.
            const QPointF baseline(box.left(), box.top() + metrics.ascent());
            const qreal advance = metrics.horizontalAdvance(cell.text);
            if (advance > box.width() + 0.5) {
                painter.save();
                painter.translate(baseline);
                painter.scale(box.width() / advance, 1.0);
                painter.drawText(QPointF(0, 0), cell.text);
                painter.restore();
            } else {
                painter.drawText(baseline, cell.text);
            }
        }
    }

    if (m_cursorVisible and m_scrollOffset == 0) {
        const QRectF cursor(m_cursor.x() * cellWidth, m_cursor.y() * cellHeight, cellWidth, cellHeight);
        if (hasFocus()) {
            QColor block = defaultForeground;
            block.setAlpha(140);
            painter.fillRect(cursor, block);
        } else {
            painter.setPen(defaultForeground);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(cursor.adjusted(0.5, 0.5, -0.5, -0.5));
        }
    }
}

void TerminalView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    fitGridToWidget();
}

void TerminalView::keyPressEvent(QKeyEvent *event)
{
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    const bool control = modifiers & Qt::ControlModifier;
    const bool alt = modifiers & Qt::AltModifier;

    // Ctrl+Shift+C copies; so does Ctrl+C while text is selected, as in Windows Terminal.
    if (event->key() == Qt::Key_C and (modifiers == (Qt::ControlModifier | Qt::ShiftModifier)
                                       or (modifiers == Qt::ControlModifier and m_selected))) {
        if (m_selected) QGuiApplication::clipboard()->setText(selectedText());
        m_selected = false;
        update();
        return;
    }
    if (event->key() == Qt::Key_V and modifiers == (Qt::ControlModifier | Qt::ShiftModifier)) {
        paste(QGuiApplication::clipboard()->text());
    } else if (const VTermKey key = terminalKey(event->key()); key != VTERM_KEY_NONE) {
        VTermModifier keyModifiers = modifiersOf(modifiers);
        if (event->key() == Qt::Key_Backtab) {
            keyModifiers = static_cast<VTermModifier>(keyModifiers | VTERM_MOD_SHIFT);
        }
        vterm_keyboard_key(m_vterm, key, keyModifiers);
    } else if (control and not alt and event->key() >= Qt::Key_A and event->key() <= Qt::Key_Z) {
        // By key, not text: an Arabic layout still sends Ctrl+C as Ctrl+C.
        vterm_keyboard_unichar(m_vterm, static_cast<uint32_t>('a' + event->key() - Qt::Key_A),
                               modifiersOf(modifiers));
    } else if (not event->text().isEmpty()) {
        // Ctrl+Alt is AltGr on Windows: its text is a plain character.
        const VTermModifier textModifiers = alt and not control ? VTERM_MOD_ALT : VTERM_MOD_NONE;
        for (const char32_t c : event->text().toUcs4()) {
            if (c < 0x20 or c == 0x7f) continue;
            vterm_keyboard_unichar(m_vterm, c, textModifiers);
        }
    } else {
        QWidget::keyPressEvent(event);
        return;
    }
    m_scrollOffset = 0;
    m_selected = false;
    update();
}

void TerminalView::inputMethodEvent(QInputMethodEvent *event)
{
    if (not event->commitString().isEmpty()) sendText(event->commitString());
    event->accept();
}

void TerminalView::wheelEvent(QWheelEvent *event)
{
    const int lines = event->angleDelta().y() / 40; // three lines a notch
    m_scrollOffset = qBound(0, m_scrollOffset + lines, static_cast<int>(m_scrollback.size()));
    update();
    event->accept();
}

void TerminalView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
    m_selectionAnchor = m_selectionEnd = cellAt(event->position());
    m_selected = false; // a click without a drag selects nothing
    update();
}

void TerminalView::mouseMoveEvent(QMouseEvent *event)
{
    if (not (event->buttons() & Qt::LeftButton)) return QWidget::mouseMoveEvent(event);
    m_selectionEnd = cellAt(event->position());
    m_selected = true;
    update();
}

void TerminalView::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    update();
}

void TerminalView::focusOutEvent(QFocusEvent *event)
{
    QWidget::focusOutEvent(event);
    update();
}
