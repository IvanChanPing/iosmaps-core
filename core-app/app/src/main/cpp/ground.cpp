// ground.cpp — see ground.hpp (DvMt materials -> iOS globe ground palette + water ramp). Claude 2026-12-17.
#include "ground.hpp"
#include "../../../../../renderer-core/dv3d.hpp"
#include "../../../../../renderer-core/tmesh.hpp"
#include "vmp4.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <zlib.h>

namespace iosmaps::core::ground {
namespace {
struct Reader {
    const std::uint8_t* d; std::size_t n, p;
    void need(std::size_t k) const { if (k > n - p) throw Error("DvMt truncated"); }
    std::uint8_t u8() { need(1); return d[p++]; }
    std::uint16_t u16() { need(2); const auto v = std::uint16_t(d[p] | d[p + 1] << 8); p += 2; return v; }
    std::uint32_t u32() { need(4); std::uint32_t v; std::memcpy(&v, d + p, 4); p += 4; return v; }
    void skip(std::uint64_t k) { if (k > n - p) throw Error("DvMt truncated"); p += std::size_t(k); }
    std::uint64_t varint() {
        std::uint64_t v = 0;
        for (int s = 0; s < 70; s += 7) { const auto b = u8(); v |= std::uint64_t(b & 127) << s; if (b < 128) return v; }
        throw Error("DvMt varint");
    }
};
struct Range { int start = 0, end = 24; std::vector<std::uint8_t> bytes; };   // raw value bytes
struct Prop { int kind = 0, key = 0; std::vector<Range> ranges; };
struct Variant { int parent = -1; std::vector<std::pair<int, std::uint32_t>> selectors; std::vector<Prop> props; };

std::vector<Prop> block(Reader& in, std::int32_t version) {
    std::vector<Prop> out;
    for (int count = in.u16(), i = 0; i < count; ++i) {
        Prop prop;
        prop.kind = in.u8();
        const std::uint64_t size = version >= 21 ? in.varint() : 0;
        if (prop.kind >= 10) { in.skip(size); continue; }
        prop.key = in.u8();
        const int flag = in.u8();
        const int ranges = flag == 0 ? 1 : in.u8();
        for (int r = 0; r < ranges; ++r) {
            Range range;
            if (flag != 0) { range.start = in.u8(); range.end = in.u8(); }
            const std::size_t at = in.p;
            switch (prop.kind) {
                case 0: in.skip(4); break;
                case 7: in.skip(3); break;
                case 1: case 4: in.skip(1); break;
                case 2: case 3: in.skip(4); break;
                case 5: in.skip(8); break;
                case 9: in.skip(12); break;
                case 6: in.skip(1 + std::uint64_t(in.d[at]) * 8); break;    // u8 n, n x {f32 depth, rgba}
                case 8: in.skip(1 + std::uint64_t(in.d[at]) * 7); break;    // u8 n, n x {f32 depth, rgb}
                default: throw Error("DvMt property kind");
            }
            range.bytes.assign(in.d + at, in.d + in.p);
            prop.ranges.push_back(std::move(range));
        }
        out.push_back(std::move(prop));
    }
    return out;
}
// Range at zoom: [start, end), the last range's end inclusive; none -> the first range (blend.py prop_at, dvmt.cpp).
const Range* rangeAt(const Prop& p, int zoom) {
    for (std::size_t i = 0; i < p.ranges.size(); ++i) {
        const auto& r = p.ranges[i];
        if ((r.start <= zoom && zoom < r.end) || (zoom == r.end && i + 1 == p.ranges.size())) return &r;
    }
    return p.ranges.empty() ? nullptr : &p.ranges[0];
}
float f32(const std::uint8_t* b) { float f; std::memcpy(&f, b, 4); return f; }
}  // namespace

Material resolve(const std::uint8_t* data, std::size_t size, const Client& client, int zoom) {
    if (!data || size < 20 || std::memcmp(data, "DvMt", 4) != 0) throw Error("not a DvMt material");
    Reader in{data, size, 4};
    const auto version = std::int32_t(in.u32());
    in.skip(10);
    const auto sheet = block(in, version);
    std::vector<Variant> variants(in.u16());
    for (auto& v : variants) {
        if (version >= 19) v.parent = int(in.u16()) - 1;
        for (int pairs = in.u16(), i = 0; i < pairs; ++i) { const int k = in.u16(); v.selectors.emplace_back(k, in.u32()); }
        v.props = block(in, version);
        if (version >= 20) in.varint();
    }
    // Most specific variant whose selectors all equal the client values (absent client key = 0); first wins a tie.
    int chosen = -1; std::size_t best = 0;
    for (std::size_t m = 0; m < variants.size(); ++m) {
        bool ok = true;
        for (const auto& [k, want] : variants[m].selectors) {
            std::uint32_t have = 0;
            for (const auto& [ck, cv] : client) if (ck == k) have = std::uint32_t(cv);
            ok = ok && have == want;
        }
        if (ok && (chosen < 0 || variants[m].selectors.size() > best)) { chosen = int(m); best = variants[m].selectors.size(); }
    }
    const auto find = [&](int key, int kind) -> const Range* {
        std::size_t hops = 0;
        for (int i = chosen; i >= 0; i = variants[std::size_t(i)].parent) {
            if (i >= int(variants.size()) || ++hops > variants.size()) throw Error("DvMt parent chain");
            for (const auto& p : variants[std::size_t(i)].props) if (p.key == key && p.kind == kind) return rangeAt(p, zoom);
        }
        for (const auto& p : sheet) if (p.key == key && p.kind == kind) return rangeAt(p, zoom);
        return nullptr;
    };
    Material m;
    if (const auto* r = find(27, 7)) for (int i = 0; i < 3; ++i) m.rgb[i] = linearFromSrgb(r->bytes[i] / 255.f);   // 0x1b6931b08
    if (const auto* r = find(22, 5)) m.light = {f32(r->bytes.data()), f32(r->bytes.data() + 4)};
    if (const auto* r = find(21, 5)) m.strength = {f32(r->bytes.data()), f32(r->bytes.data() + 4)};
    if (const auto* r = find(26, 3)) m.alpha = f32(r->bytes.data());
    if (const auto* r = find(9, 2)) { std::int32_t z; std::memcpy(&z, r->bytes.data(), 4); m.zIndex = z; }
    if (const auto* r = find(11, 4)) m.visible = r->bytes[0] != 0;
    if (const auto* r = find(10, 3)) m.width = f32(r->bytes.data());
    for (int t = 0; t < 4; ++t)
        if (const auto* r = find(31 + t, 9)) {
            for (int i = 0; i < 3; ++i) m.tint[t][i] = f32(r->bytes.data() + 4 * i);
            if (m.tint[t][0] != 0 || m.tint[t][1] != 0 || m.tint[t][2] != 0) m.tinted = true;
        }
    const Range* ramp = find(30, 8); int stride = 7;
    if (!ramp) { ramp = find(17, 6); stride = 8; }
    if (ramp) {
        m.ramp = true;
        const int n = ramp->bytes[0];
        for (int i = 0; i < n; ++i) {
            const auto* k = ramp->bytes.data() + 1 + std::size_t(i) * stride;
            // Kind 8 knots decode to linear (0x1b6930ad4); kind 6 (key 17) handled the same way (INFERRED).
            m.knots.push_back({f32(k), {linearFromSrgb(k[4] / 255.f), linearFromSrgb(k[5] / 255.f), linearFromSrgb(k[6] / 255.f)}});
        }
        std::stable_sort(m.knots.begin(), m.knots.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        if (m.knots.empty()) m.ramp = false;
    }
    return m;
}

namespace {
// 0x1b64d36bc RGB -> HSV (hexcone exactly as decompiled, H in degrees).
void toHsv(const std::array<float, 3>& c, float& H, float& S, float& V) {
    const float r = c[0], g = c[1], b = c[2];
    const float mx = std::max(std::max(b, g), r), mn = std::min(std::min(b, g), r);
    V = mx; H = 0; S = 0;
    if (mx <= 0) return;
    S = (mx - mn) / mx;
    if (S == 0) return;
    const float k = 1.f / (mx - mn), fr = (mx - r) * k, fg = (mx - g) * k, fb = (mx - b) * k;
    float h = 5.f - fr;
    if (mn == r) h = fg + 3.f;
    float t = 3.f - fb;
    if (mn == b) t = fr + 1.f;
    if (mx == g) h = t;
    float t2 = 1.f - fg;
    if (mn == g) t2 = fb + 5.f;
    if (mx == r) h = t2;
    H = h * 60.f;
}
// 0x1b64d36bc HSV -> RGB: hue' = fmodf(h / 60, 6); outside [0, 6) (negative hue) -> grey m.
std::array<float, 3> fromHsv(float h, float s, float v) {
    s = std::clamp(s, 0.f, 1.f); v = std::clamp(v, 0.f, 1.f);
    const float hp = std::fmod(h * 0.016666668f, 6.f);
    const float x = s * v * (1.f - std::fabs(hp + std::trunc(hp * 0.5f) * -2.f - 1.f)), m = v - s * v;
    if (hp >= 0 && hp < 1) return {v, x + m, m};
    if (hp >= 1 && hp < 2) return {x + m, v, m};
    if (hp >= 2 && hp < 3) return {m, v, x + m};
    if (hp >= 3 && hp < 4) return {m, x + m, v};
    if (hp >= 4 && hp < 5) return {x + m, m, v};
    if (hp >= 5 && hp < 6) return {v, m, x + m};
    return {m, m, m};
}
float bitsFloat(std::uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }
}  // namespace

Palette buildPalette(const std::vector<std::vector<std::uint16_t>>& stacks, const std::vector<const Material*>& mats,
                     bool climateEnabled) {
    // Per material: 9 cells when tinted (and not a ramp), else 1.
    struct Cells { std::vector<std::array<float, 4>> c; bool ramp = false; int z = 0; bool present = false; };
    std::vector<Cells> cells(mats.size());
    bool climate = false;
    for (std::size_t k = 0; k < mats.size(); ++k) {
        const Material* m = mats[k];
        if (!m || !m->visible) { cells[k].c.push_back({0, 0, 0, 0}); continue; }   // not loaded / hidden: contributes nothing
        cells[k].present = true; cells[k].ramp = m->ramp; cells[k].z = m->zIndex;
        if (climateEnabled && m->tinted && !m->ramp) {
            climate = true;
            float H, S, V; toHsv(m->rgb, H, S, V);
            const auto& hot = m->tint[0]; const auto& cold = m->tint[1];
            for (int row = 0; row < 3; ++row) {
                const std::array<float, 3> zero{0, 0, 0};
                const auto& rr = row == 0 ? m->tint[2] : row == 2 ? m->tint[3] : zero;   // wet / none / dry
                for (int col = 0; col < 3; ++col) {
                    const auto& cc = col == 0 ? cold : col == 2 ? hot : zero;
                    const auto rgb = fromHsv(cc[0] + H + rr[0], S + cc[1] + rr[1], V + cc[2] + rr[2]);
                    cells[k].c.push_back({rgb[0], rgb[1], rgb[2], m->alpha});
                }
            }
        } else cells[k].c.push_back({m->rgb[0], m->rgb[1], m->rgb[2], m->alpha});
    }
    const std::array<float, 3> base{bitsFloat(0x3dc0c0f0u), bitsFloat(0x3f29a9a8u), bitsFloat(0x3f72f2fau)};   // light
    Palette out; out.stacks = int(stacks.size()); out.climate = climate;
    const int per = climate ? 9 : 1;
    out.rgba.assign(stacks.size() * per * 4, 0.f);
    for (std::size_t s = 0; s < stacks.size(); ++s) {
        std::vector<std::uint16_t> order = stacks[s];
        for (const auto k : order) if (k >= mats.size()) throw Error("ground stack material index");
        std::stable_sort(order.begin(), order.end(), [&](std::uint16_t a, std::uint16_t b) { return cells[a].z < cells[b].z; });
        std::array<std::array<float, 4>, 9> c{};
        for (auto& x : c) x = {base[0], base[1], base[2], 0.f};
        bool ramp = false;
        for (const auto k : order) {
            const auto& src = cells[k];
            ramp = ramp || src.ramp;
            for (int i = 0; i < per; ++i) {
                const auto& v = src.c[src.c.size() > 1 ? std::size_t(i) : 0];
                const float a = v[3];
                for (int ch = 0; ch < 3; ++ch) c[std::size_t(i)][std::size_t(ch)] = c[std::size_t(i)][std::size_t(ch)] * (1 - a) + v[std::size_t(ch)] * a;
                c[std::size_t(i)][3] = climate ? c[std::size_t(i)][3] * (1 - a) + a * a : 0.f;
            }
        }
        for (int i = 0; i < per; ++i) {
            auto v = c[std::size_t(i)];
            if (!climate) v[3] = 1.f;          // non-climate path: alpha 1, or 0 for a ramp stack
            if (ramp) v[3] = 0.f;
            // climate layout: row (3s + i / 3), column i % 3; width 3. Non-climate: row s.
            const std::size_t at = climate ? ((s * 3 + std::size_t(i / 3)) * 3 + std::size_t(i % 3)) * 4 : s * 4;
            std::copy(v.begin(), v.end(), out.rgba.begin() + std::ptrdiff_t(at));
        }
    }
    return out;
}

float linearFromSrgb(float c) {
    return c < 0.040449936f ? c * 0.07739938f : std::pow(std::fma(c, 0.947867334f, 0.0521327034f), 2.4f);
}

float srgbFromLinear(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.f / 2.4f) - 0.055f;
}

Ramp buildRamp(const Material& m) {
    Ramp r;
    if (m.knots.empty()) return r;
    r.lo = std::log2(0.01f);
    r.hi = std::log2(std::max(m.knots.back().first, 0.02f));
    for (int j = 0; j < 256; ++j) {
        if (j == 255) { r.rgb[255] = m.knots.back().second; break; }
        const float d = std::exp2(r.lo + (r.hi - r.lo) * float(j) / 255.f);
        std::size_t hi = 0;
        while (hi < m.knots.size() && m.knots[hi].first < d) ++hi;
        if (hi == 0) { r.rgb[std::size_t(j)] = m.knots.front().second; continue; }
        if (hi == m.knots.size()) { r.rgb[std::size_t(j)] = m.knots.back().second; continue; }
        const auto& a = m.knots[hi - 1]; const auto& b = m.knots[hi];
        const float t = (d - a.first) / std::max(b.first - a.first, 1e-6f);
        for (int ch = 0; ch < 3; ++ch) r.rgb[std::size_t(j)][std::size_t(ch)] = a.second[std::size_t(ch)] + (b.second[std::size_t(ch)] - a.second[std::size_t(ch)]) * t;
    }
    return r;
}

namespace {
std::uint16_t toHalf(float f) {   // IEEE binary16, round to nearest, no NaN input (depths are finite, >= 0)
    std::uint32_t x; std::memcpy(&x, &f, 4);
    const std::uint32_t sign = (x >> 16) & 0x8000u;
    const int exp = int((x >> 23) & 0xff) - 127 + 15;
    std::uint32_t mant = x & 0x7fffffu;
    if (exp <= 0) {
        if (exp < -10) return std::uint16_t(sign);
        mant |= 0x800000u;
        const int shift = 14 - exp;
        std::uint32_t h = mant >> shift;
        if ((mant >> (shift - 1)) & 1u) ++h;
        return std::uint16_t(sign | h);
    }
    if (exp >= 31) return std::uint16_t(sign | 0x7bffu);   // clamp to the largest finite half (65504)
    std::uint32_t h = (std::uint32_t(exp) << 10) | (mant >> 13);
    if (mant & 0x1000u) ++h;
    return std::uint16_t(sign | std::min<std::uint32_t>(h, 0x7bffu));
}
// Palette / ramp texels: truncate(255 * linear) (climate palette 0x1b70777ac, ramp 0x1b6d90158..902a8).
std::uint8_t unorm8(float v) { return std::uint8_t(std::clamp(v, 0.f, 1.f) * 255.f); }
}  // namespace
static void finishMaterials(GroundTile& out, const MaterialRaster& raster, const std::function<const Material*(std::uint64_t)>& material);

std::vector<std::uint8_t> gunzipIfNeeded(std::vector<std::uint8_t> body) {
    if (body.size() < 2 || body[0] != 0x1f || body[1] != 0x8b) return body;
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) throw Error("gzip: inflateInit2");
    std::vector<std::uint8_t> out(body.size() * 4 + 1024);
    zs.next_in = body.data(); zs.avail_in = static_cast<uInt>(body.size());
    int rc = Z_OK;
    while (rc != Z_STREAM_END) {
        if (zs.total_out >= out.size()) {
            if (out.size() >= (16u << 20)) { inflateEnd(&zs); throw Error("gzip: inflated size over 16 MB"); }
            out.resize(out.size() * 2);
        }
        zs.next_out = out.data() + zs.total_out; zs.avail_out = static_cast<uInt>(out.size() - zs.total_out);
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) { inflateEnd(&zs); throw Error("gzip: corrupt stream"); }
    }
    out.resize(zs.total_out);
    inflateEnd(&zs);
    return out;
}

SmoothNormals smoothNormals(const std::vector<float>& xyz, const std::vector<std::uint32_t>& indices) {
    SmoothNormals out;
    const std::size_t nv = xyz.size() / 3, nt = indices.size() / 3;
    struct Face { double f[3], u[3]; bool valid; };
    std::vector<Face> faces(nt);
    for (std::size_t t = 0; t < nt; ++t) {
        const float* a = &xyz[3 * std::size_t(indices[3 * t])];
        const float* b = &xyz[3 * std::size_t(indices[3 * t + 1])];
        const float* c = &xyz[3 * std::size_t(indices[3 * t + 2])];
        const double e1[3] = {double(b[0]) - a[0], double(b[1]) - a[1], double(b[2]) - a[2]};
        const double e2[3] = {double(c[0]) - a[0], double(c[1]) - a[1], double(c[2]) - a[2]};
        Face& f = faces[t];
        f.f[0] = e1[1] * e2[2] - e1[2] * e2[1]; f.f[1] = e1[2] * e2[0] - e1[0] * e2[2]; f.f[2] = e1[0] * e2[1] - e1[1] * e2[0];
        const double l2 = f.f[0] * f.f[0] + f.f[1] * f.f[1] + f.f[2] * f.f[2];
        f.valid = l2 >= 1e-12;
        const double inv = l2 > 0 ? 1 / std::sqrt(l2) : 0;
        for (int k = 0; k < 3; ++k) f.u[k] = f.f[k] * inv;
    }
    // Vertex -> incident (face, corner) list.
    std::vector<std::uint32_t> start(nv + 1, 0), slot(nt * 3);
    for (std::size_t i = 0; i < nt * 3; ++i) ++start[indices[i] + 1];
    for (std::size_t v = 0; v < nv; ++v) start[v + 1] += start[v];
    std::vector<std::uint32_t> fill(start.begin(), start.end() - 1);
    for (std::size_t i = 0; i < nt * 3; ++i) slot[fill[indices[i]]++] = std::uint32_t(i);
    const double split = std::cos(4.5 * 3.14159265358979323846 / 180), merge = std::cos(3.0 * 3.14159265358979323846 / 180);
    out.indices.assign(nt * 3, 0);
    std::vector<int> parent;
    std::vector<int> groupOf;
    std::vector<std::array<double, 3>> sums;
    for (std::size_t v = 0; v < nv; ++v) {
        const std::uint32_t* inc = slot.data() + start[v];
        const int k = int(start[v + 1] - start[v]);
        if (k == 0) continue;
        parent.resize(std::size_t(k));
        for (int i = 0; i < k; ++i) parent[std::size_t(i)] = i;
        const auto find = [&](int i) { while (parent[std::size_t(i)] != i) i = parent[std::size_t(i)] = parent[std::size_t(parent[std::size_t(i)])]; return i; };
        for (int i = 0; i < k; ++i)
            for (int j = i + 1; j < k; ++j) {
                const std::size_t ti = inc[i] / 3, tj = inc[j] / 3;
                const Face& a = faces[ti]; const Face& b = faces[tj];
                if (!a.valid || !b.valid) continue;
                // Edge-adjacent through v: the two faces share a second vertex.
                bool shared = false;
                for (int x = 0; x < 3 && !shared; ++x)
                    for (int y = 0; y < 3 && !shared; ++y) {
                        const std::uint32_t va = indices[3 * ti + std::size_t(x)], vb = indices[3 * tj + std::size_t(y)];
                        shared = va == vb && va != v;
                    }
                if (!shared) continue;
                if (a.u[0] * b.u[0] + a.u[1] * b.u[1] + a.u[2] * b.u[2] < split) continue;
                parent[std::size_t(find(i))] = find(j);
            }
        groupOf.assign(std::size_t(k), -1);
        sums.clear();
        std::vector<int> rootGroup(std::size_t(k), -1);
        for (int i = 0; i < k; ++i) {
            const int r = find(i);
            if (rootGroup[std::size_t(r)] < 0) { rootGroup[std::size_t(r)] = int(sums.size()); sums.push_back({0, 0, 0}); }
            const int g = rootGroup[std::size_t(r)];
            groupOf[std::size_t(i)] = g;
            const Face& f = faces[inc[i] / 3];
            for (int c = 0; c < 3; ++c) sums[std::size_t(g)][std::size_t(c)] += f.f[c];
        }
        const std::size_t base = out.source.size();
        for (std::size_t g = 0; g < sums.size(); ++g) {
            std::array<double, 3> n = sums[g];
            const double lg = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            for (std::size_t h = 0; h < sums.size(); ++h) {
                if (h == g || lg == 0) continue;
                const double lh = std::sqrt(sums[h][0] * sums[h][0] + sums[h][1] * sums[h][1] + sums[h][2] * sums[h][2]);
                if (lh == 0) continue;
                const double d = (sums[g][0] * sums[h][0] + sums[g][1] * sums[h][1] + sums[g][2] * sums[h][2]) / (lg * lh);
                if (d > merge) for (int c = 0; c < 3; ++c) n[std::size_t(c)] += sums[h][std::size_t(c)];
            }
            const double l2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
            std::array<float, 3> unit{0, 0, 1};
            if (l2 > 1e-9) { const double inv = 1 / std::sqrt(l2); unit = {float(n[0] * inv), float(n[1] * inv), float(n[2] * inv)}; }
            out.source.push_back(std::uint32_t(v));
            out.normal.push_back(unit);
        }
        for (int i = 0; i < k; ++i) out.indices[inc[i]] = std::uint32_t(base + std::size_t(groupOf[std::size_t(i)]));
    }
    return out;
}

void packNormal(const std::array<float, 3>& n, std::uint16_t& nx, std::uint16_t& ny) {
    const float d = std::max(1.f + n[2], 1e-3f);   // OURS guard: a straight-down normal never occurs on terrain
    nx = toHalf(0.5f + 0.2812623f * n[0] / d);
    ny = toHalf(0.5f + 0.2812623f * n[1] / d);
}

float groundElevationScale(double zoom) {
    // VectorKit 24B156 groundSettings.json groundElevationScale, levels 1..20, lerped between integer levels (ElevationLogic
    // 0x1b655b5dc, memory reference_ios_ground_elevation_scale_2026_12_08).
    static const float table[20] = {14, 9, 7, 5, 3.25f, 2.5f, 1.5f, 1.4f, 1.35f, 1.3f, 1.25f, 1.25f, 1.25f, 1.25f, 1.25f, 1.15f, 1, 1, 1, 1};
    const double z = std::clamp(zoom, 1.0, 20.0);
    const int i = std::min(int(std::floor(z)), 19);
    const double t = z - i;
    return float(table[i - 1] + (i < 20 ? (table[std::min(i, 19)] - table[i - 1]) * t : 0.0));
}

std::vector<std::uint64_t> groundMaterialIds(const std::uint8_t* vmp4, std::size_t size) {
    const auto ch155 = readTileChapter(vmp4, size, 155);
    if (ch155.empty()) return {};
    return decode_material_raster(ch155.data(), ch155.size()).material_ids;
}

GroundTile buildGroundTile(const std::uint8_t* vmp4, std::size_t size, const std::function<const Material*(std::uint64_t)>& material) {
    GroundTile out;
    const auto ch100 = readTileChapter(vmp4, size, 100);
    const auto ch155 = readTileChapter(vmp4, size, 155);
    if (ch100.empty() || ch155.empty()) throw Error("ground tile without chapters 100/155");
    const auto raster = decode_material_raster(ch155.data(), ch155.size());
    const auto meshes = read_surface_meshes(ch100.data(), ch100.size(), nullptr, true);
    // Mesh vertices -> one quant box for the tile (positions may sit slightly outside 0..1).
    float lo[2] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max()}, hi[2] = {-lo[0], -lo[1]};
    for (const auto& m : meshes) {
        if (m.material_id >= 256) continue;
        for (std::size_t i = 0; i + 1 < m.vertices.size(); i += 2)
            for (int a = 0; a < 2; ++a) { lo[a] = std::min(lo[a], m.vertices[i + a]); hi[a] = std::max(hi[a], m.vertices[i + a]); }
    }
    if (lo[0] > hi[0]) throw Error("ground tile without raster meshes");
    for (int a = 0; a < 2; ++a) {
        out.quant[a] = std::max((hi[a] - lo[a]) / 2.f, 1e-6f);
        out.quant[2 + a] = (hi[a] + lo[a]) / 2.f;
    }
    for (const auto& m : meshes) {
        if (m.material_id >= 256) { ++out.skippedDirect; continue; }
        const std::size_t n = m.vertices.size() / 2;
        if (n == 0 || m.indices.empty()) continue;
        // Item 5b L2: Apple's smooth-group terrain normals from (x, y, Z); a vertex on a crease becomes one vertex per group, so
        // a mesh can outgrow 16-bit indices: it is cut into draws of at most 65535 vertices (OURS).
        std::vector<float> xyz(n * 3);
        for (std::size_t v = 0; v < n; ++v) {
            xyz[3 * v] = m.vertices[2 * v]; xyz[3 * v + 1] = m.vertices[2 * v + 1];
            xyz[3 * v + 2] = m.vertex_z.size() == n ? m.vertex_z[v] : 0.f;
        }
        const SmoothNormals sn = smoothNormals(xyz, m.indices);
        out.normalSplits += sn.source.size() - n;
        std::vector<std::int32_t> local(sn.source.size(), -1);
        std::vector<std::uint32_t> used;
        GroundTile::Draw d;
        const auto flush = [&] {
            d.indexCount = std::uint32_t(out.indices.size()) - d.firstIndex;
            if (d.indexCount) out.draws.push_back(d);
            for (const auto u : used) local[u] = -1;
            used.clear();
        };
        d.firstIndex = std::uint32_t(out.indices.size()); d.vertexOffset = std::int32_t(out.vertices.size());
        for (std::size_t t = 0; t + 2 < sn.indices.size(); t += 3) {
            std::size_t fresh = 0;
            for (int c = 0; c < 3; ++c) if (local[sn.indices[t + std::size_t(c)]] < 0) ++fresh;
            if (used.size() + fresh > 65535) {
                flush();
                d.firstIndex = std::uint32_t(out.indices.size()); d.vertexOffset = std::int32_t(out.vertices.size());
            }
            for (int c = 0; c < 3; ++c) {
                const std::uint32_t o = sn.indices[t + std::size_t(c)];
                if (local[o] < 0) {
                    local[o] = std::int32_t(used.size());
                    used.push_back(o);
                    const std::uint32_t v = sn.source[o];
                    GroundVertex g{};
                    for (int a = 0; a < 2; ++a) {
                        const float q = (m.vertices[v * 2 + a] - out.quant[2 + a]) / out.quant[a];
                        (a ? g.y : g.x) = std::int16_t(std::lround(std::clamp(q, -1.f, 1.f) * 32767.f));
                    }
                    const float depth = m.depth.empty() ? 0.f : m.depth[v];
                    if (depth > 0) ++out.depthVertices;
                    g.depth = toHalf(depth);
                    packNormal(sn.normal[o], g.nx, g.ny);
                    out.vertices.push_back(g);
                }
                out.indices.push_back(std::uint16_t(local[o]));
            }
        }
        flush();
    }
    // Climate (chapter 154 twice): r = 153 temperature, g = 154; both must share one size (they did on every real tile).
    const ClimateRaster* temperature = nullptr; const ClimateRaster* other = nullptr;
    std::vector<ClimateRaster> climate;
    for (const auto& c : readTileChapters(vmp4, size, 154)) climate.push_back(decode_climate_raster(c.data(), c.size()));
    for (const auto& c : climate) { if (c.attribute == 153) temperature = &c; if (c.attribute == 154) other = &c; }
    if (temperature && other && temperature->width == other->width && temperature->height == other->height) {
        out.climateW = temperature->width; out.climateH = temperature->height;
        out.climate.resize(temperature->pixels.size() * 2);
        for (std::size_t i = 0; i < temperature->pixels.size(); ++i) {
            out.climate[i * 2] = temperature->pixels[i]; out.climate[i * 2 + 1] = other->pixels[i];
        }
    }
    finishMaterials(out, raster, material);
    return out;
}

// Palette + ramp + raster images of a decoded tile (shared by style 58 and style 79).
static void finishMaterials(GroundTile& out, const MaterialRaster& raster, const std::function<const Material*(std::uint64_t)>& material) {
    std::vector<const Material*> mats;
    const Material* rampMat = nullptr;
    for (const auto id : raster.material_ids) {
        const Material* m = material(id);
        if (!m) ++out.missingMaterials;
        if (!rampMat && m && m->ramp) rampMat = m;   // the first ramp material of the raster drives the water (0x1b64d3c78)
        mats.push_back(m);
    }
    const auto pal = buildPalette(raster.stacks, mats, !out.climate.empty());
    out.paletteW = pal.climate ? 3 : 1;
    out.paletteH = pal.climate ? 3 * pal.stacks : pal.stacks;
    out.palette.reserve(pal.rgba.size());
    for (const float v : pal.rgba) out.palette.push_back(unorm8(v));
    if (out.paletteH == 0) { out.paletteW = out.paletteH = 1; out.palette = {0, 0, 0, 255}; }
    if (rampMat) {
        const Ramp r = buildRamp(*rampMat);
        out.hasRamp = true; out.rampLo = r.lo; out.rampHi = r.hi;
        for (int j = 0; j < 256; ++j) {
            for (int c = 0; c < 3; ++c) out.ramp[std::size_t(j) * 4 + std::size_t(c)] = unorm8(r.rgb[std::size_t(j)][std::size_t(c)]);
            out.ramp[std::size_t(j) * 4 + 3] = 255;
        }
    }
    out.rasterW = raster.width; out.rasterH = raster.height; out.raster = raster.pixels;
}

GroundTile buildPoleTile(const std::uint8_t* vmp4, std::size_t size, int face, int cellX, int cellY,
                         const std::function<const Material*(std::uint64_t)>& material) {
    if (face != 2 && face != 5) throw Error("pole tile face must be 2 or 5");
    GroundTile out;
    out.ecef = true;
    const auto ch100 = readTileChapter(vmp4, size, 100);
    const auto ch155 = readTileChapter(vmp4, size, 155);
    if (ch100.empty() || ch155.empty()) throw Error("pole tile without chapters 100/155");
    const auto raster = decode_material_raster(ch155.data(), ch155.size());
    const auto meshes = read_surface_meshes(ch100.data(), ch100.size(), nullptr, true);
    double lo[3] = {1e300, 1e300, 1e300}, hi[3] = {-1e300, -1e300, -1e300};
    for (const auto& m : meshes) {
        if (!m.ecef || m.material_id >= 256) continue;
        for (std::size_t i = 0; i + 2 < m.ecef_xyz.size(); i += 3)
            for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], double(m.ecef_xyz[i + k])); hi[k] = std::max(hi[k], double(m.ecef_xyz[i + k])); }
    }
    if (lo[0] > hi[0]) throw Error("pole tile without raster meshes");
    for (int k = 0; k < 3; ++k) { out.box[k] = (hi[k] + lo[k]) / 2; out.box[3 + k] = std::max((hi[k] - lo[k]) / 2, 1.0); }
    constexpr double a = 6378137.0, b = 6356752.314245179;
    const auto S = [](double t) { return t >= 0 ? std::sqrt(1 + 3 * t) / 2 : 1 - std::sqrt(1 - 3 * t) / 2; };
    const auto unorm16 = [](double v) { return std::uint16_t(std::lround(std::clamp(v, 0.0, 1.0) * 65535.0)); };
    for (const auto& m : meshes) {
        if (!m.ecef) continue;
        if (m.material_id >= 256) { ++out.skippedDirect; continue; }
        const std::size_t n = m.ecef_xyz.size() / 3;
        if (n == 0 || m.indices.empty()) continue;
        if (n > 65536) throw Error("pole mesh exceeds 16-bit indices");
        GroundTile::Draw d;
        d.firstIndex = std::uint32_t(out.indices.size());
        d.indexCount = std::uint32_t(m.indices.size());
        d.vertexOffset = std::int32_t(out.poleVertices.size());
        for (std::size_t v = 0; v < n; ++v) {
            const double P[3] = {m.ecef_xyz[v * 3], m.ecef_xyz[v * 3 + 1], m.ecef_xyz[v * 3 + 2]};
            PoleVertex g{};
            std::int16_t* q[3] = {&g.x, &g.y, &g.z};
            for (int k = 0; k < 3; ++k)
                *q[k] = std::int16_t(std::lround(std::clamp((P[k] - out.box[k]) / out.box[3 + k], -1.0, 1.0) * 32767.0));
            g.w = 32767;
            const double X = P[0] / a, Y = P[1] / a, Z = P[2] / b;
            const double qx = face == 2 ? -X / Z : -Y / Z, qy = face == 2 ? -Y / Z : -X / Z;
            g.u = unorm16(8 * S(qx) - cellX);
            g.v = unorm16(1 - (8 * S(qy) - cellY));
            const float depth = m.depth.empty() ? 0.f : m.depth[v];
            if (depth > 0) ++out.depthVertices;
            g.depth = toHalf(depth);
            out.poleVertices.push_back(g);
        }
        for (const auto i : m.indices) out.indices.push_back(std::uint16_t(i));
        out.draws.push_back(d);
    }
    finishMaterials(out, raster, material);   // no climate chapter on the caps (FC34 off): one palette column
    return out;
}

std::array<float, 3> rampColour(const Ramp& r, float depth) {
    const float u = depth > 0 ? std::clamp((std::log2(depth) - r.lo) / (r.hi - r.lo), 0.f, 1.f) : 0.f;
    const float x = u * 255.f;
    const int i = std::min(int(x), 254);
    const float t = x - float(i);
    std::array<float, 3> out{};
    for (int ch = 0; ch < 3; ++ch) out[std::size_t(ch)] = r.rgb[std::size_t(i)][std::size_t(ch)] * (1 - t) + r.rgb[std::size_t(i + 1)][std::size_t(ch)] * t;
    return out;
}
}  // namespace iosmaps::core::ground
