#include "VcdData.h"

#include <QFile>

#include <algorithm>
#include <cstdlib>
#include <unordered_map>

namespace vcd {

size_t Signal::indexAt(uint64_t t) const {
    auto it = std::upper_bound(times.begin(), times.end(), t);
    if (it == times.begin()) return npos;
    return size_t(it - times.begin()) - 1;
}

size_t Signal::memoryBytes() const {
    return times.capacity() * sizeof(uint64_t) + data.capacity() + name.capacity() +
           scope.capacity() + leaf.capacity() + sizeof(Signal);
}

size_t Data::memoryBytes() const {
    size_t n = 0;
    for (const auto& s : sigs) n += s.memoryBytes();
    return n;
}

namespace {

inline bool isWs(char c) { return (unsigned char)c <= ' '; }

struct Lexer {
    const char* p;
    const char* end;
    bool next(const char*& b, const char*& e) {
        while (p < end && isWs(*p)) ++p;
        if (p >= end) return false;
        b = p;
        while (p < end && !isWs(*p)) ++p;
        e = p;
        return true;
    }
    // Collect tokens up to $end (exclusive).
    void untilEnd(std::vector<std::string>* out) {
        const char *b, *e;
        while (next(b, e)) {
            if (e - b == 4 && std::memcmp(b, "$end", 4) == 0) return;
            if (out) out->emplace_back(b, e);
        }
    }
};

inline bool tokEq(const char* b, const char* e, const char* lit) {
    size_t n = std::strlen(lit);
    return size_t(e - b) == n && std::memcmp(b, lit, n) == 0;
}

inline uint8_t sym(char c) {
    switch (c) {
        case '0': case 'l': case 'L': return S0;
        case '1': case 'h': case 'H': return S1;
        case 'z': case 'Z': return SZ;
        default: return SX;  // x, u, w, -
    }
}

// Id code -> group of signal indices (one id can alias several $vars).
// Ids up to 3 chars (the common case) use a flat table; longer ones a hash map.
class IdTable {
public:
    IdTable() : small_(95 * 95 * 95, -1) {}
    int find(const char* b, const char* e) const {
        int64_t c = code(b, e);
        if (c >= 0) return small_[size_t(c)];
        auto it = big_.find(std::string(b, e));
        return it == big_.end() ? -1 : it->second;
    }
    void add(const char* b, const char* e, int group) {
        int64_t c = code(b, e);
        if (c >= 0) small_[size_t(c)] = group;
        else big_[std::string(b, e)] = group;
    }

private:
    static int64_t code(const char* b, const char* e) {
        if (e - b > 3 || e == b) return -1;
        int64_t c = 0;
        for (; b < e; ++b) {
            unsigned char ch = (unsigned char)*b;
            if (ch < 33 || ch > 126) return -1;
            c = c * 95 + (ch - 32);
        }
        return c;
    }
    std::vector<int32_t> small_;
    std::unordered_map<std::string, int> big_;
};

// Encode a binary string (MSB first) into packed symbols with VCD left-extension.
void encodeBits(const char* b, const char* e, const Signal& s, uint8_t* out) {
    std::memset(out, 0, s.stride);
    const int len = int(e - b);
    const uint8_t first = len > 0 ? sym(b[0]) : uint8_t(SX);
    const uint8_t pad = first == S1 ? uint8_t(S0) : first;
    for (int k = 0; k < s.width; ++k) {
        uint8_t v = k < len ? sym(b[len - 1 - k]) : pad;
        out[k >> 2] |= uint8_t(v << ((k & 3) * 2));
    }
}

void append(Signal& s, uint64_t now, const uint8_t* v) {
    const size_t n = s.times.size();
    if (n && s.times.back() == now) {  // several changes in one timestep: last wins
        std::memcpy(&s.data[(n - 1) * s.stride], v, s.stride);
        return;
    }
    if (n && std::memcmp(&s.data[(n - 1) * s.stride], v, s.stride) == 0) return;  // no change
    s.times.push_back(now);
    s.data.insert(s.data.end(), v, v + s.stride);
}

}  // namespace

std::shared_ptr<Data> parse(const QString& path, Progress* progress, QString* error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = "Cannot open " + path + ": " + file.errorString();
        return nullptr;
    }
    const qint64 size = file.size();
    QByteArray fallback;
    const char* begin = reinterpret_cast<const char*>(size > 0 ? file.map(0, size) : nullptr);
    if (!begin) {  // e.g. pipes or filesystems without mmap
        fallback = file.readAll();
        begin = fallback.constData();
    }
    const char* end = begin + (fallback.isEmpty() ? size : fallback.size());

    auto data = std::make_shared<Data>();
    data->path = path;
    IdTable ids;
    std::vector<std::vector<uint32_t>> groups;
    std::vector<std::string> scope;
    std::vector<uint8_t> tmp(16);
    uint64_t now = 0;
    size_t tick = 0;

    Lexer lx{begin, end};
    const char *b, *e;
    std::vector<std::string> toks;

    while (lx.next(b, e)) {
        if (progress && (++tick & 0xFFFF) == 0) {
            progress->permille = int((b - begin) * 1000 / std::max<qint64>(1, end - begin));
            if (progress->cancel) {
                *error = "Cancelled";
                return nullptr;
            }
        }
        const char c = *b;
        if (c == '#') {
            uint64_t t = 0;
            for (const char* q = b + 1; q < e && *q >= '0' && *q <= '9'; ++q) t = t * 10 + uint64_t(*q - '0');
            now = t;
            data->endTime = std::max(data->endTime, now);
        } else if (c == 'b' || c == 'B') {
            const char *ib, *ie;
            if (!lx.next(ib, ie)) break;
            int g = ids.find(ib, ie);
            if (g < 0) continue;
            for (uint32_t si : groups[size_t(g)]) {
                Signal& s = data->sigs[si];
                if (s.kind != Kind::Bits) continue;
                encodeBits(b + 1, e, s, tmp.data());
                append(s, now, tmp.data());
            }
        } else if (c == 'r' || c == 'R') {
            const char *ib, *ie;
            if (!lx.next(ib, ie)) break;
            int g = ids.find(ib, ie);
            if (g < 0) continue;
            char buf[64];
            size_t len = std::min<size_t>(size_t(e - b - 1), sizeof buf - 1);
            std::memcpy(buf, b + 1, len);
            buf[len] = 0;
            double d = std::strtod(buf, nullptr);
            for (uint32_t si : groups[size_t(g)]) {
                Signal& s = data->sigs[si];
                if (s.kind == Kind::Real) append(s, now, reinterpret_cast<const uint8_t*>(&d));
            }
        } else if (c == 's' || c == 'S') {
            lx.next(b, e);  // string value: skip its id
        } else if (c == '$') {
            if (tokEq(b, e, "$scope")) {
                toks.clear();
                lx.untilEnd(&toks);
                scope.push_back(toks.size() > 1 ? toks[1] : "?");
            } else if (tokEq(b, e, "$upscope")) {
                lx.untilEnd(nullptr);
                if (!scope.empty()) scope.pop_back();
            } else if (tokEq(b, e, "$var")) {
                // $var <type> <size> <id> <ref> [range] $end
                toks.clear();
                lx.untilEnd(&toks);
                if (toks.size() < 4 || toks[0] == "string") continue;
                Signal s;
                s.kind = (toks[0] == "real" || toks[0] == "realtime") ? Kind::Real : Kind::Bits;
                s.width = s.kind == Kind::Real ? 64 : std::max(1, std::atoi(toks[1].c_str()));
                s.stride = s.kind == Kind::Real ? 8 : uint32_t((s.width + 3) / 4);
                for (size_t k = 0; k < scope.size(); ++k) s.scope += (k ? "." : "") + scope[k];
                s.leaf = toks[3];
                for (size_t k = 4; k < toks.size(); ++k) s.leaf += " " + toks[k];
                s.name = s.scope.empty() ? s.leaf : s.scope + "." + s.leaf;
                tmp.resize(std::max<size_t>(tmp.size(), s.stride));
                const char* ib = toks[2].data();
                const char* ie = ib + toks[2].size();
                int g = ids.find(ib, ie);
                if (g < 0) {
                    g = int(groups.size());
                    groups.emplace_back();
                    ids.add(ib, ie, g);
                }
                groups[size_t(g)].push_back(uint32_t(data->sigs.size()));
                data->sigs.push_back(std::move(s));
            } else if (tokEq(b, e, "$timescale")) {
                toks.clear();
                lx.untilEnd(&toks);
                for (auto& t : toks) data->timescale += t;
            } else if (tokEq(b, e, "$dumpvars") || tokEq(b, e, "$dumpall") || tokEq(b, e, "$dumpon") ||
                       tokEq(b, e, "$dumpoff") || tokEq(b, e, "$end")) {
                // value changes follow
            } else {
                lx.untilEnd(nullptr);  // $date, $version, $comment, $enddefinitions, ...
            }
        } else {
            // scalar change "1!", "x#", ...
            int g = ids.find(b + 1, e);
            if (g < 0) continue;
            const uint8_t v = sym(c);
            for (uint32_t si : groups[size_t(g)]) {
                Signal& s = data->sigs[si];
                if (s.kind != Kind::Bits) continue;
                if (s.width == 1) {
                    append(s, now, &v);
                } else {
                    encodeBits(b, b + 1, s, tmp.data());
                    append(s, now, tmp.data());
                }
            }
        }
    }

    if (data->sigs.empty()) {
        *error = "No signals found in " + path;
        return nullptr;
    }
    for (auto& s : data->sigs) {  // one at a time keeps peak memory low
        s.times.shrink_to_fit();
        s.data.shrink_to_fit();
    }
    if (progress) progress->permille = 1000;
    return data;
}

Signal extractBit(const Signal& bus, int b) {
    Signal r;
    r.scope = bus.scope;
    r.leaf = bus.baseLeaf() + "[" + std::to_string(b) + "]";
    r.name = bus.scope.empty() ? r.leaf : bus.scope + "." + r.leaf;
    r.width = 1;
    r.stride = 1;
    uint8_t last = 0xFF;
    for (size_t i = 0; i < bus.count(); ++i) {
        uint8_t v = bus.bit(i, b);
        if (v == last) continue;
        r.times.push_back(bus.times[i]);
        r.data.push_back(v);
        last = v;
    }
    r.times.shrink_to_fit();
    r.data.shrink_to_fit();
    return r;
}

}  // namespace vcd
