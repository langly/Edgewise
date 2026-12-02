#include "ExpressionDialog.h"

#include "WaveView.h"  // kSignalMime, decodeSignalList

#include <QAbstractItemView>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QStringListModel>
#include <QVBoxLayout>

namespace {
bool wordChar(QChar c) { return c.isLetterOrNumber() || c == '_' || c == '$' || c == '.'; }
}

ExpressionDialog::ExpressionDialog(std::shared_ptr<const vcd::Data> data, QWidget* parent)
    : QDialog(parent), data_(std::move(data)) {
    setWindowTitle("Add expression");
    setMinimumWidth(560);

    name_ = new QLineEdit;
    name_->setPlaceholderText("optional, e.g. handshake");
    text_ = new QLineEdit;
    text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text_->setPlaceholderText("e.g. valid & ready");
    text_->installEventFilter(this);  // signal drops from the tree

    status_ = new QLabel;
    status_->setTextFormat(Qt::RichText);
    status_->setWordWrap(true);
    auto* help = new QLabel(
        "Verilog-style: <tt>&amp; | ^ ~ ! &amp;&amp; || == != &lt; &lt;= &gt; &gt;= + - * &lt;&lt; &gt;&gt; ?:</tt>, "
        "<tt>a[3]</tt>, <tt>a[7:4]</tt>, <tt>{a, b}</tt>, reductions <tt>&amp;a |a ^a</tt>, "
        "constants <tt>42 8'h3c 4'b10x1 'z</tt>. Bit 0 is the LSB. Drag signals here from the tree.");
    help->setWordWrap(true);
    help->setEnabled(false);  // greyed, secondary text

    auto* form = new QFormLayout;
    form->addRow("Name:", name_);
    form->addRow("Expression:", text_);

    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(status_);
    lay->addWidget(help);
    lay->addStretch();
    lay->addWidget(buttons_);

    completer_ = new QCompleter(this);
    completer_->setModel(new QStringListModel(data_ ? vcd::exprCompletions(*data_) : QStringList(), completer_));
    completer_->setCaseSensitivity(Qt::CaseInsensitive);
    completer_->setFilterMode(Qt::MatchContains);
    completer_->setWidget(text_);
    connect(completer_, qOverload<const QString&>(&QCompleter::activated), this, &ExpressionDialog::insertCompletion);

    connect(text_, &QLineEdit::textChanged, this, &ExpressionDialog::recompile);
    connect(text_, &QLineEdit::textEdited, this, &ExpressionDialog::complete);
    recompile();
    text_->setFocus();
}

void ExpressionDialog::setName(const QString& name) { name_->setText(name); }
void ExpressionDialog::setText(const QString& text) { text_->setText(text); }
QString ExpressionDialog::name() const { return name_->text().trimmed(); }
QString ExpressionDialog::text() const { return text_->text().trimmed(); }

void ExpressionDialog::recompile() {
    compiled_.reset();
    QPushButton* ok = buttons_->button(QDialogButtonBox::Ok);
    const QString t = text_->text();
    if (t.trimmed().isEmpty() || !data_) {
        statusText_ = "Enter an expression.";
        status_->setText(statusText_.toHtmlEscaped());
        ok->setEnabled(false);
        return;
    }
    vcd::ExprError err;
    compiled_ = vcd::compileExpr(t, *data_, &err);
    if (compiled_) {
        const int w = vcd::exprWidth(*compiled_);
        statusText_ = QString("OK: %1 bit%2").arg(w).arg(w == 1 ? "" : "s");
        status_->setText(statusText_);
        ok->setEnabled(true);
        return;
    }
    statusText_ = QString("Column %1: %2").arg(err.pos + 1).arg(err.message);
    // show the text with the error position highlighted
    const int p = std::clamp(err.pos, 0, int(t.size()));
    const QString mark = p < t.size() ? t.mid(p, 1).toHtmlEscaped() : "&nbsp;";
    status_->setText(QString("<span style='color:#e06c6c'>%1</span><br><tt>%2<span style='background:#e06c6c;color:white'>%3</span>%4</tt>")
                         .arg(statusText_.toHtmlEscaped(), t.left(p).toHtmlEscaped(), mark,
                              p < t.size() ? t.mid(p + 1).toHtmlEscaped() : QString()));
    ok->setEnabled(false);
}

void ExpressionDialog::complete() {
    const QString t = text_->text();
    const int end = text_->cursorPosition();
    int start = end;
    while (start > 0 && wordChar(t[start - 1])) --start;
    const QString prefix = t.mid(start, end - start);
    if (prefix.isEmpty() || prefix[0].isDigit() || (start > 0 && t[start - 1] == '\'')) {  // numbers, 8'h3c
        completer_->popup()->hide();
        return;
    }
    completer_->setCompletionPrefix(prefix);
    if (completer_->completionCount() == 0) {
        completer_->popup()->hide();
        return;
    }
    completer_->complete();  // popup below the line edit
}

void ExpressionDialog::insertCompletion(const QString& completion) {
    QString t = text_->text();
    const int end = text_->cursorPosition();
    int start = end;
    while (start > 0 && wordChar(t[start - 1])) --start;
    t.replace(start, end - start, completion);
    text_->setText(t);
    text_->setCursorPosition(start + int(completion.size()));
}

bool ExpressionDialog::eventFilter(QObject* obj, QEvent* e) {
    if (obj == text_ && data_) {
        if (e->type() == QEvent::DragEnter || e->type() == QEvent::DragMove) {
            auto* de = static_cast<QDragMoveEvent*>(e);
            if (de->mimeData()->hasFormat(kSignalMime)) {
                text_->setCursorPosition(text_->cursorPositionAt(de->position().toPoint()));
                de->acceptProposedAction();
                return true;
            }
        } else if (e->type() == QEvent::Drop) {
            auto* de = static_cast<QDropEvent*>(e);
            if (de->mimeData()->hasFormat(kSignalMime)) {
                QStringList names;
                for (int s : decodeSignalList(de->mimeData()->data(kSignalMime))) names << vcd::exprReference(*data_, s);
                text_->setCursorPosition(text_->cursorPositionAt(de->position().toPoint()));
                text_->insert(names.join(" & "));
                text_->setFocus();
                de->acceptProposedAction();
                return true;
            }
        }
    }
    return QDialog::eventFilter(obj, e);
}
