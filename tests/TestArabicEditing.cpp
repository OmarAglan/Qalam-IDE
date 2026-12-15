#include "QalamDocumentModel.h"
#include "QalamEditor.h"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QTest>

namespace {
// U+1D538: one supplementary-plane character, two UTF-16 code units.
QString supplementary()
{
    return QString::fromUcs4(U"\U0001D538");
}

void place(QalamEditor *editor, int position)
{
    QTextCursor cursor = editor->textCursor();
    cursor.setPosition(position);
    editor->setTextCursor(cursor);
}

void press(QalamEditor *editor, Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QTest::keyClick(editor, key, modifiers);
}

QJsonArray corpusCases(const char *file)
{
    QFile json(QStringLiteral(QALAM_CORPUS_DIR "/") + QLatin1String(file));
    if (!json.open(QIODevice::ReadOnly)) qFatal("missing corpus file %s", file);
    return QJsonDocument::fromJson(json.readAll()).object().value(QStringLiteral("cases")).toArray();
}

void addCorpusRows(const char *file)
{
    QTest::addColumn<QJsonObject>("c");
    for (const QJsonValue &value : corpusCases(file)) {
        const QJsonObject c = value.toObject();
        QTest::newRow(c.value(QStringLiteral("id")).toString().toUtf8().constData()) << c;
    }
}

// The corpus counts code points; Qt positions count UTF-16 units.
int toUtf16(const QString &text, int codePoints)
{
    int index = 0;
    for (int i = 0; i < codePoints && index < text.size(); ++i)
        index += text.at(index).isHighSurrogate() ? 2 : 1;
    return index;
}

int toCodePoints(const QString &text, int utf16)
{
    return int(text.left(utf16).toUcs4().size());
}

// Corpus ops as Qalam's keys. Every editor line is right-to-left with logical
// arrow movement, so Left is the next cluster and Right the previous one.
void apply(QalamEditor *editor, const QString &op)
{
    if (op.startsWith(QLatin1String("insert:"))) {
        // keyClicks only types ASCII, so each character goes as a key event's text.
        for (const char32_t ch : op.mid(7).toUcs4())
            QTest::sendKeyEvent(QTest::Click, editor, Qt::Key_unknown, QString::fromUcs4(&ch, 1), Qt::NoModifier);
        return;
    }
    const bool shift = op.startsWith(QLatin1String("shift+"));
    const QString name = shift ? op.mid(6) : op;
    const Qt::KeyboardModifiers modifiers = shift ? Qt::ShiftModifier : Qt::NoModifier;
    if (name == QLatin1String("next")) press(editor, Qt::Key_Left, modifiers);
    else if (name == QLatin1String("previous")) press(editor, Qt::Key_Right, modifiers);
    else if (name == QLatin1String("home")) press(editor, Qt::Key_Home, modifiers);
    else if (name == QLatin1String("end")) press(editor, Qt::Key_End, modifiers);
    else if (name == QLatin1String("backspace")) press(editor, Qt::Key_Backspace);
    else if (name == QLatin1String("delete")) press(editor, Qt::Key_Delete);
    else if (name == QLatin1String("select-all")) press(editor, Qt::Key_A, Qt::ControlModifier);
    else qFatal("unknown corpus op %s", qPrintable(op));
}
}

// Keyboard-only Arabic editing contract. Lines are right-to-left, so the arrow
// keys move visually: Left advances logically and Right moves back.
class TestArabicEditing : public QObject
{
    Q_OBJECT
private slots:
    void init();
    void cleanup();
    void arrowsMoveVisuallyInRightToLeftLines();
    void wordMovesStopAtArabicPunctuationAndDigits();
    void homeEndAndSelectionAreLogical();
    void backspaceRemovesOneMarkAndDeleteRemovesTheCluster();
    void caretMovesNeverSplitClustersOrSurrogates();
    void diagnosticRangesAreExactAfterSupplementaryCharacters();
    void emptyDiagnosticRangesStillCoverOneCharacter();
    void corpusGraphemes_data() { addCorpusRows("grapheme.json"); }
    void corpusGraphemes();
    void corpusEdits_data();
    void corpusEdits();

private:
    QalamDocumentModel *m_model{};
    QalamEditor *m_editor{};
};

void TestArabicEditing::init()
{
    m_model = new QalamDocumentModel(this);
    m_editor = new QalamEditor(m_model);
    m_editor->resize(600, 300);
    m_editor->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_editor));
}

void TestArabicEditing::cleanup()
{
    m_editor->document()->setModified(false);
    delete m_editor;
    m_editor = nullptr;
    delete m_model;
    m_model = nullptr;
}

void TestArabicEditing::arrowsMoveVisuallyInRightToLeftLines()
{
    m_editor->setPlainText(QStringLiteral("متغير س."));
    place(m_editor, 0);
    press(m_editor, Qt::Key_Left);
    QCOMPARE(m_editor->textCursor().position(), 1);
    press(m_editor, Qt::Key_Right);
    QCOMPARE(m_editor->textCursor().position(), 0);
    // Moving "back" from the logical start stays put.
    press(m_editor, Qt::Key_Right);
    QCOMPARE(m_editor->textCursor().position(), 0);
}

void TestArabicEditing::wordMovesStopAtArabicPunctuationAndDigits()
{
    // م0 ت1 غ2 ي3 ر4 _5 س6 _7 =8 _9 ١10 ٢11 ٣12 ،13 _14 ص15 .16
    m_editor->setPlainText(QStringLiteral("متغير س = ١٢٣، ص."));
    place(m_editor, 0);
    const QList<int> stops{6, 8, 10, 15, 16};
    for (const int stop : stops) {
        press(m_editor, Qt::Key_Left, Qt::ControlModifier);
        QCOMPARE(m_editor->textCursor().position(), stop);
    }
}

void TestArabicEditing::homeEndAndSelectionAreLogical()
{
    m_editor->setPlainText(QStringLiteral("اطبع(\"مرحبا\").\nصحيح ع = ٥."));
    place(m_editor, 0);
    press(m_editor, Qt::Key_End);
    QCOMPARE(m_editor->textCursor().position(), 14);
    press(m_editor, Qt::Key_Home);
    QCOMPARE(m_editor->textCursor().position(), 0);
    press(m_editor, Qt::Key_Down);
    QCOMPARE(m_editor->textCursor().position(), 15);
    press(m_editor, Qt::Key_End, Qt::ShiftModifier);
    QCOMPARE(m_editor->textCursor().selectedText(), QStringLiteral("صحيح ع = ٥."));
}

void TestArabicEditing::backspaceRemovesOneMarkAndDeleteRemovesTheCluster()
{
    // Baa with shadda and fatha: one grapheme cluster of three code points.
    const QString cluster = QStringLiteral("بَّ");
    m_editor->setPlainText(cluster + QStringLiteral("ت"));
    place(m_editor, cluster.size());
    press(m_editor, Qt::Key_Backspace);
    QCOMPARE(m_editor->toPlainText(), cluster.chopped(1) + QStringLiteral("ت"));

    m_editor->setPlainText(cluster + QStringLiteral("ت"));
    place(m_editor, 0);
    press(m_editor, Qt::Key_Delete);
    QCOMPARE(m_editor->toPlainText(), QStringLiteral("ت"));

    m_editor->setPlainText(QStringLiteral("س") + supplementary() + QStringLiteral("ع"));
    place(m_editor, 3);
    press(m_editor, Qt::Key_Backspace);
    QCOMPARE(m_editor->toPlainText(), QStringLiteral("سع"));
}

void TestArabicEditing::caretMovesNeverSplitClustersOrSurrogates()
{
    const QString cluster = QStringLiteral("بَّ");
    m_editor->setPlainText(cluster + QStringLiteral("ت"));
    place(m_editor, 0);
    press(m_editor, Qt::Key_Left);
    QCOMPARE(m_editor->textCursor().position(), cluster.size());

    m_editor->setPlainText(QStringLiteral("س") + supplementary() + QStringLiteral("ع"));
    place(m_editor, 1);
    press(m_editor, Qt::Key_Left);
    QCOMPARE(m_editor->textCursor().position(), 3);
}

void TestArabicEditing::diagnosticRangesAreExactAfterSupplementaryCharacters()
{
    // Line 2 is "    𝔸 متغير." and the diagnostic covers exactly "متغير":
    // one-based UTF-16 columns 8 through 13 (exclusive end).
    m_editor->setPlainText(QStringLiteral("صحيح.\n    ") + supplementary() + QStringLiteral(" متغير."));
    QalamEditor::Diagnostic diagnostic;
    diagnostic.line = 2;
    diagnostic.column = 8;
    diagnostic.endLine = 2;
    diagnostic.endColumn = 13;
    diagnostic.message = QStringLiteral("رمز غير معرف");
    const QPair<int, int> range = m_editor->diagnosticRange(diagnostic);
    QTextCursor cursor(m_editor->document());
    cursor.setPosition(range.first);
    cursor.setPosition(range.second, QTextCursor::KeepAnchor);
    QCOMPARE(cursor.selectedText(), QStringLiteral("متغير"));
}

void TestArabicEditing::emptyDiagnosticRangesStillCoverOneCharacter()
{
    m_editor->setPlainText(QStringLiteral("س = ") + supplementary() + QStringLiteral("."));
    QalamEditor::Diagnostic diagnostic;
    diagnostic.line = 1;
    diagnostic.column = 5;
    diagnostic.endLine = 1;
    diagnostic.endColumn = 5;
    QPair<int, int> range = m_editor->diagnosticRange(diagnostic);
    QCOMPARE(range.first, 4);
    // The single visible character is the whole surrogate pair.
    QCOMPARE(range.second, 6);

    // At the end of a line the previous character is used instead.
    diagnostic.column = 8;
    diagnostic.endColumn = 0;
    range = m_editor->diagnosticRange(diagnostic);
    QCOMPARE(range.first, 6);
    QCOMPARE(range.second, 7);
}

// Shared eco-arabic-text-corpus-v1: the clusters are the stretches between the
// caret's stops as Left walks the line.
void TestArabicEditing::corpusGraphemes()
{
    QFETCH(QJsonObject, c);
    const QString text = c.value(QStringLiteral("text")).toString();
    m_editor->setPlainText(text);
    place(m_editor, 0);
    QStringList clusters;
    for (int from = 0; from < text.size();) {
        press(m_editor, Qt::Key_Left);
        const int to = m_editor->textCursor().position();
        QVERIFY2(to > from, "the caret stopped moving before the end of the line");
        clusters << text.mid(from, to - from);
        from = to;
    }
    QStringList expected;
    for (const QJsonValue &cluster : c.value(QStringLiteral("clusters")).toArray())
        expected << cluster.toString();
    QCOMPARE(clusters, expected);
}

void TestArabicEditing::corpusEdits_data()
{
    QTest::addColumn<QJsonObject>("c");
    for (const char *file : {"cursor.json", "selection.json"}) {
        for (const QJsonValue &value : corpusCases(file)) {
            const QJsonObject c = value.toObject();
            QTest::newRow(c.value(QStringLiteral("id")).toString().toUtf8().constData()) << c;
        }
    }
}

void TestArabicEditing::corpusEdits()
{
    QFETCH(QJsonObject, c);
    // Cases where Qalam keeps its editor convention on purpose. They must keep
    // differing, so the test flags them if Qalam ever starts matching.
    static const QHash<QString, const char *> qalamDiffers{
        // Backspace removes one mark so a wrong haraka can be fixed alone
        // (backspaceRemovesOneMarkAndDeleteRemovesTheCluster).
        {QStringLiteral("cursor-backspace-removes-cluster"),
         "Qalam's backspace removes one mark, the corpus removes the cluster"},
        // An arrow key collapses a selection to its edge, as GUI editors do.
        {QStringLiteral("selection-plain-move-clears"),
         "Qalam collapses the selection to its edge, the corpus moves one cluster further"},
    };
    const QString text = c.value(QStringLiteral("text")).toString();
    m_editor->setPlainText(text);
    place(m_editor, toUtf16(text, c.value(QStringLiteral("caret")).toInt()));
    for (const QJsonValue &op : c.value(QStringLiteral("ops")).toArray())
        apply(m_editor, op.toString());

    const QJsonObject expect = c.value(QStringLiteral("expect")).toObject();
    const QString result = m_editor->toPlainText();
    const QTextCursor cursor = m_editor->textCursor();
    QStringList mismatches;
    if (result != expect.value(QStringLiteral("text")).toString())
        mismatches << QStringLiteral("text is \"%1\"").arg(result);
    const int caret = toCodePoints(result, cursor.position());
    if (caret != expect.value(QStringLiteral("caret")).toInt())
        mismatches << QStringLiteral("caret is %1").arg(caret);
    if (expect.contains(QStringLiteral("selection"))) {
        const QJsonValue selection = expect.value(QStringLiteral("selection"));
        const QJsonArray range{toCodePoints(result, cursor.selectionStart()), toCodePoints(result, cursor.selectionEnd())};
        if (selection.isNull() ? cursor.hasSelection() : selection.toArray() != range)
            mismatches << QStringLiteral("selection is [%1, %2]").arg(range.at(0).toInt()).arg(range.at(1).toInt());
        if (cursor.selectedText() != expect.value(QStringLiteral("selected")).toString())
            mismatches << QStringLiteral("selected is \"%1\"").arg(cursor.selectedText());
    }

    const QString id = c.value(QStringLiteral("id")).toString();
    if (qalamDiffers.contains(id)) {
        QVERIFY2(!mismatches.isEmpty(), "Qalam now matches the corpus here; drop the case from qalamDiffers");
        qInfo("declared difference: %s (%s)", qalamDiffers.value(id), qPrintable(mismatches.join(QStringLiteral(", "))));
        return;
    }
    QVERIFY2(mismatches.isEmpty(), qPrintable(mismatches.join(QStringLiteral(", "))));
}

QTEST_MAIN(TestArabicEditing)
#include "TestArabicEditing.moc"
