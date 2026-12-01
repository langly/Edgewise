// VCD data model + fast parser.
//
// Storage is compact: change times are uint64, values are packed 4-state
// symbols (2 bits per bit, 4 bits per byte) with a fixed per-signal stride.
// Reals are stored as 8-byte doubles.
#pragma once
#include <QString>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace vcd {

constexpr size_t npos = size_t(-1);

enum class Kind : uint8_t { Bits, Real };
enum Sym : uint8_t { S0 = 0, S1 = 1, SX = 2, SZ = 3 };

struct Signal {
    std::string name;   // full name incl. range, e.g. "top.cpu.pc [15:0]"
    std::string scope;  // "top.cpu"
    std::string leaf;   // "pc [15:0]"
    int width = 1;
    Kind kind = Kind::Bits;
    uint32_t stride = 1;  // bytes per stored value
    std::vector<uint64_t> times;
    std::vector<uint8_t> data;  // count() * stride bytes

    size_t count() const { return times.size(); }
    const uint8_t* value(size_t i) const { return data.data() + i * stride; }
    uint8_t bit(size_t i, int b) const { return (value(i)[b >> 2] >> ((b & 3) * 2)) & 3; }
    double real(size_t i) const { double d; std::memcpy(&d, value(i), 8); return d; }
    bool isBus() const { return kind == Kind::Real || width > 1; }

    // Index of the last change at or before t, or npos.
    size_t indexAt(uint64_t t) const;
    size_t memoryBytes() const;
    std::string baseLeaf() const { return leaf.substr(0, leaf.find(' ')); }  // "pc"
};

struct Data {
    QString path;
    std::string timescale;
    uint64_t endTime = 0;
    std::vector<Signal> sigs;
    size_t memoryBytes() const;
};

struct Progress {
    std::atomic<int> permille{0};
    std::atomic<bool> cancel{false};
};

// Parse a VCD file (memory-mapped). Safe to call from a worker thread.
// Returns nullptr on error/cancel and fills *error.
std::shared_ptr<Data> parse(const QString& path, Progress* progress, QString* error);

// A 1-bit signal holding bit `b` of a bus (only real changes are kept).
Signal extractBit(const Signal& bus, int b);

}  // namespace vcd
