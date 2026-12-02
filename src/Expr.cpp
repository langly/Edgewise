#include "Expr.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace vcd {

namespace {

using Word = uint64_t;
constexpr int kMaxWidth = 65536;
constexpr Word kOnes = ~Word(0);

size_t wordsFor(int w) { return size_t((w + 63) / 64); }

// 4-state value as two bit planes with the same encoding as Sym:
// a = sym & 1, b = sym >> 1, so 0=(0,0) 1=(1,0) x=(0,1) z=(1,1).
// Bits at and above w are kept 0 in both planes; reading past the end gives
// known 0 (zero extension). A "fill" value ('0 '1 'x 'z) is a single bit that
// extends by replication instead.
struct Val {
    int w = 1;
    bool fill = false;
    std::vector<Word> a, b;

    void init(int width) {
        w = width;
        a.assign(wordsFor(w), 0);
        b.assign(wordsFor(w), 0);
    }
    Word wa(size_t i) const {
        if (fill) return (a[0] & 1) ? kOnes : 0;
        return i < a.size() ? a[i] : 0;
    }
    Word wb(size_t i) const {
        if (fill) return (b[0] & 1) ? kOnes : 0;
        return i < b.size() ? b[i] : 0;
    }
    void mask() {
        if (const int r = w & 63) {
            const Word m = (Word(1) << r) - 1;
            a.back() &= m;
            b.back() &= m;
        }
    }
    bool hasXZ() const {
        for (Word x : b)
            if (x) return true;
        return false;
    }
    void setAllX() {
        std::fill(a.begin(), a.end(), 0);
        std::fill(b.begin(), b.end(), kOnes);
        mask();
    }
    int bitA(int k) const { return int((wa(size_t(k) >> 6) >> (k & 63)) & 1); }
    int bitB(int k) const { return int((wb(size_t(k) >> 6) >> (k & 63)) & 1); }
    void setBit(int k, int va, int vb) {
        const Word m = Word(1) << (k & 63);
        Word& wa_ = a[size_t(k) >> 6];
        Word& wb_ = b[size_t(k) >> 6];
        wa_ = va ? (wa_ | m) : (wa_ & ~m);
        wb_ = vb ? (wb_ | m) : (wb_ & ~m);
    }
};

// Word i of v read at width cw (masks the top word of cw).
Word extA(const Val& v, size_t i, int cw) {
    Word x = v.wa(i);
    if (i == wordsFor(cw) - 1 && (cw & 63)) x &= (Word(1) << (cw & 63)) - 1;
    return x;
}
Word extB(const Val& v, size_t i, int cw) {
    Word x = v.wb(i);
    if (i == wordsFor(cw) - 1 && (cw & 63)) x &= (Word(1) << (cw & 63)) - 1;
    return x;
}

enum class Op : uint8_t {
    Leaf, Const,
    Not, Neg, RedAnd, RedOr, RedXor, LNot,
    And, Or, Xor, LAnd, LOr, Add, Sub, Mul, Shl, Shr, Eq, Ne, Lt, Le, Gt, Ge,
    Cond, Select, Concat
};

}  // namespace

struct Expr {
    struct Node {
        Op op = Op::Const;
        int w = 1;
        int x = -1, y = -1, z = -1;  // children
        int slot = -1;               // Leaf: index into sigs
        int lo = 0;                  // Select: lowest bit (width gives the count)
        std::vector<int> kids;       // Concat, most significant first
        Val value;                   // Const
    };
    std::vector<Node> nodes;
    int root = -1;
    std::vector<int> sigs;  // signal index per leaf slot
};

int exprWidth(const Expr& e) { return e.nodes[size_t(e.root)].w; }
const std::vector<int>& exprSignals(const Expr& e) { return e.sigs; }

// ---------------------------------------------------------------- parsing

namespace {

struct ParseError {
    std::string msg;
    size_t pos;
};

struct Tok {
    enum Type { End, Ident, Quoted, Num, Punct } type = End;
    std::string s;
    size_t pos = 0;
};

bool identStart(char c) { return std::isalpha(uint8_t(c)) || c == '_'; }
bool identChar(char c) { return std::isalnum(uint8_t(c)) || c == '_' || c == '$' || c == '.'; }

std::vector<Tok> tokenize(const std::string& s) {
    std::vector<Tok> out;
    size_t i = 0;
    while (true) {
        while (i < s.size() && std::isspace(uint8_t(s[i]))) ++i;
        Tok t;
        t.pos = i;
        if (i >= s.size()) {
            out.push_back(t);
            return out;
        }
        const char c = s[i];
        auto isBase = [](char ch) { return std::strchr("bBoOdDhH", ch) && ch; };
        if (identStart(c)) {
            size_t j = i;
            while (j < s.size() && identChar(s[j])) ++j;
            t.type = Tok::Ident;
            t.s = s.substr(i, j - i);
            i = j;
        } else if (c == '"') {
            const size_t j = s.find('"', i + 1);
            if (j == std::string::npos) throw ParseError{"unterminated quoted name", i};
            t.type = Tok::Quoted;
            t.s = s.substr(i + 1, j - i - 1);
            i = j + 1;
        } else if (std::isdigit(uint8_t(c)) || c == '\'') {
            size_t j = i;
            while (j < s.size() && (std::isdigit(uint8_t(s[j])) || s[j] == '_')) ++j;
            if (j < s.size() && s[j] == '\'') {
                size_t k = j + 1;
                if (k < s.size() && (s[k] == 's' || s[k] == 'S')) ++k;
                if (k < s.size() && isBase(s[k])) {
                    ++k;
                    while (k < s.size() && (std::isxdigit(uint8_t(s[k])) || std::strchr("xXzZ?_", s[k]))) ++k;
                    j = k;
                } else if (j == i && k < s.size() && std::strchr("01xXzZ", s[k]) && (k + 1 >= s.size() || !identChar(s[k + 1]))) {
                    j = k + 1;  // '0 '1 'x 'z
                } else {
                    throw ParseError{"malformed number", i};
                }
            }
            t.type = Tok::Num;
            t.s = s.substr(i, j - i);
            i = j;
        } else {
            static const char* const kTwo[] = {"||", "&&", "==", "!=", "<=", ">=", "<<", ">>"};
            t.type = Tok::Punct;
            for (const char* op : kTwo)
                if (s.compare(i, 2, op) == 0) t.s = op;
            if (t.s.empty()) {
                if (!std::strchr("~!-+*&|^<>?:()[]{},", c)) throw ParseError{std::string("unexpected character '") + c + "'", i};
                t.s = std::string(1, c);
            }
            i += t.s.size();
        }
        out.push_back(t);
    }
}

std::string stripUnderscores(const std::string& s) {
    std::string r;
    for (char c : s)
        if (c != '_') r += c;
    return r;
}

bool parseDecimal(const std::string& digits, Word* out) {
    Word v = 0;
    if (digits.empty()) return false;
    for (char c : digits) {
        if (!std::isdigit(uint8_t(c))) return false;
        const Word d = Word(c - '0');
        if (v > (kOnes - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

int bitsNeeded(Word v) {
    int n = 1;
    while (n < 64 && (v >> n)) ++n;
    return n;
}

Val parseNumber(const Tok& t) {
    const std::string& s = t.s;
    Val v;
    if (s.size() == 2 && s[0] == '\'') {  // fill constant
        v.init(1);
        v.fill = true;
        const char c = char(std::tolower(uint8_t(s[1])));
        v.a[0] = (c == '1' || c == 'z');
        v.b[0] = (c == 'x' || c == 'z');
        return v;
    }
    const size_t q = s.find('\'');
    if (q == std::string::npos) {
        Word x;
        if (!parseDecimal(stripUnderscores(s), &x)) throw ParseError{"number too large (max 64 bits)", t.pos};
        v.init(bitsNeeded(x));
        v.a[0] = x;
        return v;
    }
    int size = -1;
    if (q > 0) {
        Word sz;
        if (!parseDecimal(stripUnderscores(s.substr(0, q)), &sz) || sz == 0 || sz > Word(kMaxWidth))
            throw ParseError{"bad constant size", t.pos};
        size = int(sz);
    }
    size_t k = q + 1;
    if (s[k] == 's' || s[k] == 'S') ++k;
    const char base = char(std::tolower(uint8_t(s[k])));
    const std::string digits = stripUnderscores(s.substr(k + 1));
    if (digits.empty()) throw ParseError{"missing digits in constant", t.pos};

    if (base == 'd') {
        const char d0 = char(std::tolower(uint8_t(digits[0])));
        if (digits.size() == 1 && (d0 == 'x' || d0 == 'z' || d0 == '?')) {
            v.init(size > 0 ? size : 1);
            for (int b = 0; b < v.w; ++b) v.setBit(b, d0 != 'x', 1);
            return v;
        }
        Word x;
        if (!parseDecimal(digits, &x)) throw ParseError{"bad decimal constant", t.pos};
        v.init(size > 0 ? size : bitsNeeded(x));
        v.a[0] = x;
        v.mask();
        return v;
    }
    const int bpd = base == 'b' ? 1 : base == 'o' ? 3 : 4;
    const int nbits = int(digits.size()) * bpd;
    if (nbits > kMaxWidth) throw ParseError{"constant too wide", t.pos};
    v.init(size > 0 ? size : nbits);
    int lastA = 0, lastB = 0;  // sym of the leftmost digit's top bit, for extension
    for (size_t di = 0; di < digits.size(); ++di) {
        const char c = char(std::tolower(uint8_t(digits[digits.size() - 1 - di])));
        int val = 0, symA = -1, symB = 0;
        if (c == 'x') symA = 0, symB = 1;
        else if (c == 'z' || c == '?') symA = 1, symB = 1;
        else {
            val = std::isdigit(uint8_t(c)) ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : 99;
            if (val >= (1 << bpd)) throw ParseError{std::string("invalid digit '") + c + "' in constant", t.pos};
        }
        for (int b = 0; b < bpd; ++b) {
            const int bit = int(di) * bpd + b;
            const int ba = symA >= 0 ? symA : (val >> b) & 1;
            const int bb = symA >= 0 ? symB : 0;
            if (bit < v.w) v.setBit(bit, ba, bb);
            lastA = ba;
            lastB = bb;
        }
    }
    if (lastB)  // leftmost digit x/z: extend with it, like Verilog
        for (int bit = nbits; bit < v.w; ++bit) v.setBit(bit, lastA, 1);
    return v;
}

std::string baseName(const std::string& leaf) {
    return leaf.substr(0, std::min(leaf.find(' '), leaf.find('[')));
}

class Parser {
public:
    Parser(const std::string& text, const Data& d) : d_(d), toks_(tokenize(text)) {}

    std::shared_ptr<Expr> run() {
        e_ = std::make_shared<Expr>();
        e_->root = parseTernary();
        if (peek().type != Tok::End) throw ParseError{"unexpected '" + peek().s + "'", peek().pos};
        return e_;
    }

private:
    const Tok& peek() const { return toks_[i_]; }
    bool isPunct(const char* p) const { return peek().type == Tok::Punct && peek().s == p; }
    Tok next() { return toks_[i_ < toks_.size() - 1 ? i_++ : i_]; }
    void expect(const char* p) {
        if (!isPunct(p)) throw ParseError{std::string("expected '") + p + "'", peek().pos};
        next();
    }
    Expr::Node& node(int n) { return e_->nodes[size_t(n)]; }
    int add(Expr::Node n, size_t pos) {
        if (n.w > kMaxWidth) throw ParseError{"result too wide", pos};
        e_->nodes.push_back(std::move(n));
        return int(e_->nodes.size()) - 1;
    }
    int width(int n) { return node(n).w; }

    int parseTernary() {
        const int c = parseBinary(1);
        if (!isPunct("?")) return c;
        const size_t pos = next().pos;
        const int t = parseTernary();
        expect(":");
        const int f = parseTernary();
        Expr::Node n;
        n.op = Op::Cond;
        n.x = c, n.y = t, n.z = f;
        n.w = std::max(width(t), width(f));
        return add(std::move(n), pos);
    }

    static int precedence(const Tok& t, Op* op) {
        if (t.type != Tok::Punct) return 0;
        struct P { const char* s; int prec; Op op; };
        static const P kOps[] = {
            {"||", 1, Op::LOr}, {"&&", 2, Op::LAnd}, {"|", 3, Op::Or}, {"^", 4, Op::Xor}, {"&", 5, Op::And},
            {"==", 6, Op::Eq}, {"!=", 6, Op::Ne}, {"<", 7, Op::Lt}, {"<=", 7, Op::Le}, {">", 7, Op::Gt},
            {">=", 7, Op::Ge}, {"<<", 8, Op::Shl}, {">>", 8, Op::Shr}, {"+", 9, Op::Add}, {"-", 9, Op::Sub},
            {"*", 10, Op::Mul}};
        for (const P& p : kOps)
            if (t.s == p.s) {
                *op = p.op;
                return p.prec;
            }
        return 0;
    }

    int parseBinary(int minPrec) {
        int lhs = parseUnary();
        while (true) {
            Op op = Op::Const;
            const int prec = precedence(peek(), &op);
            if (prec == 0 || prec < minPrec) return lhs;
            const size_t pos = next().pos;
            const int rhs = parseBinary(prec + 1);
            const int wx = width(lhs), wy = width(rhs);
            Expr::Node n;
            n.op = op;
            n.x = lhs, n.y = rhs;
            switch (op) {
                case Op::And: case Op::Or: case Op::Xor: n.w = std::max(wx, wy); break;
                case Op::Add: case Op::Sub: n.w = std::max(wx, wy) + 1; break;
                case Op::Mul:
                    if (wx > 64 || wy > 64) throw ParseError{"'*' operands must be at most 64 bits", pos};
                    n.w = wx + wy;
                    break;
                case Op::Shl: case Op::Shr: n.w = wx; break;
                default: n.w = 1; break;  // compares and logical ops
            }
            lhs = add(std::move(n), pos);
        }
    }

    int parseUnary() {
        static const std::pair<const char*, Op> kUnary[] = {
            {"~", Op::Not}, {"!", Op::LNot}, {"-", Op::Neg}, {"&", Op::RedAnd}, {"|", Op::RedOr}, {"^", Op::RedXor}};
        if (peek().type == Tok::Punct) {
            if (peek().s == "+") {  // unary plus: no-op
                next();
                return parseUnary();
            }
            for (const auto& [s, op] : kUnary)
                if (peek().s == s) {
                    const size_t pos = next().pos;
                    const int x = parseUnary();
                    Expr::Node n;
                    n.op = op;
                    n.x = x;
                    n.w = (op == Op::Not || op == Op::Neg) ? width(x) : 1;
                    return add(std::move(n), pos);
                }
        }
        return parsePostfix(parsePrimary());
    }

    int constIndex() {
        if (peek().type != Tok::Num) throw ParseError{"bit index must be a constant", peek().pos};
        const Tok t = next();
        const Val v = parseNumber(t);
        if (v.fill || v.hasXZ() || v.w > 31 || v.a[0] > Word(kMaxWidth)) throw ParseError{"bad bit index", t.pos};
        return int(v.a[0]);
    }

    int parsePostfix(int x) {
        while (isPunct("[")) {
            const size_t pos = next().pos;
            const int hi = constIndex();
            int lo = hi;
            if (isPunct(":")) {
                next();
                lo = constIndex();
            }
            expect("]");
            if (lo > hi) throw ParseError{"slice must be written [high:low]", pos};
            if (node(x).value.fill) throw ParseError{"cannot select bits of an unsized fill constant", pos};
            if (hi >= width(x))
                throw ParseError{"bit " + std::to_string(hi) + " is out of range (width " + std::to_string(width(x)) + ")", pos};
            Expr::Node n;
            n.op = Op::Select;
            n.x = x;
            n.lo = lo;
            n.w = hi - lo + 1;
            x = add(std::move(n), pos);
        }
        return x;
    }

    int parsePrimary() {
        const Tok t = peek();
        if (t.type == Tok::End) throw ParseError{"expression is incomplete", t.pos};
        if (isPunct("(")) {
            next();
            const int x = parseTernary();
            expect(")");
            return x;
        }
        if (isPunct("{")) {
            next();
            Expr::Node n;
            n.op = Op::Concat;
            n.w = 0;
            while (true) {
                const size_t pos = peek().pos;
                const int k = parseTernary();
                if (node(k).op == Op::Const && node(k).value.fill)
                    throw ParseError{"unsized fill constant not allowed in {...}", pos};
                n.kids.push_back(k);
                n.w += width(k);
                if (!isPunct(",")) break;
                next();
            }
            expect("}");
            return add(std::move(n), t.pos);
        }
        if (t.type == Tok::Num) {
            next();
            Expr::Node n;
            n.op = Op::Const;
            n.value = parseNumber(t);
            n.w = n.value.w;
            return add(std::move(n), t.pos);
        }
        if (t.type == Tok::Ident || t.type == Tok::Quoted) {
            next();
            const int sig = resolve(t);
            const Signal& s = d_.sigs[size_t(sig)];
            if (s.kind == Kind::Real) throw ParseError{"real signal '" + s.name + "' can't be used in expressions", t.pos};
            auto it = std::find(e_->sigs.begin(), e_->sigs.end(), sig);
            if (it == e_->sigs.end()) it = e_->sigs.insert(e_->sigs.end(), sig);
            Expr::Node n;
            n.op = Op::Leaf;
            n.slot = int(it - e_->sigs.begin());
            n.w = s.width;
            return add(std::move(n), t.pos);
        }
        throw ParseError{"unexpected '" + t.s + "'", t.pos};
    }

    int resolve(const Tok& t) {
        std::vector<int> exact, full, leaf;
        for (size_t i = 0; i < d_.sigs.size(); ++i) {
            const Signal& s = d_.sigs[i];
            if (s.name == t.s) exact.push_back(int(i));
            const std::string b = baseName(s.leaf);
            if (b == t.s) leaf.push_back(int(i));
            if ((s.scope.empty() ? b : s.scope + "." + b) == t.s) full.push_back(int(i));
        }
        for (const auto* c : {&exact, &full, &leaf}) {
            if (c->size() == 1) return c->front();
            if (c->size() > 1) {
                std::string msg = "'" + t.s + "' is ambiguous:";
                for (size_t k = 0; k < c->size() && k < 4; ++k) msg += (k ? ", " : " ") + d_.sigs[size_t((*c)[k])].name;
                if (c->size() > 4) msg += ", ...";
                if (t.type != Tok::Quoted) msg += " (use the full name, or quote the exact name)";
                throw ParseError{msg, t.pos};
            }
        }
        throw ParseError{"unknown signal '" + t.s + "'", t.pos};
    }

    const Data& d_;
    std::vector<Tok> toks_;
    size_t i_ = 0;
    std::shared_ptr<Expr> e_;
};

}  // namespace

std::shared_ptr<const Expr> compileExpr(const QString& text, const Data& data, ExprError* err) {
    const std::string s = text.toStdString();
    try {
        return Parser(s, data).run();
    } catch (const ParseError& pe) {
        if (err) {
            err->message = QString::fromStdString(pe.msg);
            err->pos = int(QString::fromUtf8(s.data(), qsizetype(std::min(pe.pos, s.size()))).size());
        }
        return nullptr;
    }
}

// ---------------------------------------------------------------- names

namespace {

bool plainIdentifier(const std::string& s) {
    if (s.empty() || !identStart(s[0])) return false;
    return std::all_of(s.begin(), s.end(), identChar);
}

std::string fullBase(const Signal& s) {
    const std::string b = baseName(s.leaf);
    return s.scope.empty() ? b : s.scope + "." + b;
}

// leaf/full name -> number of signals sharing it
struct NameCounts {
    std::unordered_map<std::string, int> leaf, full;
    explicit NameCounts(const Data& d) {
        for (const Signal& s : d.sigs) {
            ++leaf[baseName(s.leaf)];
            ++full[fullBase(s)];
        }
    }
};

std::string reference(const Signal& s, const NameCounts& c) {
    const std::string b = baseName(s.leaf), f = fullBase(s);
    if (c.leaf.at(b) == 1 && plainIdentifier(b)) return b;
    if (c.full.at(f) == 1 && plainIdentifier(f)) return f;
    return "\"" + s.name + "\"";
}

}  // namespace

QString exprReference(const Data& data, int sig) {
    if (sig < 0 || size_t(sig) >= data.sigs.size()) return {};
    return QString::fromStdString(reference(data.sigs[size_t(sig)], NameCounts(data)));
}

QStringList exprCompletions(const Data& data) {
    const NameCounts c(data);
    QStringList out;
    for (const Signal& s : data.sigs) {
        if (s.kind != Kind::Bits) continue;
        const std::string r = reference(s, c), f = fullBase(s);
        out << QString::fromStdString(r);
        if (f != r && c.full.at(f) == 1 && plainIdentifier(f)) out << QString::fromStdString(f);
    }
    out.removeDuplicates();
    out.sort(Qt::CaseInsensitive);
    return out;
}

// ---------------------------------------------------------------- evaluation

namespace {

enum Truth { False, True, Unknown };

Truth truth(const Val& v) {
    for (size_t i = 0; i < v.a.size(); ++i)
        if (v.a[i] & ~v.b[i]) return True;
    return v.hasXZ() ? Unknown : False;
}

void setTruth(Val& o, Truth t) {
    o.a[0] = t == True;
    o.b[0] = t == Unknown;
}

int compareKnown(const Val& x, const Val& y, int cw) {
    for (size_t i = wordsFor(cw); i-- > 0;) {
        const Word a = extA(x, i, cw), b = extA(y, i, cw);
        if (a != b) return a < b ? -1 : 1;
    }
    return 0;
}

void mul64(Word a, Word b, Word* lo, Word* hi) {
    const Word a0 = a & 0xffffffffu, a1 = a >> 32, b0 = b & 0xffffffffu, b1 = b >> 32;
    const Word p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const Word mid = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
    *lo = (mid << 32) | (p00 & 0xffffffffu);
    *hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

class Evaluator {
public:
    explicit Evaluator(const Expr& e) : e_(e), v_(e.nodes.size()), leafNodes_(e.sigs.size()) {
        for (size_t n = 0; n < e.nodes.size(); ++n) {
            const Expr::Node& nd = e.nodes[n];
            if (nd.op == Op::Const) {
                v_[n] = nd.value;
            } else {
                v_[n].init(nd.w);
                if (nd.op == Op::Leaf) {
                    v_[n].setAllX();  // before a signal's first change
                    leafNodes_[size_t(nd.slot)].push_back(n);
                }
            }
        }
    }

    void load(size_t slot, const Signal& s, size_t i) {
        for (size_t n : leafNodes_[slot]) {
            Val& v = v_[n];
            std::fill(v.a.begin(), v.a.end(), 0);
            std::fill(v.b.begin(), v.b.end(), 0);
            const uint8_t* p = s.value(i);
            for (int k = 0; k < s.width; ++k) {
                const int sym = (p[k >> 2] >> ((k & 3) * 2)) & 3;
                if (sym) v.setBit(k, sym & 1, sym >> 1);
            }
        }
    }

    const Val& run() {
        eval(e_.root);
        return v_[size_t(e_.root)];
    }

private:
    void eval(int ni) {
        const Expr::Node& n = e_.nodes[size_t(ni)];
        if (n.op == Op::Leaf || n.op == Op::Const) return;
        if (n.x >= 0) eval(n.x);
        if (n.y >= 0) eval(n.y);
        if (n.z >= 0) eval(n.z);
        for (int k : n.kids) eval(k);

        Val& o = v_[size_t(ni)];
        const Val* x = n.x >= 0 ? &v_[size_t(n.x)] : nullptr;
        const Val* y = n.y >= 0 ? &v_[size_t(n.y)] : nullptr;
        const size_t nw = o.a.size();
        switch (n.op) {
            case Op::Not:
                for (size_t i = 0; i < nw; ++i) {
                    const Word ax = x->wa(i), bx = x->wb(i);
                    o.a[i] = ~ax & ~bx;
                    o.b[i] = bx;
                }
                o.mask();
                break;
            case Op::And: case Op::Or: case Op::Xor:
                for (size_t i = 0; i < nw; ++i) {
                    const Word ax = x->wa(i), bx = x->wb(i), ay = y->wa(i), by = y->wb(i);
                    const Word k0x = ~ax & ~bx, k1x = ax & ~bx, k0y = ~ay & ~by, k1y = ay & ~by;
                    Word r0, r1;
                    if (n.op == Op::Xor) {
                        const Word u = bx | by;
                        o.a[i] = (ax ^ ay) & ~u;
                        o.b[i] = u;
                        continue;
                    }
                    if (n.op == Op::And) r0 = k0x | k0y, r1 = k1x & k1y;
                    else r1 = k1x | k1y, r0 = k0x & k0y;
                    o.a[i] = r1;
                    o.b[i] = ~(r0 | r1);
                }
                o.mask();
                break;
            case Op::Add: case Op::Sub: {
                if (x->hasXZ() || y->hasXZ()) { o.setAllX(); break; }
                const bool sub = n.op == Op::Sub;
                Word carry = sub ? 1 : 0;
                for (size_t i = 0; i < nw; ++i) {
                    const Word a = x->wa(i), b = sub ? ~y->wa(i) : y->wa(i);
                    const Word s = a + b;
                    const Word s2 = s + carry;
                    carry = Word(s < a) | Word(s2 < s);
                    o.a[i] = s2;
                    o.b[i] = 0;
                }
                o.mask();
                break;
            }
            case Op::Neg: {
                if (x->hasXZ()) { o.setAllX(); break; }
                Word carry = 1;
                for (size_t i = 0; i < nw; ++i) {
                    const Word s = ~x->wa(i) + carry;
                    carry = Word(carry && s == 0);
                    o.a[i] = s;
                    o.b[i] = 0;
                }
                o.mask();
                break;
            }
            case Op::Mul: {
                if (x->hasXZ() || y->hasXZ()) { o.setAllX(); break; }
                Word lo, hi;
                mul64(x->wa(0), y->wa(0), &lo, &hi);
                std::fill(o.b.begin(), o.b.end(), 0);
                o.a[0] = lo;
                if (nw > 1) o.a[1] = hi;
                o.mask();
                break;
            }
            case Op::Shl: case Op::Shr: {
                if (y->hasXZ()) { o.setAllX(); break; }
                Word amt = y->wa(0);
                for (size_t i = 1; i < y->a.size(); ++i)
                    if (y->a[i]) amt = kOnes;
                if (amt >= Word(o.w)) {
                    std::fill(o.a.begin(), o.a.end(), 0);
                    std::fill(o.b.begin(), o.b.end(), 0);
                    break;
                }
                const size_t ws = size_t(amt / 64);
                const int bs = int(amt % 64);
                auto src = [&](bool planeB, size_t j) -> Word {  // operand word j, limited to o's width
                    if (j >= nw) return 0;
                    return planeB ? extB(*x, j, o.w) : extA(*x, j, o.w);
                };
                for (int plane = 0; plane < 2; ++plane) {
                    std::vector<Word>& dst = plane ? o.b : o.a;
                    for (size_t i = 0; i < nw; ++i) {
                        Word r;
                        if (n.op == Op::Shl) {
                            r = i >= ws ? src(plane, i - ws) << bs : 0;
                            if (bs && i >= ws + 1) r |= src(plane, i - ws - 1) >> (64 - bs);
                        } else {
                            r = src(plane, i + ws) >> bs;
                            if (bs) r |= src(plane, i + ws + 1) << (64 - bs);
                        }
                        dst[i] = r;
                    }
                }
                o.mask();
                break;
            }
            case Op::Eq: case Op::Ne: case Op::Lt: case Op::Le: case Op::Gt: case Op::Ge: {
                if (x->hasXZ() || y->hasXZ()) { setTruth(o, Unknown); break; }
                const int c = compareKnown(*x, *y, std::max(x->w, y->w));
                bool r = false;
                switch (n.op) {
                    case Op::Eq: r = c == 0; break;
                    case Op::Ne: r = c != 0; break;
                    case Op::Lt: r = c < 0; break;
                    case Op::Le: r = c <= 0; break;
                    case Op::Gt: r = c > 0; break;
                    default: r = c >= 0; break;
                }
                setTruth(o, r ? True : False);
                break;
            }
            case Op::RedAnd: case Op::RedOr: case Op::RedXor: {
                const size_t xw = x->a.size();
                bool known0 = false, known1 = false, unk = false;
                int parity = 0;
                for (size_t i = 0; i < xw; ++i) {
                    const Word m = (i == xw - 1 && (x->w & 63)) ? (Word(1) << (x->w & 63)) - 1 : kOnes;
                    const Word a = x->a[i], b = x->b[i];
                    known0 |= (~a & ~b & m) != 0;
                    known1 |= (a & ~b) != 0;
                    unk |= b != 0;
                    for (Word t = a; t; t &= t - 1) parity ^= 1;
                }
                Truth t;
                if (n.op == Op::RedAnd) t = known0 ? False : unk ? Unknown : True;
                else if (n.op == Op::RedOr) t = known1 ? True : unk ? Unknown : False;
                else t = unk ? Unknown : parity ? True : False;
                setTruth(o, t);
                break;
            }
            case Op::LNot: {
                const Truth t = truth(*x);
                setTruth(o, t == Unknown ? Unknown : t == True ? False : True);
                break;
            }
            case Op::LAnd: case Op::LOr: {
                const Truth tx = truth(*x), ty = truth(*y);
                Truth t;
                if (n.op == Op::LAnd) t = (tx == False || ty == False) ? False : (tx == True && ty == True) ? True : Unknown;
                else t = (tx == True || ty == True) ? True : (tx == False && ty == False) ? False : Unknown;
                setTruth(o, t);
                break;
            }
            case Op::Cond: {
                const Truth c = truth(*x);
                const Val& tv = v_[size_t(n.y)];
                const Val& fv = v_[size_t(n.z)];
                for (size_t i = 0; i < nw; ++i) {
                    if (c == True) o.a[i] = tv.wa(i), o.b[i] = tv.wb(i);
                    else if (c == False) o.a[i] = fv.wa(i), o.b[i] = fv.wb(i);
                    else {  // unknown condition: keep bits both branches agree on
                        const Word ta = tv.wa(i), tb = tv.wb(i), fa = fv.wa(i), fb = fv.wb(i);
                        const Word same = ~(ta ^ fa) & ~tb & ~fb;
                        o.a[i] = ta & same;
                        o.b[i] = ~same;
                    }
                }
                o.mask();
                break;
            }
            case Op::Select:
                for (int k = 0; k < o.w; ++k) o.setBit(k, x->bitA(n.lo + k), x->bitB(n.lo + k));
                break;
            case Op::Concat: {
                int pos = 0;
                for (size_t ki = n.kids.size(); ki-- > 0;) {
                    const Val& kv = v_[size_t(n.kids[ki])];
                    for (int k = 0; k < kv.w; ++k) o.setBit(pos++, kv.bitA(k), kv.bitB(k));
                }
                break;
            }
            case Op::Leaf: case Op::Const: break;
        }
    }

    const Expr& e_;
    std::vector<Val> v_;
    std::vector<std::vector<size_t>> leafNodes_;
};

void pack(const Val& v, int w, std::vector<uint8_t>& out) {
    std::fill(out.begin(), out.end(), 0);
    for (int k = 0; k < w; ++k) {
        const int sym = v.bitA(k) | (v.bitB(k) << 1);
        out[size_t(k >> 2)] |= uint8_t(sym << ((k & 3) * 2));
    }
}

}  // namespace

std::shared_ptr<Signal> evaluateExpr(const Expr& e, const Data& data, const std::string& name, Progress* progress) {
    auto out = std::make_shared<Signal>();
    out->name = name;
    out->leaf = name;
    out->kind = Kind::Bits;
    out->width = exprWidth(e);
    out->stride = uint32_t((out->width + 3) / 4);

    Evaluator ev(e);
    std::vector<uint8_t> cur(out->stride), last;
    auto record = [&](uint64_t t) {
        pack(ev.run(), out->width, cur);
        if (!last.empty() && cur == last) return;
        out->times.push_back(t);
        out->data.insert(out->data.end(), cur.begin(), cur.end());
        last = cur;
    };

    const size_t nslots = e.sigs.size();
    if (nslots == 0) {  // constant expression
        record(0);
        return out;
    }
    std::vector<const Signal*> sig(nslots);
    std::vector<size_t> idx(nslots, 0);
    size_t total = 0, done = 0;
    for (size_t k = 0; k < nslots; ++k) {
        sig[k] = &data.sigs[size_t(e.sigs[k])];
        total += sig[k]->count();
    }

    // Merge the operands' change times; evaluate once per distinct time.
    for (size_t step = 1;; ++step) {
        uint64_t t = std::numeric_limits<uint64_t>::max();
        for (size_t k = 0; k < nslots; ++k)
            if (idx[k] < sig[k]->count()) t = std::min(t, sig[k]->times[idx[k]]);
        if (t == std::numeric_limits<uint64_t>::max()) break;
        for (size_t k = 0; k < nslots; ++k) {
            const size_t start = idx[k];
            while (idx[k] < sig[k]->count() && sig[k]->times[idx[k]] == t) ++idx[k];
            if (idx[k] != start) {
                ev.load(k, *sig[k], idx[k] - 1);
                done += idx[k] - start;
            }
        }
        record(t);
        if (progress && (step & 0xFFFF) == 0) {
            if (progress->cancel) return nullptr;
            progress->permille = int(done * 1000 / std::max<size_t>(total, 1));
        }
    }
    out->times.shrink_to_fit();
    out->data.shrink_to_fit();
    return out;
}

}  // namespace vcd
