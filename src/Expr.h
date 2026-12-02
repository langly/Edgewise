// Custom expressions over VCD signals ("valid & ready", "pc[15:8] == 8'h3c").
//
// Verilog-style syntax and 4-state semantics. An expression is compiled once
// against a Data (names resolved, widths computed) and then evaluated into an
// ordinary Signal, so everything that draws or navigates signals works on it.
//
// Operators, loosest to tightest: ?:  ||  &&  |  ^  &  == !=  < <= > >=
// << >>  + -  *  unary(~ ! - & | ^)  postfix [i] [hi:lo]. Also {a, b}.
// Constants: 42, 8'h3c, 4'b10x1, 'hff, '0 '1 'x 'z (fill to context width).
// Names: full name without range ("top.cpu.pc"), a unique leaf ("pc"), or
// a quoted exact name ("top.bus.data [3]").
#pragma once
#include "VcdData.h"

#include <QString>
#include <QStringList>

#include <memory>
#include <string>
#include <vector>

namespace vcd {

struct ExprError {
    QString message;
    int pos = 0;  // character offset into the expression text
};

struct Expr;  // opaque compiled expression

// Returns nullptr and fills *err (if given) on a syntax or name error.
std::shared_ptr<const Expr> compileExpr(const QString& text, const Data& data, ExprError* err);

int exprWidth(const Expr& e);
const std::vector<int>& exprSignals(const Expr& e);  // indices into Data::sigs it reads

// Shortest name that refers to signal `sig` in an expression: the leaf if it
// is unique, else the full name, else the quoted exact name.
QString exprReference(const Data& data, int sig);
// Names to offer for completion: every usable signal's shortest reference,
// plus its full name.
QStringList exprCompletions(const Data& data);

// Evaluates over the whole dump. Thread-safe (touches no widgets).
// Returns nullptr if cancelled through `progress`.
std::shared_ptr<Signal> evaluateExpr(const Expr& e, const Data& data, const std::string& name, Progress* progress);

}  // namespace vcd
