// apple_directions.cpp — see apple_directions.hpp. Claude 2026-12-19: line-by-line port of AppleDirections.java (test app
// iosmaps-nav-screens 99a9256) to C++; Java method names kept so the two can be read side by side. Network part:
// apple_directions_net.cpp (kept out of this file so the host golden harness needs no curl).
#include "apple_directions.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace iosmaps::core::directions {
namespace {
const char* const REQUEST = "geo.DirectionsRequest";
const char* const RESPONSE = "geo.DirectionsResponse";
const char* const PATH = "maps.path_codec.geo3.RoutingPathLeg";
const char* const COMPRESSED = "maps.path_codec.geo3.CompressedPath";
const char* const CAPS[] = {
    "supportsGuidanceEvents", "supportsGuidanceEventsInlineShields", "supportsNaturalGuidance",
    "supportsJunctionView", "supportsArrivalMapRegion", "supportsLicensePlateRestrictions",
    "supportsCongestionZones", "supportsWaypointRoutes", "supportsTrafficCameras",
    "supportsUserIncidentReports", "supportsSpeedTrapAnnouncements", "supportsAreaEventsEnhancements",
    "supportsSilentRouteUpdates", "replaceAccidentStringWithCrash", "supportsGuidanceEventImportanceInfo",
    "supportsRoadComplexities", "supportsDisablingProgressBarFromBannerButtons", "supportsLongShieldStrings"};

struct ProtoError : std::runtime_error { using std::runtime_error::runtime_error; };   // Java IOException

// ---- schema (data/directions_schema.json: {messages: {name: [[number, name, type, repeated, packed, ref]]}, enums}) ----
struct Field { int number = 0; std::string name; int type = 0; bool repeated = false, packed = false; std::string ref; };
struct Message { std::vector<Field> fields; std::unordered_map<int, std::size_t> byNumber; };
struct Enum { bool closed = false; std::unordered_map<int, std::string> names; std::unordered_map<std::string, int> numbers; };
struct Schema { std::unordered_map<std::string, Message> messages; std::unordered_map<std::string, Enum> enums; };

const Schema& schema() {
    static std::once_flag once;
    static std::unique_ptr<Schema> s;
    std::call_once(once, [] {
        auto out = std::make_unique<Schema>();
        const Json j = Json::parse(schemaText());
        for (const auto& [name, fields] : j.at("messages").items()) {
            Message m;
            for (const auto& f : fields) {
                Field x{f.at(0).get<int>(), f.at(1).get<std::string>(), f.at(2).get<int>(), f.at(3).get<bool>(), f.at(4).get<bool>(),
                        f.at(5).get<std::string>()};
                m.byNumber.emplace(x.number, m.fields.size());   // schema has one entry per number
                m.fields.push_back(std::move(x));
            }
            out->messages.emplace(name, std::move(m));
        }
        for (const auto& [name, e] : j.at("enums").items()) {
            Enum x; x.closed = e.at("closed").get<bool>();
            // Java iterates JSONObject keys to map a name to its number; names are unique per enum here.
            for (const auto& [num, vname] : e.at("values").items()) {
                const int n = std::stoi(num);
                x.names.emplace(n, vname.get<std::string>());
                x.numbers.emplace(vname.get<std::string>(), n);
            }
            out->enums.emplace(name, std::move(x));
        }
        s = std::move(out);
    });
    return *s;
}
const Message& fields(const std::string& type) {
    const auto& m = schema().messages;
    const auto it = m.find(type);
    if (it == m.end()) throw std::invalid_argument("unknown message " + type);
    return it->second;
}
bool hasField(const std::string& type, const std::string& name) {
    for (const auto& f : fields(type).fields) if (f.name == name) return true;
    return false;
}
int wireType(int kind) {
    return kind == 1 || kind == 6 || kind == 16 ? 1 : kind == 2 || kind == 7 || kind == 15 ? 5
         : kind == 9 || kind == 11 || kind == 12 ? 2 : 0;
}
bool packable(int kind) { return kind != 9 && kind != 11 && kind != 12; }

// ---- base64 (java.util.Base64 basic, with padding) ----
std::string base64(const std::uint8_t* p, std::size_t n) {
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out; out.reserve((n + 2) / 3 * 4);
    for (std::size_t i = 0; i < n; i += 3) {
        const std::uint32_t v = (std::uint32_t(p[i]) << 16) | (i + 1 < n ? std::uint32_t(p[i + 1]) << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        out += A[(v >> 18) & 63]; out += A[(v >> 12) & 63];
        out += i + 1 < n ? A[(v >> 6) & 63] : '='; out += i + 2 < n ? A[v & 63] : '=';
    }
    return out;
}
std::vector<std::uint8_t> unbase64(const std::string& s) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    std::uint32_t acc = 0; int bits = 0;
    for (char c : s) {
        if (c == '=') break;
        const int v = val(c);
        if (v < 0) throw std::invalid_argument("bad base64");
        acc = (acc << 6) | std::uint32_t(v); bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back(std::uint8_t((acc >> bits) & 0xFF)); }
    }
    return out;
}

// ---- protobuf wire reader (CodedInputStream subset) ----
class Reader {
public:
    Reader(const std::uint8_t* p, std::size_t n) : p_(p), end_(n) {}
    bool atEnd() const { return pos_ >= limit(); }
    std::uint64_t varint() {
        std::uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            const std::uint8_t b = byte();
            v |= std::uint64_t(b & 0x7F) << shift;
            if (!(b & 0x80)) return v;
        }
        throw ProtoError("malformed varint");
    }
    std::uint32_t tag() {
        if (atEnd()) return 0;
        const auto t = std::uint32_t(varint());
        if ((t >> 3) == 0) throw ProtoError("invalid tag");
        return t;
    }
    std::uint32_t fixed32() { std::uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= std::uint32_t(byte()) << (8 * i); return v; }
    std::uint64_t fixed64() { std::uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= std::uint64_t(byte()) << (8 * i); return v; }
    std::pair<const std::uint8_t*, std::size_t> bytes() {
        const std::uint64_t n = varint();
        if (n > limit() - pos_) throw ProtoError("truncated message");
        const auto* at = p_ + pos_; pos_ += std::size_t(n);
        return {at, std::size_t(n)};
    }
    std::size_t pushLimit(std::uint64_t n) {
        if (n > limit() - pos_) throw ProtoError("truncated message");
        const std::size_t old = limit_; limit_ = pos_ + std::size_t(n); return old;
    }
    void popLimit(std::size_t old) { limit_ = old; }
    std::size_t untilLimit() const { return limit() - pos_; }
    // CodedInputStream.skipField: false on END_GROUP.
    bool skipField(std::uint32_t t) {
        switch (t & 7) {
            case 0: varint(); return true;
            case 1: fixed64(); return true;
            case 2: bytes(); return true;
            case 3: {
                for (;;) {
                    const std::uint32_t inner = tag();
                    if (inner == 0 || !skipField(inner)) break;
                }
                const std::uint32_t endTag = ((t >> 3) << 3) | 4;
                if (lastTag_ != endTag) throw ProtoError("invalid end tag");
                return true;
            }
            case 4: lastTag_ = t; return false;
            case 5: fixed32(); return true;
            default: throw ProtoError("invalid wire type");
        }
    }
private:
    std::size_t limit() const { return limit_ == npos ? end_ : limit_; }
    std::uint8_t byte() { if (pos_ >= limit()) throw ProtoError("truncated message"); return p_[pos_++]; }
    static constexpr std::size_t npos = std::numeric_limits<std::size_t>::max();
    const std::uint8_t* p_; std::size_t end_, pos_ = 0, limit_ = npos; std::uint32_t lastTag_ = 0;
};

// ---- numbers as Python json_format / Java port ----
Json jsonFloat(double d) {
    if (std::isnan(d)) return "NaN";
    if (d == std::numeric_limits<double>::infinity()) return "Infinity";
    if (d == -std::numeric_limits<double>::infinity()) return "-Infinity";
    return d;
}
// float32: the shortest of 6..9 significant decimal digits (half-even on the exact value) that gives back the same float.
Json shortestFloat(float f) {
    if (!std::isfinite(f)) return jsonFloat(f);
    if (f == 0) return double(f);
    char buf[64];
    for (int precision = 6; precision <= 9; ++precision) {
        std::snprintf(buf, sizeof buf, "%.*e", precision - 1, double(f));
        const double d = std::strtod(buf, nullptr);
        if (float(d) == f) return d;
    }
    throw std::logic_error("float32 round trip");
}
double rounded(double value, int digits) {   // BigDecimal(value).setScale(digits, HALF_EVEN).doubleValue()
    if (value == 0) return value;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", digits, value);
    return std::strtod(buf, nullptr);
}
bool validUtf8(const std::uint8_t* s, std::size_t n) {
    for (std::size_t i = 0; i < n;) {
        const std::uint8_t c = s[i];
        std::size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!len || i + len > n) return false;
        std::uint32_t cp = len == 1 ? c : len == 2 ? c & 0x1F : len == 3 ? c & 0x0F : c & 0x07;
        for (std::size_t k = 1; k < len; ++k) { if ((s[i + k] & 0xC0) != 0x80) return false; cp = (cp << 6) | (s[i + k] & 0x3F); }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += len;
    }
    return true;
}

void merge(Json& a, const Json& b) {
    for (const auto& [k, v] : b.items()) {
        auto it = a.find(k);
        if (it != a.end() && it->is_object() && v.is_object()) merge(*it, v);
        else if (it != a.end() && it->is_array() && v.is_array()) for (const auto& x : v) it->push_back(x);
        else a[k] = v;
    }
}

Json decodeMessage(const std::string& type, Reader& in, int depth);

// readScalar: a JSON value, or a discarded value for an unknown number of a closed enum.
Json readScalar(Reader& in, const Field& f, int depth) {
    switch (f.type) {
        case 1: { const std::uint64_t v = in.fixed64(); double d; std::memcpy(&d, &v, 8); return jsonFloat(d); }
        case 2: { const std::uint32_t v = in.fixed32(); float x; std::memcpy(&x, &v, 4); return shortestFloat(x); }
        case 3: return std::to_string(std::int64_t(in.varint()));
        case 4: return std::to_string(in.varint());
        case 5: return std::int32_t(std::uint32_t(in.varint()));
        case 6: return std::to_string(in.fixed64());
        case 7: return std::uint64_t(in.fixed32());
        case 8: return in.varint() != 0;
        case 9: {
            const auto [p, n] = in.bytes();
            if (!validUtf8(p, n)) throw ProtoError("invalid UTF-8");
            return std::string(reinterpret_cast<const char*>(p), n);
        }
        case 11: { const auto [p, n] = in.bytes(); Reader sub(p, n); return decodeMessage(f.ref, sub, depth + 1); }
        case 12: { const auto [p, n] = in.bytes(); return base64(p, n); }
        case 13: return std::uint64_t(std::uint32_t(in.varint()));
        case 14: {
            const int v = std::int32_t(std::uint32_t(in.varint()));
            const auto& e = schema().enums.at(f.ref);
            const auto it = e.names.find(v);
            if (it != e.names.end()) return it->second;
            return e.closed ? Json(Json::value_t::discarded) : Json(v);
        }
        case 15: return std::int32_t(in.fixed32());
        case 16: return std::to_string(std::int64_t(in.fixed64()));
        case 17: { const auto u = std::uint32_t(in.varint()); return std::int32_t((u >> 1) ^ (~(u & 1) + 1)); }
        case 18: { const auto u = in.varint(); return std::to_string(std::int64_t((u >> 1) ^ (~(u & 1) + 1))); }
        default: throw ProtoError("Unsupported protobuf type " + std::to_string(f.type));
    }
}
void addDecoded(Json& out, const Field& f, Json value) {
    if (value.is_discarded()) return;
    Json& a = out[f.name];
    if (!a.is_array()) a = Json::array();
    a.push_back(std::move(value));
}
Json decodeMessage(const std::string& type, Reader& in, int depth) {
    if (depth > 100) throw ProtoError("Protobuf recursion limit");
    const Message& m = fields(type);
    Json out = Json::object();
    while (!in.atEnd()) {
        const std::uint32_t tag = in.tag();
        if (tag == 0) break;
        const int number = int(tag >> 3), wire = int(tag & 7);
        const auto it = m.byNumber.find(number);
        if (it == m.byNumber.end()) { if (!in.skipField(tag)) throw ProtoError("Unexpected end group"); continue; }
        const Field& f = m.fields[it->second];
        const int expected = wireType(f.type);
        if (wire != expected && !(f.repeated && wire == 2 && packable(f.type))) {
            if (!in.skipField(tag)) throw ProtoError("Unexpected end group");
            continue;
        }
        if (f.repeated && wire == 2 && packable(f.type)) {
            const std::size_t old = in.pushLimit(in.varint() & 0xFFFFFFFFull);   // readRawVarint32
            while (in.untilLimit() > 0) addDecoded(out, f, readScalar(in, f, depth));
            in.popLimit(old);
        } else {
            Json value = readScalar(in, f, depth);
            if (value.is_discarded()) continue;   // closed enum unknown: protobuf treats it as an unknown field
            if (f.repeated) addDecoded(out, f, std::move(value));
            else if (f.type == 11 && out.contains(f.name)) merge(out[f.name], value);
            else out[f.name] = std::move(value);
        }
    }
    return out;
}

// ---- protobuf wire writer (CodedOutputStream subset) ----
void putVarint(std::vector<std::uint8_t>& o, std::uint64_t v) { while (v >= 0x80) { o.push_back(std::uint8_t(v | 0x80)); v >>= 7; } o.push_back(std::uint8_t(v)); }
void putFixed32(std::vector<std::uint8_t>& o, std::uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back(std::uint8_t(v >> (8 * i))); }
void putFixed64(std::vector<std::uint8_t>& o, std::uint64_t v) { for (int i = 0; i < 8; ++i) o.push_back(std::uint8_t(v >> (8 * i))); }
void putTag(std::vector<std::uint8_t>& o, int number, int wire) { putVarint(o, std::uint64_t(std::uint32_t(number << 3 | wire))); }
void putBytes(std::vector<std::uint8_t>& o, const std::vector<std::uint8_t>& b) { putVarint(o, b.size()); o.insert(o.end(), b.begin(), b.end()); }
std::int64_t asInt64(const Json& v) { return v.is_string() ? std::stoll(v.get<std::string>()) : v.is_number_float() ? std::int64_t(v.get<double>()) : v.get<std::int64_t>(); }
std::uint64_t asUInt64(const Json& v) { return v.is_string() ? std::stoull(v.get<std::string>()) : v.get<std::uint64_t>(); }
std::int32_t asInt32(const Json& v) { return std::int32_t(v.is_number_float() ? std::int64_t(v.get<double>()) : v.get<std::int64_t>()); }   // Number.intValue()
double asDouble(const Json& v) { return v.get<double>(); }

void writeScalar(std::vector<std::uint8_t>& o, const Field& f, Json v) {
    if (f.type == 14 && v.is_string()) {
        const auto& e = schema().enums.at(f.ref);
        const auto it = e.numbers.find(v.get<std::string>());
        if (it == e.numbers.end()) throw std::invalid_argument("Unknown enum " + v.get<std::string>());
        v = it->second;
    }
    switch (f.type) {
        case 1: { const double d = asDouble(v); std::uint64_t u; std::memcpy(&u, &d, 8); putFixed64(o, u); break; }
        case 2: { const float x = float(asDouble(v)); std::uint32_t u; std::memcpy(&u, &x, 4); putFixed32(o, u); break; }
        case 3: putVarint(o, std::uint64_t(asInt64(v))); break;
        case 4: putVarint(o, asUInt64(v)); break;
        case 5: case 14: putVarint(o, std::uint64_t(std::int64_t(asInt32(v)))); break;   // negative int32: 10 bytes
        case 6: putFixed64(o, asUInt64(v)); break;
        case 7: putFixed32(o, std::uint32_t(asInt32(v))); break;
        case 8: putVarint(o, v.get<bool>() ? 1 : 0); break;
        case 9: { const auto s = v.get<std::string>(); putVarint(o, s.size()); o.insert(o.end(), s.begin(), s.end()); break; }
        case 11: putBytes(o, encode(f.ref, v)); break;
        case 12: putBytes(o, unbase64(v.get<std::string>())); break;
        case 13: putVarint(o, std::uint32_t(asInt32(v))); break;
        case 15: putFixed32(o, std::uint32_t(asInt32(v))); break;
        case 16: putFixed64(o, std::uint64_t(asInt64(v))); break;
        case 17: { const std::int32_t x = asInt32(v); putVarint(o, std::uint32_t((std::uint32_t(x) << 1) ^ std::uint32_t(x >> 31))); break; }
        case 18: { const std::int64_t x = asInt64(v); putVarint(o, (std::uint64_t(x) << 1) ^ std::uint64_t(x >> 63)); break; }
        default: throw ProtoError("Unsupported protobuf type " + std::to_string(f.type));
    }
}

// ---- Python dict/list helpers (Java port names) ----
const Json kEmptyObject = Json::object();
const Json kEmptyArray = Json::array();
Json value(const Json& o, const std::string& k, const Json& fallback) {
    if (o.is_object()) { const auto it = o.find(k); if (it != o.end()) return *it; }
    return fallback;
}
Json opt(const Json& o, const std::string& k) { return value(o, k, nullptr); }
const Json& object(const Json& o, const std::string& k) {
    if (o.is_object()) { const auto it = o.find(k); if (it != o.end() && it->is_object()) return *it; }
    return kEmptyObject;
}
const Json& list(const Json& o, const std::string& k) {
    if (o.is_object()) { const auto it = o.find(k); if (it != o.end() && it->is_array()) return *it; }
    return kEmptyArray;
}
std::vector<Json*> objects(Json& o, const std::string& k) {
    std::vector<Json*> out;
    if (!o.is_object()) return out;
    const auto it = o.find(k);
    if (it == o.end() || !it->is_array()) return out;
    for (auto& x : *it) if (x.is_object()) out.push_back(&x);
    return out;
}
std::vector<const Json*> objects(const Json& o, const std::string& k) {
    std::vector<const Json*> out;
    for (const auto& x : list(o, k)) if (x.is_object()) out.push_back(&x);
    return out;
}
double numberD(const Json& n) { return n.is_string() ? double(std::stoll(n.get<std::string>())) : n.get<double>(); }
std::int64_t numberL(const Json& n) {   // Number.longValue()
    if (n.is_string()) return std::stoll(n.get<std::string>());
    if (n.is_number_float()) { const double d = n.get<double>(); return std::isnan(d) ? 0 : std::int64_t(d); }
    if (n.is_number_unsigned()) return std::int64_t(n.get<std::uint64_t>());
    return n.get<std::int64_t>();
}
double numberD(const Json& o, const std::string& k, double fallback) {
    const auto it = o.is_object() ? o.find(k) : o.end();
    return it == o.end() || it->is_null() ? fallback : numberD(*it);
}
std::int64_t numberL(const Json& o, const std::string& k, std::int64_t fallback) {
    const auto it = o.is_object() ? o.find(k) : o.end();
    return it == o.end() || it->is_null() ? fallback : numberL(*it);
}
// Object.toString() of a ProtoJSON scalar (Java Integer/Long/Double/String/Boolean).
std::string javaString(const Json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
    if (v.is_null()) return "null";
    if (v.is_number_integer()) return std::to_string(v.get<std::int64_t>());
    if (v.is_number_unsigned()) return std::to_string(v.get<std::uint64_t>());
    if (v.is_number_float()) { char b[40]; std::snprintf(b, sizeof b, "%.17g", v.get<double>()); return b; }
    return v.dump();
}
std::string text(const Json& o, const std::string& k, const std::string& fallback) {
    const auto it = o.is_object() ? o.find(k) : o.end();
    return it == o.end() || it->is_null() ? fallback : javaString(*it);
}
std::vector<std::uint8_t> blob(const Json& o, const std::string& k) {
    const auto it = o.is_object() ? o.find(k) : o.end();
    return it == o.end() || it->is_null() ? std::vector<std::uint8_t>{} : unbase64(javaString(*it));
}
bool truth(const Json& v) {
    if (v.is_null() || v.is_discarded()) return false;
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_string()) return !v.get<std::string>().empty();
    if (v.is_number()) return v.get<double>() != 0;
    if (v.is_array() || v.is_object()) return !v.empty();
    return true;
}
std::string clean(const std::string& s) {   // drop Apple TTS markup: ESC '\' [^\]* '\'
    std::string out; out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == '\\') {
            const std::size_t close = s.find('\\', i + 2);
            if (close != std::string::npos) { i = close + 1; continue; }
        }
        out += s[i++];
    }
    return out;
}
Json shortName(const Json& o) {
    if (o.is_string()) {
        const auto s = o.get<std::string>();
        for (const char* prefix : {"GUIDANCE_EVENT_TYPE_", "LANE_ARROWHEAD_CATEGORY_"})
            if (s.rfind(prefix, 0) == 0) return s.substr(std::strlen(prefix));
    }
    return o;
}
std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
    return s;
}
std::string first(const Json& commands) {
    for (const auto& c : commands) {
        if (!c.is_object()) continue;
        for (const auto& f : list(c, "formatStrings")) { const std::string s = f.is_string() ? f.get<std::string>() : ""; if (!s.empty()) return s; }
    }
    return "";
}

// ---- Apple bit streams (pathcodec / basicpoints) ----
struct Bits {
    const std::vector<std::uint8_t>& bytes; bool little; std::size_t pos = 0;
    std::int64_t read(int count) {
        if (count < 0 || count > 63 || pos + std::size_t(count) > bytes.size() * 8) throw ProtoError("Truncated path bitstream");
        std::int64_t value = 0;
        for (int i = 0; i < count; ++i, ++pos)
            value = (value << 1) | ((bytes[pos >> 3] >> (little ? pos & 7 : 7 - (pos & 7))) & 1);
        return value;
    }
    std::int64_t signedRead(int count) {
        const std::int64_t value = read(count);
        return count > 0 && (value & (std::int64_t(1) << (count - 1))) ? value - (std::int64_t(1) << count) : value;
    }
    std::int64_t rice(int k) { std::int64_t q = 0; while (read(1) != 0) ++q; return (q << k) + read(k); }
};
std::vector<std::int64_t> signedStream(const Json& r, int n, bool perValueSign) {
    std::vector<std::int64_t> out(std::size_t(std::max(n, 1)));
    std::int64_t value = numberL(r, "first_value", 0); out[0] = value;
    if (n < 2) return out;
    const auto data = blob(r, "delta_values");
    Bits bits{data, true};
    const int k = int(bits.read(5));
    int last = 0; std::size_t j = 0;
    const Json& changes = list(r, "delta_sign_change");
    bool neg = value < 0;
    for (int i = 1; i < n; ++i) {
        if (perValueSign) neg = bits.read(1) != 0;
        else if (j < changes.size() && i - last == numberL(changes[j])) { neg = !neg; last = i; ++j; }
        const std::int64_t d = bits.rice(k);
        value += neg ? -d : d; out[std::size_t(i)] = value;
    }
    return out;
}
struct Point { double lat, lng; bool hasElevation = false; std::int64_t elevation = 0; bool hasSupport = false; std::int64_t supportDistance = 0; };

std::vector<Point> decodePath(const std::vector<std::uint8_t>& bytes) {
    const Json pl = decode(PATH, bytes.data(), bytes.size());
    std::vector<Point> points;
    const auto plain = objects(pl, "point");
    if (!plain.empty()) {
        for (const Json* p : plain) {
            const Json& loc = object(*p, "location");
            Point pt{numberD(loc, "latE7", 0) / 1e7, numberD(loc, "lngE7", 0) / 1e7};
            pt.hasElevation = true; pt.elevation = numberL(*p, "elevation_cm", 0);
            points.push_back(pt);
        }
        return points;
    }
    const auto cb = blob(pl, "compressed_path");
    const Json c = decode(COMPRESSED, cb.data(), cb.size());
    const int n = int(numberL(c, "num_points", 0));
    const Json& common = object(c, "common_point_data");
    const auto lat = signedStream(object(common, "lat_e7"), n, false);
    const auto lng = signedStream(object(common, "lng_e7"), n, false);
    const bool hasEle = common.contains("elevation_cm");
    std::vector<std::int64_t> ele;
    if (hasEle) ele = signedStream(object(common, "elevation_cm"), n, true);
    for (int i = 0; i < n; ++i) {
        Point pt{double(lat[std::size_t(i)]) / 1e7, double(lng[std::size_t(i)]) / 1e7};
        if (hasEle) { pt.hasElevation = true; pt.elevation = ele[std::size_t(i)]; }
        points.push_back(pt);
    }
    const Json& support = object(c, "support_point_data");
    const Json& indexes = list(support, "index");
    const Json& deltas = list(support, "delta_distance");
    std::int64_t index = 0, dist = 0;
    for (std::size_t j = 0; j < indexes.size(); ++j) {
        index = j == 0 ? numberL(indexes[j]) : index + numberL(indexes[j]);
        if (index >= n) break;
        if (j < deltas.size()) dist += numberL(deltas[j]);
        points[std::size_t(index)].hasSupport = true; points[std::size_t(index)].supportDistance = dist;
    }
    return points;
}
Json basicPoints(const std::vector<std::uint8_t>& bytes) {
    Bits bits{bytes, false};
    Json out = Json::array();
    while (std::int64_t(bytes.size()) * 8 - std::int64_t(bits.pos) > 82) {
        const int n = int(bits.read(18)), w = int(bits.read(5));
        std::int64_t lat = bits.signedRead(30), lng = bits.signedRead(30);
        out.push_back(Json::array({rounded(double(lat) / 1e6, 6), rounded(double(lng) / 1e6, 6)}));
        for (int i = 0; i < n; ++i) {
            if (w != 0) { lat += bits.signedRead(w); lng += bits.signedRead(w); }
            out.push_back(Json::array({rounded(double(lat) / 1e6, 6), rounded(double(lng) / 1e6, 6)}));
        }
    }
    return out;
}
constexpr double kPi = 3.14159265358979323846;
double toRadians(double d) { return d / 180.0 * kPi; }   // Math.toRadians
std::vector<double> pathCum(const std::vector<Point>& pts) {
    std::vector<double> geo(pts.size(), 0.0);
    std::vector<std::size_t> anchors;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const Point& b = pts[i];
        if (i > 0) {
            const Point& a = pts[i - 1];
            const double p1 = toRadians(a.lat), p2 = toRadians(b.lat);
            const double dp = p2 - p1, dl = toRadians(b.lng - a.lng);
            const double x = std::sin(dp / 2), y = std::sin(dl / 2);
            geo[i] = geo[i - 1] + 2 * 637100000.0 * std::asin(std::sqrt(x * x + std::cos(p1) * std::cos(p2) * y * y));
        }
        if (b.hasSupport) anchors.push_back(i);
    }
    if (anchors.size() < 2) return geo;
    std::vector<double> cum = geo;
    for (std::size_t j = 1; j < anchors.size(); ++j) {
        const std::size_t i0 = anchors[j - 1], i1 = anchors[j];
        const std::int64_t d0 = pts[i0].supportDistance, d1 = pts[i1].supportDistance;
        const double g = geo[i1] - geo[i0];
        for (std::size_t i = i0; i <= i1; ++i) cum[i] = double(d0) + (g > 0 ? (geo[i] - geo[i0]) / g * double(d1 - d0) : 0);
    }
    const std::size_t last = anchors.back();
    const std::int64_t d = pts[last].supportDistance;
    for (std::size_t i = last; i < pts.size(); ++i) cum[i] = double(d) + geo[i] - geo[last];
    return cum;
}

// "STEP_MANEUVER_TYPE_LEFT_TURN" -> 1, Apple's own number (nav camera's maneuver classes); 0 = unknown.
int maneuverNumber(const Json& name) {
    const auto& e = schema().enums.at("geo.StepManeuverType").numbers;
    const auto it = name.is_string() ? e.find(name.get<std::string>()) : e.end();
    return it == e.end() ? 0 : it->second;
}

void enrich(Json& route, bool keepLine = false) {   // keepLine: a trip update sends the raw line back
    const Json& basics = list(route, "basicPoints");
    if (!basics.empty()) route["polyline"] = basicPoints(unbase64(javaString(basics[0])));
    route.erase("basicPoints");
    const auto path = blob(route, "pathLeg");
    if (!path.empty()) {
        const auto pts = decodePath(path);
        Json line = Json::array(), ele = Json::array(), distances = Json::array();
        for (const auto& p : pts) {
            line.push_back(Json::array({rounded(p.lat, 7), rounded(p.lng, 7)}));
            ele.push_back(p.hasElevation ? Json(p.elevation) : Json(nullptr));
        }
        route["polyline"] = line;
        if (!pts.empty() && pts[0].hasElevation) route["elevationCm"] = ele;
        const auto cum = pathCum(pts);
        for (double d : cum) distances.push_back(std::int64_t(std::nearbyint(d)));
        route["pathDistanceCm"] = distances;
        std::int64_t acc = 0; std::size_t k = 0;
        for (Json* step : objects(route, "steps")) {
            acc += numberL(*step, "distanceCm", 0);
            while (k + 1 < cum.size() && cum[k] < double(acc)) ++k;
            (*step)["pathEndIndex"] = std::int64_t(k);
            if (!step->contains("distanceMeters")) (*step)["distanceMeters"] = numberD(*step, "distanceCm", 0) / 100;
        }
        if (!keepLine) route.erase("pathLeg");
    }
    Json spoken = Json::array();
    for (const Json* e : objects(std::as_const(route), "guidanceEvents")) if (e->contains("spokenGuidance"))
        for (const Json* a : objects(object(*e, "spokenGuidance"), "announcements")) {
            for (const auto& s : list(*a, "formatStrings"))
                spoken.push_back({{"start", value(*e, "startValidDistance", 0)}, {"end", value(*e, "endValidDistance", 0)},
                                  {"text", clean(javaString(s))}});
        }
    route["spokenText"] = spoken;
}

// ---- phonetic alignment (_legs / _route_key / _align) ----
std::vector<const Json*> legs(const Json& j) {
    std::vector<const Json*> out;
    for (const Json* w : objects(j, "waypointRoutes")) { const auto ls = objects(*w, "routeLegs"); out.insert(out.end(), ls.begin(), ls.end()); }
    return out.empty() ? objects(j, "routes") : out;
}
std::vector<Json> routeKey(const Json& leg) {
    std::vector<Json> key;
    for (const Json* s : objects(leg, "steps")) key.push_back(value(*s, "maneuverType", "STEP_MANEUVER_TYPE_NO_TURN"));
    return key;
}
bool javaEquals(const Json& a, const Json& b) {   // Object.equals for ProtoJSON scalars (no Integer == Double)
    if (a.is_number_float() != b.is_number_float()) return false;
    return a == b;
}
std::vector<std::pair<std::size_t, std::size_t>> align(const std::vector<Json>& a, const std::vector<Json>& b) {
    const std::size_t n = a.size(), m = b.size();
    std::vector<std::vector<int>> l(n + 1, std::vector<int>(m + 1, 0));
    for (std::size_t i = n; i-- > 0;) for (std::size_t k = m; k-- > 0;)
        l[i][k] = javaEquals(a[i], b[k]) ? l[i + 1][k + 1] + 1 : std::max(l[i + 1][k], l[i][k + 1]);
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    std::size_t i = 0, k = 0;
    while (i < n && k < m) {
        if (javaEquals(a[i], b[k])) { pairs.push_back({i, k}); ++i; ++k; }
        else if (l[i + 1][k] >= l[i][k + 1]) ++i; else ++k;
    }
    return pairs;
}
using EventLines = std::vector<std::pair<std::string, Json>>;   // LinkedHashMap<String, JSONArray>
std::string eventKey(const Json& e, const Json& defaultType) {
    return javaString(value(e, "eventType", defaultType)) + "|" + javaString(value(e, "startValidDistance", 0)) + "|" +
           javaString(value(e, "endValidDistance", 0));
}
std::map<const Json*, EventLines> alignPhonetic(const Json& written, const Json* phonetic) {
    std::map<const Json*, EventLines> out;
    if (!phonetic) return out;
    const auto candidates = legs(*phonetic);
    for (const Json* leg : legs(written)) {
        const auto mine = routeKey(*leg);
        const double distance = numberD(*leg, "distance", 0);
        const Json* best = nullptr; int bestLength = -1; double bestDistance = std::numeric_limits<double>::infinity();
        for (const Json* p : candidates) {
            const double delta = std::abs(numberD(*p, "distance", 0) - distance);
            if (delta > 0.03 * std::max(distance, 1.0)) continue;
            const int length = int(align(mine, routeKey(*p)).size());
            if (length > bestLength || (length == bestLength && delta < bestDistance)) { best = p; bestLength = length; bestDistance = delta; }
        }
        if (!best) continue;
        const auto ws = objects(*leg, "steps"), ps = objects(*best, "steps");
        for (const auto& [wi, pi] : align(mine, routeKey(*best))) {
            EventLines events;
            for (const Json* e : objects(*ps[pi], "guidanceEvents")) if (e->contains("spokenGuidance")) {
                Json lines = Json::array();
                for (const Json* a : objects(object(*e, "spokenGuidance"), "announcements")) {
                    const Json& strings = list(*a, "formatStrings");
                    if (!strings.empty()) lines.push_back(strings[0]);
                }
                const std::string key = eventKey(*e, "GUIDANCE_EVENT_TYPE_UNKNOWN_GUIDANCE_EVENT_TYPE");
                auto it = std::find_if(events.begin(), events.end(), [&](const auto& x) { return x.first == key; });
                if (it != events.end()) it->second = lines; else events.emplace_back(key, lines);
            }
            out[ws[wi]] = std::move(events);
        }
    }
    return out;
}
Json matchPhonetic(const EventLines* ph, const Json& e) {
    if (!ph) return nullptr;
    const std::string exactKey = eventKey(e, "");
    for (const auto& [k, v] : *ph) if (k == exactKey) return v;
    const std::string type = javaString(value(e, "eventType", ""));
    const std::int64_t start = numberL(e, "startValidDistance", 0), end = numberL(e, "endValidDistance", 0);
    std::int64_t best = std::numeric_limits<std::int64_t>::max();
    const Json* hit = nullptr;
    for (const auto& [key, lines] : *ph) {
        const std::size_t a = key.find('|'), b = key.find('|', a + 1);
        if (key.substr(0, a) != type) continue;
        const std::int64_t delta = std::llabs(std::stoll(key.substr(a + 1, b - a - 1)) - start) + std::llabs(std::stoll(key.substr(b + 1)) - end);
        if (delta <= 100 && delta < best) { best = delta; hit = &lines; }
    }
    return hit ? *hit : Json(nullptr);
}

// ---- relay compact ----
Json events(const Json& step, const EventLines* ph) {
    Json spoken = Json::array(), lanes = Json::array(), signs = Json::array();
    for (const Json* ep : objects(step, "guidanceEvents")) {
        const Json& e = *ep;
        const Json base = {{"type", shortName(value(e, "eventType", ""))}, {"start", value(e, "startValidDistance", 0)},
                           {"end", value(e, "endValidDistance", 0)}};
        const Json& sg = object(e, "spokenGuidance");
        const Json& lg = object(e, "laneGuidance");
        const Json& sign = object(e, "signGuidance");
        const auto announcements = objects(sg, "announcements");
        if (!announcements.empty()) {
            Json texts = Json::array(), args = Json::array();
            for (const Json* a : announcements) { const Json& strings = list(*a, "formatStrings"); if (!strings.empty()) texts.push_back(clean(javaString(strings[0]))); }
            for (const Json* x : objects(*announcements[0], "formatArguments"))
                args.push_back({{"token", opt(*x, "token")}, {"format", replaceAll(text(*x, "format", ""), "FORMAT_ARGUMENT_FORMAT_", "")},
                                {"meters", opt(*x, "valInt1")}});
            Json item = base; item["texts"] = texts; item["phonetic"] = matchPhonetic(ph, e); item["args"] = args;
            spoken.push_back(std::move(item));
        }
        const auto details = objects(sign, "signDetails");
        if (!details.empty()) {
            const Json& det = *details[0];
            Json shields = Json::object();
            for (const Json* x : objects(det, "formatArguments")) {
                const Json& sh = object(object(*x, "artwork"), "shield");
                const Json token = opt(*x, "token");
                if (truth(token) && (!sh.empty() || truth(opt(*x, "valString"))))
                    shields[javaString(token)] = {{"text", truth(opt(sh, "shieldText")) ? opt(sh, "shieldText") : opt(*x, "valString")},
                                                  {"type", value(sh, "shieldEnumValue", 0)}};
            }
            const auto titles = objects(sign, "signTitles");
            Json title = nullptr;
            if (!titles.empty()) { const auto args = objects(*titles[0], "formatArguments"); if (!args.empty()) title = opt(*args[0], "token"); }
            const Json& strings = list(det, "formatStrings");
            Json item = base;
            item["detail"] = clean(strings.empty() ? "" : javaString(strings[0]));
            item["shields"] = shields; item["title"] = title; item["rank"] = value(sign, "stackRanking", 0);
            item["arrow"] = replaceAll(text(sign, "maneuverArrowOverride", ""), "SIGN_GUIDANCE_MANEUVER_ARROW_OVERRIDE_", "");
            signs.push_back(std::move(item));
        }
        const auto infos = objects(lg, "laneInfos");
        if (!infos.empty()) {
            Json ls = Json::array();
            for (const Json* info : infos) {
                Json arrows = Json::array();
                for (const Json* a : objects(*info, "arrows")) arrows.push_back(shortName(value(*a, "category", "")));
                ls.push_back({{"ok", value(*info, "supportsManeuver", false)}, {"preferred", value(*info, "preferredForMultipleManeuvers", false)},
                              {"arrows", arrows}});
            }
            Json item = base; item["lanes"] = ls;
            lanes.push_back(std::move(item));
        }
    }
    return {{"spoken", spoken}, {"lanes", lanes}, {"signs", signs}};
}

// ---- traffic alerts (iOS MNTrafficIncidentAlert) ----
Json formatted(const Json& f) {   // text with {tokens} and what they stand for
    const Json& strings = list(f, "formatStrings");
    Json args = Json::array();
    for (const Json* a : objects(f, "formatArguments"))
        args.push_back({{"token", text(*a, "token", "")}, {"value", numberL(*a, "valInt1", 0)}, {"text", text(*a, "valString", "")}});
    return {{"text", strings.empty() ? "" : clean(javaString(strings[0]))}, {"args", args}};
}
Json alerts(const Json& route, const char* key) {
    Json out = Json::array();
    for (const Json* bp : objects(route, key)) {
        const Json& b = *bp;
        const Json& range = object(b, "triggerRange");
        const Json& camera = object(b, "cameraInput");
        const auto one = [&](const char* k) { const auto all = objects(b, k); return formatted(all.empty() ? Json::object() : *all[0]); };
        const auto metres = [&](const char* k) { return numberD(object(range, k), "distanceToEndCm", 0) / 100; };
        Json buttons = Json::array(), points = Json::array();
        for (const Json* x : objects(b, "buttons"))
            buttons.push_back(Json::array({formatted(object(*x, "text"))["text"], text(*x, "action", "") == "TRAFFIC_BANNER_TEXT_BUTTON_ACTION_ACCEPT"}));
        for (const Json* p : objects(camera, "eventPositions")) points.push_back(Json::array({numberD(*p, "lat", 0), numberD(*p, "lng", 0)}));
        std::int64_t kind = 0;   // style attribute 0x10008: what kind of incident, numbered like the icons of the traffic layer
        for (const Json* a : objects(object(camera, "cameraStyling"), "attributes")) if (numberL(*a, "key", 0) == 0x10008) kind = numberL(*a, "value", 0);
        const std::string style = replaceAll(text(b, "bannerStyle", ""), "BANNER_STYLE_", "");
        const Json title = one("bannerLargeText");
        if (title["text"].get<std::string>().empty() || style == "SILENT_UPDATE" || range.empty()) continue;   // iOS shows nothing for these either
        out.push_back({{"id", text(b, "bannerId", "")}, {"style", style}, {"type", numberL(b, "type", 0)}, {"title", title}, {"subtitle", one("bannerSmallText")},
                       {"spoken", formatted(object(b, "spokenPrompt"))}, {"show", metres("showAtPoint")}, {"hide", metres("hideAtPoint")},
                       {"incident", numberD(b, "incidentDistance", 0)}, {"seconds", numberL(range, "displayTime", 20)}, {"min", numberL(b, "minDisplayTime", 0)},
                       {"pause", numberL(b, "overlapDelayTime", 0)}, {"priority", numberL(b, "priority", 0)}, {"kind", kind},
                       {"saved", numberL(b, "secondsSaved", 0)}, {"buttons", buttons}, {"points", points}});
    }
    return out;
}

Json compact(const Json& j, const std::map<const Json*, EventLines>& ph, bool live) {
    Json routes = Json::array();
    struct Source { const Json* way; const Json* leg; std::size_t part, parts; };   // one leg per stretch between stops
    std::vector<Source> sources;
    for (const Json* w : objects(j, "waypointRoutes")) { const auto ls = objects(*w, "routeLegs"); for (std::size_t i = 0; i < ls.size(); ++i) sources.push_back({w, ls[i], i, ls.size()}); }
    if (sources.empty()) for (const Json* r : objects(j, "routes")) sources.push_back({r, r, 0, 1});
    for (const auto& [wp, legp, part, parts] : sources) {
        const Json& w = *wp; const Json& leg = *legp;
        Json steps = Json::array();
        for (const Json* sp : objects(leg, "steps")) {
            const Json& s = *sp;
            const Json& ins = object(s, "instructionSet");
            Json names = Json::array(), shields = Json::array();
            for (const Json* mn : objects(s, "maneuverNames")) for (const Json* n : objects(*mn, "nameInfos")) {
                if (truth(opt(*n, "name"))) names.push_back(n->at("name"));
                if (truth(opt(*n, "shield"))) shields.push_back(n->at("shield"));
            }
            Json step = {{"maneuver", value(s, "maneuverType", "")},
                         {"sign", first(list(object(ins, "drivingWalkingSignInstruction"), "normalCommands"))},
                         {"list", first(list(object(ins, "drivingWalkingListInstruction"), "normalCommands"))},
                         {"names", names}, {"shield", shields.empty() ? Json(nullptr) : shields[0]},
                         {"exit", opt(object(s, "exitNumber"), "name")}, {"toFreeway", value(s, "toFreeway", false)},
                         {"endsOnFreeway", value(s, "endsOnFwy", false)}, {"maneuverNumber", maneuverNumber(value(s, "maneuverType", ""))},
                         {"distanceMeters", value(s, "distanceMeters", 0)}, {"expectedTime", value(s, "expectedTime", 0)},
                         {"endIndex", value(s, "pathEndIndex", opt(s, "maneuverEndBasicIndex"))}, {"signposts", opt(s, "signposts")},
                         {"maneuverStartCm", opt(s, "maneuverStartPointOffsetCm")}};   // from the start of the route: where the turn begins
            // Finer times inside a long step, {metres, seconds} one after the other: used for the estimate in a tunnel (NavEngine::onTick).
            const Json &far = list(object(s, "timeCheckpoints"), "distToNextCheckpoints"), &took = list(object(s, "timeCheckpoints"), "timeToNextCheckpoints");
            if (!far.empty() && far.size() == took.size()) {
                Json parts = Json::array();
                for (std::size_t k = 0; k < far.size(); ++k) parts.push_back(Json::array({far[k], took[k]}));
                step["timeParts"] = std::move(parts);
            }
            const auto it = ph.find(sp);
            merge(step, events(s, it == ph.end() ? nullptr : &it->second));
            steps.push_back(std::move(step));
        }
        Json names = Json::array();
        for (const Json* n : objects(w, "names")) if (truth(opt(*n, "name"))) names.push_back(n->at("name"));
        if (names.empty()) for (const Json* n : objects(leg, "routeNames")) { const Json name = opt(object(*n, "nameInfo"), "name"); if (truth(name)) names.push_back(name); }
        const Json* aps = &list(w, "arrivalParameters");
        if (aps->empty()) aps = &list(j, "arrivalParameters");
        const std::int64_t ai = numberL(leg, "arrivalParameterIndex", 0);
        const Json* ap = ai >= 0 && ai < std::int64_t(aps->size()) && (*aps)[std::size_t(ai)].is_object() ? &(*aps)[std::size_t(ai)] : nullptr;
        Json arrival = nullptr;
        if (ap && !ap->empty()) {
            Json points = Json::array(), regions = Json::array();
            for (const Json* p : objects(*ap, "arrivalPoints"))
                points.push_back({{"lat", opt(object(*p, "point"), "lat")}, {"lng", opt(object(*p, "point"), "lng")}, {"radius", value(*p, "radius", 0)}});
            for (const Json* r : objects(*ap, "arrivalMapRegions")) {
                Json region = object(*r, "arrivalRegion"); region["action"] = opt(*r, "arrivalRegionAction"); regions.push_back(std::move(region));
            }
            arrival = {{"endOfRouteDistance", opt(*ap, "endOfRouteDistanceThreshold")}, {"gateDistance", opt(*ap, "arrivalParametersEndOfRouteDistanceThreshold")},
                       {"points", points}, {"regions", regions}};
        }
        // Marks for the nav camera (navcam lib.rs Mark), {from, to metres, style attribute, lanes}: 0x10067 untilted stretch, 0x10064 lane change
        // with the number of lanes that lead on, 0x1006c slow traffic.
        Json cameraMarks = Json::array();
        for (const Json* c : objects(leg, "routeCameraInputInfos")) for (const Json* a : objects(object(*c, "styleAttributes"), "attributes")) {
            const auto key = numberL(*a, "key", 0);
            if ((key != 0x10067 && key != 0x10064 && key != 0x1006c) || numberL(*a, "value", 0) != 1) continue;
            const auto add = [&](const Json& range, std::int64_t lanes) {
                cameraMarks.push_back(Json::array({numberD(range, "startOffsetCm", 0) / 100, numberD(range, "endOffsetCm", 0) / 100, key, lanes}));
            };
            if (key != 0x10064) add(*c, 0);
            else for (const Json* l : objects(*c, "laneChangeInfos")) add(*l, numberL(*l, "numValidLanes", 0));
        }
        Json signals = Json::array();
        for (const Json* s : objects(w, "trafficSignals")) {
            const Json& pos = object(*s, "position");
            signals.push_back(Json::array({rounded(numberD(pos, "lat", 0), 7), rounded(numberD(pos, "lng", 0), 7),
                                           opt(*s, "type") == "TRAFFIC_SIGNAL_TYPE_STOP_SIGN" ? 2 : 1}));
        }
        routes.push_back({{"name", names.empty() ? opt(leg, "name") : names[0]},
                          {"label", first(Json::array({object(object(w, "routePlanningInfo"), "labelDetailText")}))},
                          {"distanceMeters", parts > 1 ? opt(leg, "distance") : value(w, "distanceMeters", opt(leg, "distance"))}, {"expectedTime", opt(leg, "expectedTime")},
                          {"staticTravelTime", opt(leg, "staticTravelTime")}, {"historicTravelTime", opt(leg, "historicTravelTime")},
                          {"trafficColors", opt(leg, "trafficColors")}, {"trafficColorOffsets", opt(leg, "trafficColorOffsets")},
                          {"polyline", value(leg, "polyline", Json::array())}, {"elevationCm", opt(leg, "elevationCm")},
                          {"spoken", value(leg, "spokenText", Json::array())}, {"steps", steps}, {"arrival", arrival}, {"signals", signals}, {"cameraMarks", cameraMarks}});
        if (part > 0) {   // belongs to the route before it
            Json later = std::move(routes.back()); routes.erase(routes.size() - 1);
            routes.back()["next"].push_back(std::move(later));
        } else if (live && parts == 1) {   // Apple counts an alert's metres to the end of the whole trip
            Json ids = Json::array();
            for (const Json* s : objects(leg, "steps")) ids.push_back(Json::array({numberL(*s, "stepID", 0), numberL(*s, "distanceCm", 0), numberL(*s, "expectedTime", 0)}));
            routes.back()["alerts"] = alerts(w, "rerouteBannerText");
            routes.back()["update"] = {{"identifier", value(w, "identifier", 0)}, {"pathLeg", opt(leg, "pathLeg")}, {"destination", object(leg, "destinationWaypointInfo")},
                                       {"steps", ids}, {"directionsResponseID", opt(j, "directionsResponseID")}, {"sessionState", opt(j, "sessionState")}};
        }
    }
    return {{"status", opt(j, "status")}, {"routes", routes}};
}

// ARPC v1 reply: u16 version 1, i32 type (44 directions, 48 trip update), u32 body length == the rest.
std::vector<std::uint8_t> reply(const std::vector<std::uint8_t>& raw, std::int32_t expected = 44) {
    if (raw.size() < 10) throw ProtoError("Truncated ARPC header");
    const unsigned version = (unsigned(raw[0]) << 8) | raw[1];
    const std::int32_t type = std::int32_t((std::uint32_t(raw[2]) << 24) | (std::uint32_t(raw[3]) << 16) | (std::uint32_t(raw[4]) << 8) | raw[5]);
    const std::uint32_t length = (std::uint32_t(raw[6]) << 24) | (std::uint32_t(raw[7]) << 16) | (std::uint32_t(raw[8]) << 8) | raw[9];
    if (version != 1 || type != expected || std::uint64_t(length) != raw.size() - 10)
        throw ProtoError("Unexpected ARPC reply v" + std::to_string(version) + " type " + std::to_string(type) + " length " + std::to_string(length));
    return {raw.begin() + 10, raw.end()};
}

// ---- parts both requests share ----
Json place(double lat, double lng, double course) {
    Json location = {{"latLng", {{"lat", lat}, {"lng", lng}}}};
    if (course >= 0 && course < 360) location["course"] = course;
    return location;
}
Json waypoint(const Json& location) { return {{"waypointType", 4}, {"waypointLocation", {{"location", location}}}}; }
Json attributes(int transport, bool avoidTolls, bool avoidHighways, std::uint32_t pedestrianAvoids = 0) {
    Json a = {{"mainTransportType", transport}, {"includeManeuverIcons", true}, {"includeLaneGuidance", true}, {"includeLaneWidths", true},
              {"includeZilchPoints", true}, {"basicPointsToBeIncluded", 1}, {"includeTrafficAlongRoute", true}, {"includeTrafficIncidents", true},
              {"includeRoutingPathLeg", true}, {"trafficType", 3}, {"directZilchByLaneFlowlines", true}, {"uiContexts", Json::array({2, 1, 4})}};
    if (transport == 0 && (avoidTolls || avoidHighways))
        a["automobileOptions"] = {{"userPreferences", {{"avoidTolls", avoidTolls}, {"avoidHighways", avoidHighways}}}};
    // Rust owns the selected bits; this is schema-driven protocol wiring, shared by preview and live routes.
    // Verification: existing zero-option golden bytes plus decoded walking/cycling preference fields.
    if ((transport == 2 || transport == 3) && pedestrianAvoids) {
        const Json prefs = {{"avoidStairs", (pedestrianAvoids & 1) != 0}, {"avoidHills", (pedestrianAvoids & 2) != 0}, {"avoidBusyRoads", (pedestrianAvoids & 4) != 0}};
        if (transport == 2) a["walkingOptions"] = {{"walkingUserPreferences", prefs}};
        else a["cyclingOptions"] = {{"cyclingUserPreferences", prefs}};
    }
    return a;
}
Json capabilities(bool phonetic, bool live) {
    Json c = {{"supportsMultipointRoutings", Json::array({0, 3, 2})}, {"supportedTransitFeatures", Json::array({1, 3, 4, 5})},
              {"appMajorVersion", "1.0"}, {"appMinorVersion", "2972.31.6.17.141"}, {"hardwareModel", "iPhone17,1"}, {"supportsAdvancedMap", true},
              {"maxManeuverTypeSupported", 81}, {"maxTrafficSpeedSupported", 4}, {"maxFormatterSupported", 19},
              {"clusteredTransitRoutesSupported", true}, {"routeOptionsSupported", true}, {"transitMarketSupport", 3},
              {"maxSupportedTransitFareVersion", 2}, {"snapToClosestStopSupported", true}, {"includeCrossLanguagePhonetics", true},
              {"supportsLongShieldStrings", true}, {"maxZilchMessageVersionSupported", 4}, {"displayLanguages", Json::array({"en-US"})},
              {"deviceCountryCode", "US"}};
    for (const char* cap : CAPS) if (hasField("geo.ClientCapabilities", cap)) c[cap] = true;
    Json f = {{"concatenatingFormatStringsSupported", true}, {"timestampFormatPatternSupported", true}, {"styleSupported", true}};
    if (hasField("geo.FormattedStringClientCapabilities", "maxSupportedAppLinkValue")) f["maxSupportedAppLinkValue"] = 1;
    c["formattedStringClientCapabilities"] = f;
    if (!phonetic) c["localizationCapabilities"] = {{"supportedPhoneticTypes", Json::array({1})}};
    if (live) {   // Apple sends alerts only to clients that queue them. Without incident reports it writes "Crash Ahead" instead of asking "Crash still
                  // there?", a vote this app cannot send.
        c.erase("supportsUserIncidentReports");
        for (const char* cap : {"supportsBannerQueuing", "supportsBannerQueuingDirections", "supportsDodgeballCameraInput"}) c[cap] = true;
    }
    return c;
}
std::vector<std::uint8_t> packet(std::uint32_t type, const std::vector<std::uint8_t>& body) {
    std::vector<std::uint8_t> out;
    auto u16 = [&](unsigned v) { out.push_back(std::uint8_t(v >> 8)); out.push_back(std::uint8_t(v)); };
    auto u32 = [&](std::uint32_t v) { for (int s = 24; s >= 0; s -= 8) out.push_back(std::uint8_t(v >> s)); };
    u16(1);
    for (const char* s : {"en-US_US", "com.apple.Maps", "26.1.23B85"}) { const std::size_t n = std::strlen(s); u16(unsigned(n)); out.insert(out.end(), s, s + n); }
    u32(type); u32(std::uint32_t(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
}  // namespace

Json decode(const std::string& type, const std::uint8_t* bytes, std::size_t size) { Reader in(bytes, size); return decodeMessage(type, in, 0); }

std::vector<std::uint8_t> encode(const std::string& type, const Json& tree) {
    std::vector<std::uint8_t> out;
    for (const Field& f : fields(type).fields) {
        const auto it = tree.find(f.name);
        if (it == tree.end()) continue;
        if (f.repeated) {
            const Json& values = *it;
            if (f.packed && !values.empty()) {
                std::vector<std::uint8_t> packed;
                for (const auto& v : values) writeScalar(packed, f, v);
                putTag(out, f.number, 2); putBytes(out, packed);
            } else for (const auto& v : values) { putTag(out, f.number, wireType(f.type)); writeScalar(out, f, v); }
        } else { putTag(out, f.number, wireType(f.type)); writeScalar(out, f, *it); }
    }
    return out;
}

std::vector<std::uint8_t> envelope(const Request& r, bool phonetic) {
    int transport;
    if (r.mode == "drive") transport = 0;
    else if (r.mode == "transit") transport = 1;
    else if (r.mode == "walk") transport = 2;
    else if (r.mode == "cycle") transport = 3;
    else throw std::invalid_argument("Unsupported mode: " + r.mode);
    Json points = Json::array({waypoint(place(r.fromLat, r.fromLng, r.course))});
    for (const auto& s : r.stops) points.push_back(waypoint(place(s[0], s[1], -1)));
    points.push_back(waypoint(place(r.toLat, r.toLng, -1)));
    Json wishes = attributes(transport, r.avoidTolls, r.avoidHighways, r.pedestrianAvoids);
    if (r.departAt > 0) wishes["timepoint"] = {{"time", r.departAt - kAppleEpoch}, {"type", 0}, {"currentUserTime", r.now - kAppleEpoch}};
    if (transport == 1 && !r.avoidedTransit.empty()) wishes["transitOptions"]["avoidedModes"] = r.avoidedTransit;
    if (transport == 1 && r.liveTransit) wishes["transitOptions"]["routingBehavior"] = 1;   // REAL_TIME_DISPLAY
    const auto body = encode(REQUEST, {{"waypointTypeds", points},
                                       {"routeAttributes", wishes}, {"mainTransportTypeMaxRouteCount", 3},
                                       {"clientCapabilities", capabilities(phonetic, r.live)}});
    return packet(44, body);
}

std::vector<std::uint8_t> bytesOf(const Json& base64) { return base64.is_string() ? unbase64(base64.get<std::string>()) : std::vector<std::uint8_t>{}; }
Json pointsOf(const Json& points) { return basicPoints(bytesOf(points)); }

Json compactFromResponses(const std::vector<std::uint8_t>& writtenRaw, const std::vector<std::uint8_t>* phoneticRaw, bool live, Json* whole) {
    const auto wb = reply(writtenRaw);
    Json written = decode(RESPONSE, wb.data(), wb.size());
    Json phonetic; bool havePhonetic = false;
    if (phoneticRaw) {
        try { const auto pb = reply(*phoneticRaw); phonetic = decode(RESPONSE, pb.data(), pb.size()); havePhonetic = true; }
        catch (const std::exception&) { /* Python's optional phonetic future also ignores parse errors. */ }
    }
    for (Json* r : objects(written, "routes")) enrich(*r);
    for (Json* w : objects(written, "waypointRoutes")) for (Json* r : objects(*w, "routeLegs")) enrich(*r, live);
    const auto matches = alignPhonetic(written, havePhonetic ? &phonetic : nullptr);
    Json out = compact(written, matches, live);
    if (whole) *whole = std::move(written);
    return out;
}

std::vector<std::uint8_t> tripUpdateEnvelope(const Json& ask) {
    const Json& route = object(ask, "route");
    Json steps = Json::array();
    for (const Json& s : list(route, "steps")) steps.push_back({{"stepID", s.at(0)}, {"distanceCm", s.at(1)}, {"expectedTime", s.at(2)}});
    // The whole line from the route's start plus how far along it the car is.
    Json leg = {{"pathLeg", route.at("pathLeg")}, {"steps", steps}, {"originWaypointInfo", {{"source", 1}}}};
    if (!object(route, "destination").empty()) leg["destinationWaypointInfo"] = route.at("destination");
    Json user = place(numberD(ask, "lat", 0), numberD(ask, "lng", 0), numberD(ask, "course", -1));
    if (numberD(ask, "speed", -1) >= 0) user["speed"] = numberD(ask, "speed", 0);
    const std::string trip = text(ask, "trip", "");
    Json r = {{"currentUserLocation", user}, {"routeAttributes", attributes(0, truth(opt(ask, "avoidTolls")), truth(opt(ask, "avoidHighways")))},
              {"includeBetterRouteSuggestion", true}, {"clientCapabilities", capabilities(false, true)}, {"maxAlternateRouteCount", 2},
              {"tripID", base64(reinterpret_cast<const std::uint8_t*>(trip.data()), trip.size())}, {"requestingAppId", "com.apple.Maps"},
              {"sessionID", {{"low", ask.at("session").at(0)}, {"high", ask.at("session").at(1)}}}, {"sessionRelativeTimestamp", numberD(ask, "seconds", 0)},
              {"waypointTypeds", Json::array({waypoint(place(numberD(ask, "toLat", 0), numberD(ask, "toLng", 0), -1))})},
              {"waypointRoute", {{"identifier", value(route, "identifier", 0)}, {"routeLegs", Json::array({leg})},
                                 {"userOffsetCm", std::int64_t(std::max(0.0, numberD(ask, "along", 0)) * 100)}}}};
    for (const char* k : {"directionsResponseID", "sessionState"}) if (truth(opt(route, k))) r[k] = route.at(k);
    if (truth(opt(ask, "last"))) r["etauResponseID"] = ask.at("last");
    if (truth(opt(ask, "shown"))) r["displayedBannerId"] = ask.at("shown");
    return packet(48, encode("geo.ETATrafficUpdateRequest", r));
}

Json tripUpdateFromResponse(const std::vector<std::uint8_t>& raw, const Json& ask) {
    const auto body = reply(raw, 48);
    Json a = decode("geo.ETATrafficUpdateResponse", body.data(), body.size());
    const Json& w = object(a, "waypointRoute");
    Json steps = Json::array();
    const auto legs = objects(w, "routeLegs");
    // Slow parts of the way ahead: here Apple counts their metres from the car (asked 0, 3 and 8 km into a route: 30313, 27313, 22313).
    Json slow = nullptr;
    if (!legs.empty() && opt(*legs[0], "trafficColors").is_array() && opt(*legs[0], "trafficColorOffsets").is_array())
        slow = {{"colors", opt(*legs[0], "trafficColors")}, {"offsets", opt(*legs[0], "trafficColorOffsets")}};
    if (!legs.empty()) for (const Json* s : objects(*legs[0], "steps")) steps.push_back(Json::array({numberL(*s, "stepID", 0), numberL(*s, "expectedTime", 0)}));
    const Json state = truth(opt(a, "sessionState")) ? opt(a, "sessionState") : opt(object(ask, "route"), "sessionState");
    // The other ways from here have the form of a directions reply; later updates on them go on with this trip's ids.
    Json other = {{"status", "DIRECTIONS_RESPONSE_STATUS_SUCCESS"}, {"waypointRoutes", list(w, "newWaypointRoutes")}, {"sessionState", state},
                  {"directionsResponseID", opt(object(ask, "route"), "directionsResponseID")}};
    for (Json* n : objects(other, "waypointRoutes")) for (Json* r : objects(*n, "routeLegs")) enrich(*r, true);
    const Json routes = compact(other, alignPhonetic(other, nullptr), true).at("routes");
    return {{"status", numberL(a, "status", 0)}, {"last", opt(a, "responseId")}, {"sessionState", state}, {"steps", steps}, {"traffic", slow}, {"alerts", alerts(w, "trafficBannerTexts")},
            {"routes", objects(w, "newWaypointRoutes").empty() ? Json::array() : routes}};
}
}  // namespace iosmaps::core::directions
