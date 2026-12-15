#pragma once

#include <QByteArray>
#include <QColor>
#include <QPoint>
#include <QString>
#include <QVector>
#include <QWidget>

#include <vterm.h>

// A terminal screen: feed() it a program's output and it keeps the grid of
// cells libvterm builds from it, draws that grid, and turns keys into the
// bytes a terminal sends. Cells are drawn in grid order with no reordering:
// programs that write Arabic for terminals (ArbSh among them) send it
// already shaped and in display order.
class TerminalView : public QWidget
{
    Q_OBJECT
public:
    explicit TerminalView(QWidget *parent = nullptr);
    ~TerminalView() override;

    void feed(const QByteArray &output);
    int columns() const;
    int rows() const;
    // Also follows the widget's size; call it directly before the widget is shown.
    void setGridSize(int columns, int rows);

    // The row's text, without trailing blanks. Negative rows are scrollback (-1 is newest).
    QString lineText(int row) const;
    int scrollbackLines() const;
    QPoint cursorPosition() const; // x is the column, y the row
    bool cursorVisible() const;
    bool alternateScreen() const;
    // Invalid colours mean the view's default foreground or background.
    QColor foregroundAt(int row, int column) const;
    QColor backgroundAt(int row, int column) const;
    QSize cellSize() const;

    void sendText(const QString &text);
    void paste(const QString &text);
    // The dragged-over cells as text: Arabic rows come back in reading order, unshaped.
    QString selectedText() const;

signals:
    // Bytes for the program: keys, pastes, and the terminal's replies to queries.
    void inputReady(const QByteArray &bytes);
    void gridSizeChanged(int columns, int rows);
    void titleChanged(const QString &title);

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    struct Cell {
        QString text{};
        QColor foreground{};
        QColor background{};
        bool bold{};
        bool italic{};
        bool underline{};
        bool strike{};
        bool reverse{};
        bool continuation{}; // right half of a wide character
    };

    friend struct TerminalViewCallbacks;

    Cell toCell(VTermScreenCell cell) const;
    QVector<Cell> rowCells(int row) const;
    void fitGridToWidget();
    QPoint cellAt(const QPointF &position) const; // x is the column, y the row as rowCells() counts
    bool isSelected(int row, int column) const;

    VTerm *m_vterm{};
    VTermScreen *m_screen{};
    QVector<QVector<VTermScreenCell>> m_scrollback{};
    int m_scrollOffset{}; // scrollback rows shown above the screen
    int m_columns{80};
    int m_rows{24};
    QPoint m_cursor{};
    bool m_cursorVisible{true};
    bool m_alternateScreen{};
    QSizeF m_cell{};
    QByteArray m_title{};
    bool m_selected{};
    QPoint m_selectionAnchor{};
    QPoint m_selectionEnd{};
};
