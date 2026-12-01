#pragma once
#include "VcdData.h"

#include <QString>

enum class Radix { Hex, Dec, Signed, Bin };

const char* radixName(Radix r);           // "hex", "dec", "signed", "bin"
Radix radixFromName(const QString& name); // defaults to Hex

enum class ValueClass { Normal, AllX, AllZ, SomeXZ };
ValueClass classify(const vcd::Signal& s, size_t i);

// Text for value i of signal s in the given radix. Values containing x/z
// are shown in hex (with x/z digits) unless the radix is Bin.
QString formatValue(const vcd::Signal& s, size_t i, Radix r);
