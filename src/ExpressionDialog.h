// Dialog for adding or editing a custom expression: name, expression text with
// signal-name completion, and live syntax/name checking.
#pragma once
#include "Expr.h"

#include <QDialog>

#include <memory>

class QCompleter;
class QDialogButtonBox;
class QLabel;
class QLineEdit;

class ExpressionDialog : public QDialog {
    Q_OBJECT
public:
    ExpressionDialog(std::shared_ptr<const vcd::Data> data, QWidget* parent = nullptr);

    void setName(const QString& name);
    void setText(const QString& text);
    QString name() const;
    QString text() const;
    std::shared_ptr<const vcd::Expr> compiled() const { return compiled_; }  // valid when accepted

    QLineEdit* textEdit() const { return text_; }  // for tests
    QString status() const { return statusText_; }  // current feedback (plain text), for tests

private:
    void recompile();
    void complete();
    void insertCompletion(const QString& completion);
    bool eventFilter(QObject* obj, QEvent* e) override;

    std::shared_ptr<const vcd::Data> data_;
    std::shared_ptr<const vcd::Expr> compiled_;
    QLineEdit* name_;
    QLineEdit* text_;
    QLabel* status_;
    QString statusText_;
    QDialogButtonBox* buttons_;
    QCompleter* completer_;
};
