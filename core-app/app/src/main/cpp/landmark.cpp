// landmark.cpp — see landmark.hpp. Straight ports of the old test app's verified code (sources named per function).
#include "landmark.hpp"
#include "../../../../../renderer-core/native_tile.hpp"
#include "third_party/meshoptimizer/meshoptimizer.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace iosmaps::core::landmark {
namespace {
struct In {
    const std::uint8_t* d; std::size_t n, p = 0;
    void need(std::size_t k) const { if (k > n || p > n - k) throw std::runtime_error("DvMt truncated"); }
    std::uint64_t u(unsigned k) { need(k); std::uint64_t v = 0; for (unsigned i = 0; i < k; ++i) v |= std::uint64_t{d[p + i]} << (8 * i); p += k; return v; }
    std::uint64_t varint() {
        std::uint64_t v = 0;
        for (int s = 0; s < 70; s += 7) { const auto b = u(1); v |= (b & 127) << s; if (b < 128) return v; }
        throw std::runtime_error("DvMt varint");
    }
};
// TreeAssets.value: ARGB for colour kinds 0 / 7, else 0 (skipped by exact size per kind).
std::uint32_t value(In& in, unsigned kind) {
    switch (kind) {
        case 0: { const auto r = in.u(1), g = in.u(1), b = in.u(1), a = in.u(1); return std::uint32_t(a << 24 | r << 16 | g << 8 | b); }
        case 7: { const auto r = in.u(1), g = in.u(1), b = in.u(1); return std::uint32_t(0xff000000u | r << 16 | g << 8 | b); }
        case 1: case 4: in.u(1); return 0;
        case 2: case 3: in.u(4); return 0;
        case 5: in.need(8); in.p += 8; return 0;
        case 9: in.need(12); in.p += 12; return 0;
        case 6: { const auto n = in.u(1); in.need(n * 8); in.p += n * 8; return 0; }
        case 8: { const auto n = in.u(1); in.need(n * 7); in.p += n * 7; return 0; }
        default: throw std::runtime_error("unknown DvMt property kind");
    }
}
// TreeAssets.properties(in, version, zoom, 8, false): key-8 colour (inclusive range edges), consumes the block.
std::uint32_t properties(In& in, std::uint32_t version, int zoom) {
    const auto count = in.u(2);
    std::uint32_t colour = 0;
    for (std::uint64_t q = 0; q < count; ++q) {
        const auto kind = unsigned(in.u(1));
        const auto size = version >= 21 ? in.varint() : 0;
        if (kind >= 10) { in.need(size); in.p += size; continue; }
        const auto key = in.u(1), flag = in.u(1);
        const auto ranges = flag == 0 ? 1 : in.u(1);
        std::uint32_t first = 0, inRange = 0;
        for (std::uint64_t r = 0; r < ranges; ++r) {
            int start = 0, end = 24;
            if (flag != 0) { start = int(in.u(1)); end = int(in.u(1)); }
            const auto v = value(in, kind);
            if (key == 8 && (kind == 0 || kind == 7)) {
                if (r == 0) first = v;
                if (inRange == 0 && zoom >= start && zoom <= end) inRange = v;
            }
        }
        if (key == 8 && (kind == 0 || kind == 7)) colour = inRange ? inRange : first;
    }
    return colour;
}
// Walks header + sheet + every variant (TreeAssets.baseColour / firstTexture); returns the sheet colour.
std::uint32_t walk(In& in, int zoom) {
    if (in.n < 20 || std::memcmp(in.d, "DvMt", 4) != 0) throw std::runtime_error("not a DvMt material");
    in.p = 4;
    const auto version = std::uint32_t(in.u(4));
    in.u(8); in.u(2);
    const auto sheet = properties(in, version, zoom);
    const auto count = in.u(2);
    for (std::uint64_t m = 0; m < count; ++m) {
        if (version >= 19) in.u(2);
        const auto pairs = in.u(2);
        in.need(pairs * 6); in.p += pairs * 6;
        properties(in, version, zoom);
        if (version >= 20) in.varint();
    }
    return sheet;
}
int le24(const std::vector<std::uint8_t>& b, std::size_t o) { return b[o] | b[o + 1] << 8 | b[o + 2] << 16; }
}  // namespace

std::vector<iosmaps::TreeInstance> readLandmarks(const std::uint8_t* d, std::size_t size) {
    std::vector<iosmaps::TreeInstance> out;
    std::size_t p = 0;
    auto need = [&](std::size_t n) { if (n > size - p) throw iosmaps::DecodeError("ch147 truncated"); };
    auto u = [&](unsigned n) { need(n); std::uint64_t v = 0; for (unsigned i = 0; i < n; ++i) v |= std::uint64_t{d[p + i]} << (8 * i); p += n; return v; };
    auto f32 = [&]() { const auto raw = static_cast<std::uint32_t>(u(4)); float f; std::memcpy(&f, &raw, 4); return f; };
    const auto version = static_cast<std::uint32_t>(u(4));
    const auto n = static_cast<unsigned>(u(2));
    for (unsigned k = 0; k < n; ++k) {
        const auto f = static_cast<unsigned>(u(1));
        std::uint64_t asset = 0, key2 = 0;
        if (f & 1) { asset = u(version >= 0x11 ? 8 : 4); if (version > 0x14) key2 = u(8); else u(2); } else u(2);
        if (f & 2) u(8);
        if (f & 0x10) u(1);
        const unsigned count = (f & 4) ? static_cast<unsigned>(u(2)) : 1;
        if (!(f & 8)) continue;   // ch147 landmarks always carry inline transforms; nothing to place otherwise
        for (unsigned j = 0; j < count; ++j) {
            float v[10];
            for (auto& x : v) x = f32();
            if (version >= 0x14) u(2);
            if (((asset >> 48) & 0xff) != 8) continue;
            iosmaps::TreeInstance t; t.assetKey = asset; t.materialMapKey = key2;
            t.x = v[0]; t.y = v[1]; t.z = v[2]; t.sx = v[3]; t.sy = v[4]; t.sz = v[5]; t.yaw = 2.f * std::atan2(v[8], v[9]);
            out.push_back(t);
        }
    }
    return out;
}

std::uint32_t baseColour(const std::vector<std::uint8_t>& dvmt, int zoom, std::uint32_t fallback) {
    In in{dvmt.data(), dvmt.size()};
    const auto sheet = walk(in, zoom);   // variant -1 = the sheet's colour (TreeAssets default)
    return sheet ? sheet : fallback;
}

std::vector<std::uint8_t> firstTexture(const std::vector<std::uint8_t>& dvmt) {
    try {
        In in{dvmt.data(), dvmt.size()};
        walk(in, 16);
        if (in.p >= in.n) return {};
        if (in.u(1) == 0) return {};
        in.u(4);
        const auto format = in.u(1);
        in.u(1);
        const auto length = in.varint();
        if (format != 1 || length < 16 || length > in.n - in.p) return {};
        std::vector<std::uint8_t> payload(in.d + in.p, in.d + in.p + length);
        const bool astc8 = payload[0] == 0x13 && payload[1] == 0xab && payload[2] == 0xa1 && payload[3] == 0x5c &&
                           payload[4] == 8 && payload[5] == 8 && payload[6] == 1;
        return astc8 ? payload : std::vector<std::uint8_t>{};
    } catch (const std::exception&) { return {}; }
}

std::vector<std::uint64_t> modelMaterials(const iosmaps::DvasModel& m, std::uint64_t map) {
    int mi = -1;
    for (std::size_t i = 0; i < m.mapIds.size(); ++i) if (m.mapIds[i] == map) mi = int(i);
    std::vector<std::uint64_t> ids;
    if (mi < 0) return ids;
    for (const auto& lod : m.lods) for (const auto& p : lod.parts) for (const auto& b : p.materials)
        if (b.first == mi) {
            const auto id = m.materialIds[b.second];
            if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        }
    return ids;
}

Model buildModel(const iosmaps::DvasModel& m, std::uint64_t map, const std::vector<std::uint64_t>& ids,
                 const std::vector<std::uint32_t>& argb, std::vector<std::vector<std::uint8_t>> textures, int lod) {
    Model out;
    int mi = -1;
    for (std::size_t i = 0; i < m.mapIds.size(); ++i) if (m.mapIds[i] == map) mi = int(i);
    if (mi < 0 || m.lods.empty()) throw std::runtime_error("model binds nothing for this material map");
    // TreeAssets.atlas: textures stacked top to bottom (ASTC block rows concatenate; narrower rows pad with their last
    // block); rects = u0, v0, du, dv inset by half a texel; height capped at 8192 px.
    std::vector<float> rects(ids.size() * 4, 0.f);
    int width = 0, height = 0;
    for (auto& t : textures) {
        if (t.empty()) continue;
        const int w = le24(t, 7), h = le24(t, 10);
        if (w <= 0 || h <= 0 || w % 8 || h % 8 || t.size() != std::size_t(16 + (w / 8) * (h / 8) * 16) || height + h > 8192) { t.clear(); continue; }
        width = std::max(width, w); height += h;
    }
    if (height > 0) {
        const int bw = width / 8;
        out.atlas.assign(std::size_t(16 + bw * (height / 8) * 16), 0);
        int y = 0;
        for (std::size_t i = 0; i < textures.size(); ++i) {
            const auto& t = textures[i];
            if (t.empty()) continue;
            if (y == 0) std::copy(t.begin(), t.begin() + 16, out.atlas.begin());
            const int w = le24(t, 7), h = le24(t, 10), tw = w / 8;
            for (int r = 0; r < h / 8; ++r) {
                const std::size_t src = std::size_t(16 + r * tw * 16), dst = std::size_t(16 + ((y / 8 + r) * bw) * 16);
                std::copy(t.begin() + std::ptrdiff_t(src), t.begin() + std::ptrdiff_t(src + std::size_t(tw) * 16), out.atlas.begin() + std::ptrdiff_t(dst));
                for (int c = tw; c < bw; ++c)
                    std::copy(t.begin() + std::ptrdiff_t(src + std::size_t(tw - 1) * 16), t.begin() + std::ptrdiff_t(src + std::size_t(tw) * 16),
                              out.atlas.begin() + std::ptrdiff_t(dst + std::size_t(c) * 16));
            }
            rects[i * 4] = 0.5f / width; rects[i * 4 + 1] = (y + 0.5f) / height;
            rects[i * 4 + 2] = (w - 1.f) / width; rects[i * 4 + 3] = (h - 1.f) / height;
            y += h;
        }
        for (int k = 0; k < 3; ++k) {
            const int v = k == 0 ? width : k == 1 ? height : 1;
            out.atlas[std::size_t(7 + k * 3)] = std::uint8_t(v); out.atlas[std::size_t(8 + k * 3)] = std::uint8_t(v >> 8);
            out.atlas[std::size_t(9 + k * 3)] = std::uint8_t(v >> 16);
        }
        out.atlasW = width; out.atlasH = height;
    }
    // native_jni.cpp buildMesh, LOD 0: parts bound to this map; atlas uv = rect.xy + clamp(uv, 0, 1) * rect.zw.
    for (const auto& p : m.lods[std::size_t(std::clamp(lod, 0, int(m.lods.size()) - 1))].parts) {
        int mat = -1;
        for (const auto& b : p.materials) if (b.first == mi) mat = b.second;
        if (mat < 0) continue;
        ++out.parts;
        std::uint32_t colour = 0xff808080u; const float* rect = nullptr;
        for (std::size_t i = 0; i < ids.size(); ++i) if (ids[i] == m.materialIds[std::size_t(mat)]) {
            colour = argb[i];
            if (rects[i * 4 + 2] > 0.f && p.uvs.size() == p.positions.size() / 3 * 2) rect = &rects[i * 4];
        }
        if (rect) ++out.textured;
        for (const auto vi : p.indices) {
            const std::size_t v = vi;
            Vertex o{};
            o.x = p.positions[v * 3]; o.y = p.positions[v * 3 + 1]; o.z = p.positions[v * 3 + 2];
            const auto sn = [](float f) { return std::int8_t(std::lround(std::clamp(f, -1.f, 1.f) * 127.f)); };
            o.nx = sn(p.normals[v * 3]); o.ny = sn(p.normals[v * 3 + 1]); o.nz = sn(p.normals[v * 3 + 2]); o.tex = rect ? 127 : 0;
            o.r = std::uint8_t(colour >> 16); o.g = std::uint8_t(colour >> 8); o.b = std::uint8_t(colour); o.a = 255;
            o.u = rect ? rect[0] + std::clamp(p.uvs[v * 2], 0.f, 1.f) * rect[2] : 0.f;
            o.v = rect ? rect[1] + std::clamp(p.uvs[v * 2 + 1], 0.f, 1.f) * rect[3] : 0.f;
            out.vertices.push_back(o);
        }
    }
    if (out.vertices.empty()) throw std::runtime_error("landmark model has no triangles for this map");
    // Neighbouring triangles share their corners, so the phone works out each corner once (owner 2026-12-25 "Sig lag wit tre"; meshoptimizer README, Indexing).
    std::vector<unsigned> remap(out.vertices.size());
    out.indices.resize(out.vertices.size());
    const auto count = meshopt_generateVertexRemap(remap.data(), nullptr, out.vertices.size(), out.vertices.data(), out.vertices.size(), sizeof(Vertex));
    std::vector<Vertex> shared(count);
    meshopt_remapIndexBuffer(out.indices.data(), static_cast<const std::uint32_t*>(nullptr), out.vertices.size(), remap.data());
    meshopt_remapVertexBuffer(shared.data(), out.vertices.data(), out.vertices.size(), sizeof(Vertex), remap.data());
    out.vertices = std::move(shared);
    for (int i = 0; i < 3; ++i) { const auto at = [i](const Vertex& v) { return i == 0 ? v.x : i == 1 ? v.y : v.z; };
        out.lo[i] = out.hi[i] = at(out.vertices[0]);
        for (const Vertex& v : out.vertices) { out.lo[i] = std::min(out.lo[i], at(v)); out.hi[i] = std::max(out.hi[i], at(v)); } }
    return out;
}
}  // namespace iosmaps::core::landmark
