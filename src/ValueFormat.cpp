#include "ValueFormat.h"

const char* radixName(Radix r) {
    switch (r) {
        case Radix::Dec: return "dec";
        case Radix::Signed: return "signed";
        case Radix::Bin: return "bin";
        default: return "hex";
    }
}

Radix radixFromName(const QString& n) {
    if (n == "dec") return Radix::Dec;
    if (n == "signed") return Radix::Signed;
    if (n == "bin") return Radix::Bin;
    return Radix::Hex;
}

ValueClass classify(const vcd::Signal& s, size_t i) {
    if (s.kind == vcd::Kind::Real) return ValueClass::Normal;
    bool allX = true, allZ = true, any = false;
    for (int k = 0; k < s.width; ++k) {
        uint8_t v = s.bit(i, k);
        allX &= v == vcd::SX;
        allZ &= v == vcd::SZ;
        any |= v >= vcd::SX;
        if (!allX && !allZ && any) break;
    }
    if (allX) return ValueClass::AllX;
    if (allZ) return ValueClass::AllZ;
    return any ? ValueClass::SomeXZ : ValueClass::Normal;
}

QString formatValue(const vcd::Signal& s, size_t i, Radix r) {
    static const char kSym[] = "01xz";
    if (s.kind == vcd::Kind::Real) return QString::number(s.real(i), 'g', 6);
    const int w = s.width;
    if (w == 1) return QString(QChar(kSym[s.bit(i, 0)]));

    const ValueClass vc = classify(s, i);
    if (vc == ValueClass::AllX) return "x";
    if (vc == ValueClass::AllZ) return "z";

    if (r == Radix::Bin) {
        QString out(w, '0');
        for (int k = 0; k < w; ++k) out[w - 1 - k] = QChar(kSym[s.bit(i, k)]);
        return out;
    }
    if (r == Radix::Hex || vc == ValueClass::SomeXZ || w > 64) {
        const int digits = (w + 3) / 4;
        QString out(digits, '0');
        for (int d = 0; d < digits; ++d) {
            int val = 0;
            bool anyXZ = false, allZ = true;
            for (int k = std::min(w, d * 4 + 4) - 1; k >= d * 4; --k) {
                uint8_t v = s.bit(i, k);
                anyXZ |= v >= vcd::SX;
                allZ &= v == vcd::SZ;
                val = val * 2 + (v == vcd::S1);
            }
            // nibble: all z -> 'z', any other x/z mix -> 'x', else the hex digit
            out[digits - 1 - d] = allZ ? QChar('z') : anyXZ ? QChar('x') : QChar("0123456789abcdef"[val]);
        }
        return out;
    }
    uint64_t v = 0;
    for (int k = w - 1; k >= 0; --k) v = (v << 1) | (s.bit(i, k) == vcd::S1);
    if (r == Radix::Signed && w < 64 && (v >> (w - 1)) & 1) return QString::number(int64_t(v) - (int64_t(1) << w));
    if (r == Radix::Signed && w == 64) return QString::number(int64_t(v));
    return QString::number(v);
}
