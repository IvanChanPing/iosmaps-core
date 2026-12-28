// Purpose: validate flat detail retention through the actual Apple decoder, compact builder, styling and disk owner.
// Invocation: Actions detail_check fixture.styl live.styl z14.vmp4 z17.vmp4 output.imc;
// host-only --lanes live.styl output.imc checks the painted lanes (bus, bike) and the lane lines (width, dashes, double);
// host-only --road-cover live.styl screenshot.vmp4 also exercises the captured road/land-cover regression.
// Contract: preserve source triangles/mappings; lane geometry and disk bytes never depend on display zoom.
// Verification: synthetic material/unit assertions and real style-58 content/packing checks below; pixels via tour.
#include "mesh.hpp"
#include "street_light.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
using namespace iosmaps::core;
namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
std::vector<std::uint8_t> bytes(const char* path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "fixture not readable");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
std::shared_ptr<const style::Sheet> sheet(const char* path) {
    const auto data = bytes(path);
    return style::Sheet::parse(data.data(), data.size());
}
std::vector<MeshVertex> expand(const TileMesh& m) {
    std::vector<MeshVertex> out;
    for (const auto& c : m.chunks) for (std::size_t i = c.first; i < c.first + c.count; ++i) {
        require(m.indices[i] <= 65535 && c.vertexOffset + m.indices[i] < m.vertices.size(), "invalid UInt16 domain");
        out.push_back(m.vertices[c.vertexOffset + m.indices[i]]);
    }
    require(out.size() == m.indices.size(), "incomplete index domains");
    return out;
}
void roundtrip(const TileMesh& mesh, const char* path) {
    const auto original = expand(mesh);
    const auto packed = mesh.vertices;
    const auto indices = mesh.indices;
    std::string error;
    if (!writeMesh(path, mesh, error)) throw std::runtime_error(error);
    TileMesh restored;
    if (!readMesh(path, 2, mesh.style->sheet, restored, error)) throw std::runtime_error(error);
    const auto reloaded = expand(restored);
    require(original.size() == reloaded.size() &&
            std::memcmp(original.data(), reloaded.data(), original.size() * sizeof(MeshVertex)) == 0, "disk changed triangles");
    require(mesh.style->materials == restored.style->materials, "disk lost the street materials");
    require(mesh.style->stripes == restored.style->stripes && mesh.style->tileMetres == restored.style->tileMetres,
            "disk lost detail mapping or metre scale");
    for (int z : {12, 14, 18, 20, 14}) {
        const auto a = styleMesh(*mesh.style, z), b = styleMesh(*restored.style, z);
        require(a.batches.size() == b.batches.size(), "disk changed material count");
        for (std::size_t i = 0; i < a.batches.size(); ++i) {
            const auto& x = a.batches[i]; const auto& y = b.batches[i];
            require(x.kind == y.kind && x.first == y.first && x.count == y.count && x.argb == y.argb &&
                    x.halfWidthPt == y.halfWidthPt && x.order == y.order && x.pass == y.pass &&
                    x.stripe == y.stripe && x.widthInTileUnits == y.widthInTileUnits &&
                    x.runPeriods == y.runPeriods && x.sideOffset == y.sideOffset, "disk changed style output");
        }
    }
    require(indices == mesh.indices && packed.size() == mesh.vertices.size() &&
            std::memcmp(packed.data(), mesh.vertices.data(), packed.size() * sizeof(MeshVertex)) == 0, "zoom rebuilt geometry");
    require(mesh.gpuBytes() == mesh.vertices.size() * 12 + mesh.indices.size() * 2, "expanded detail GPU format");
}
}
int main(int argc, char** argv) {
    try {
        // Purpose: prevent land-cover PID104 values from sorting above road beds in the shared street pass.
        // Invocation: --road-cover with retained17/38676/49274; production decoder, builder and restyler.
        // Contract: grass remains present in its separate pre-road pass; source geometry/colours stay intact.
        // Verification: baseline fails this real-tile case; all four restyle zooms must preserve separation.
        if (argc == 4 && std::string(argv[1]) == "--road-cover") {
            const auto raw = bytes(argv[3]);
            const auto chapter = readTileChapter(raw.data(), raw.size(), 100);
            const auto decoded = iosmaps::read_surface_meshes(chapter.data(), chapter.size());
            require(decoded.size() == 26, "screenshot fixture identity/count changed");
            const auto mesh = buildDetailMesh(decoded, sheet(argv[2]), 17, 231);
            for (int zoom : {16, 17, 18, 19}) {
                const auto styled = styleMesh(*mesh.style, zoom);
                std::size_t land = 0, road = 0;
                for (const auto& feature : mesh.style->features) {
                    if (!feature.rings) continue;
                    const auto material = attrValue(mesh.style->attrs[feature.attrs], 100);
                    if (!material || (*material != 0 && *material != 10)) continue;
                    const auto found = std::find_if(styled.batches.begin(), styled.batches.end(), [&](const auto& b) {
                        return b.first == feature.firstIndex && b.count == feature.indexCount && (b.argb >> 24);
                    });
                    require(found != styled.batches.end(), "road/land-cover geometry was dropped");
                    if (*material == 10) { ++land; require(found->pass == 6, "land cover still paints in the road pass"); }
                    else { ++road; require(found->pass == 3, "road bed left its street pass"); }
                }
                require(land == 6 && road == 2, "screenshot road/land-cover coverage changed");
            }
            std::cout << "road-cover: six land-cover surfaces precede two road beds at zoom16..19\n";
            return 0;
        }
        // Painted lanes: never the stylesheet's yellow; nothing without their material, that material's colour per look with it.
        if (argc == 4 && std::string(argv[1]) == "--lanes") {
            std::vector<iosmaps::SurfaceMesh> lane(2);
            lane[1].attributes = {{5, 19}, {100, 0}};   // the road under it
            lane[1].material_id = 0x110200000000012eull;
            lane[1].triangles = {0, 0, 1, 0, 1, 1};
            lane[0].attributes = {{5, 19}, {100, 18}, {101, 1}};
            lane[0].material_id = 0x11020000000000d9ull;
            lane[0].triangles = {0, 0, 1, 0, 1, 1};
            const auto mesh = buildDetailMesh(lane, sheet(argv[2]), 17, 231);
            require(mesh.style->features.size() == 2 && mesh.style->materials == std::vector<std::uint64_t>{0x11020000000000d9ull, 0x110200000000012eull}, "lane material lost");
            require(styleMesh(*mesh.style, 18).batches.size() == 1, "a lane without its material must not be drawn");
            MeshStyle painted = *mesh.style;
            painted.streetPaint[0x11020000000000d9ull].argb[0][18] = 0xffe5b0aeu;
            painted.streetPaint[0x11020000000000d9ull].argb[kLookNav][18] = 0xffe2abaau;
            painted.streetPaint[0x11020000000000d9ull].order[0][18] = painted.streetPaint[0x11020000000000d9ull].order[kLookNav][18] = 0xfff;
            const auto a = styleMesh(painted, 18), b = styleMesh(painted, 18, kLookNav);
            require(a.batches.size() == 2 && a.batches[1].argb == 0xffe5b0aeu && b.batches.size() == 2 && b.batches[1].argb == 0xffe2abaau, "lane colour, over the road");
            require(styleMesh(painted, 16).batches.size() == 1, "a lane must be hidden below its zoom");
            roundtrip(mesh, argv[3]);
            // Lane lines: one Apple mesh of two lines, 0.5 + 0.25 tile long; double dashed 0.3 m, repeat 10 x the width.
            std::vector<iosmaps::SurfaceMesh> marks(1);
            marks[0].attributes = {{5, 19}, {100, 7}, {101, 2}, {102, 1}};
            marks[0].material_id = 0x110200000000025bull;
            marks[0].lines = {{0, 0, 0.25f, 0, 0.5f, 0}, {0, 0.5f, 0, 0.75f}};
            const auto line = buildDetailMesh(marks, sheet(argv[2]), 17, 231);
            require(line.style->features.size() == 1 && line.style->materials == std::vector<std::uint64_t>{0x110200000000025bull}, "lane line material lost");
            require(line.vertices.size() == 10 && std::abs(line.style->stripes[0][0] - 0.75f) < 1e-6f, "lane line length");
            for (std::size_t v = 0; v < line.vertices.size(); ++v) {   // distance goes on over the gap between the two lines
                const float x = line.vertices[v].x / 32767.f * line.quant[0] + line.quant[2], y = line.vertices[v].y / 32767.f * line.quant[1] + line.quant[3];
                const float want = y < 0.4f ? x : 0.5f + (y - 0.5f), got = (std::abs(line.heights[2 * v + 1]) - 1) / 32766.f * 0.75f;
                require(std::abs(want - got) < 1e-4f, "distance along a lane line");
            }
            MeshStyle drawn = *line.style;
            auto& paint = drawn.streetPaint[0x110200000000025bull];
            paint.argb[0][18] = 0xfff3f3f3u; paint.width[0][18] = 0.3f; paint.stripe = 1 / 3.f; paint.repeat = 10; paint.twin = true;
            const auto two = styleMesh(drawn, 18);
            require(two.batches.size() == 2 && styleMesh(drawn, 16).batches.empty(), "double line, hidden below its zoom");
            for (const auto& b : two.batches)
                require(b.pass == 4 && b.argb == 0xfff3f3f3u && std::abs(b.halfWidthPt * 231 - 0.05f) < 1e-5f && std::abs(std::abs(b.sideOffset) * 231 - 0.1f) < 1e-5f &&
                        std::abs(b.runPeriods - 0.75f * 231 / 3) < 1e-3f && b.stripe[3] == paint.stripe, "double line measures");
            require(two.batches[0].sideOffset == -two.batches[1].sideOffset, "double line sides");
            auto withPaint = line;
            withPaint.decals = {{0x1102000000000233ull, 0.4f, 0.6f, 12.5f, 0.6f, 0.8f, 0.01f, 0.012f, 0.1f, -0.05f}};
            roundtrip(withPaint, argv[3]);
            TileMesh back; std::string why;
            require(readMesh(argv[3], 2, withPaint.style->sheet, back, why) && back.decals.size() == 1 && back.decals[0].material == 0x1102000000000233ull &&
                    back.decals[0].z == 12.5f && back.decals[0].sine == 0.8f && back.decals[0].slopeY == -0.05f, "disk lost the road arrows and words");
            std::cout << "lanes: coloured by their own material, kept on disk\n";
            return 0;
        }
        require(argc == 6, "usage: detail_check fixture live z14 z17 output");
        std::vector<iosmaps::SurfaceMesh> input(4);
        for (unsigned i = 0; i < 3; ++i) {
            input[i].attributes = {{100, i == 0 ? 3u : i == 1 ? 4u : 11u}, {5, 19}, {1, 2}};
            input[i].triangles = {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
        }
        input[2].has_mapping = true;
        input[2].mapping = {0.25f, 0.125f, 0.25f, 0};
        input[3].attributes = {{101, 1}, {5, 19}, {1, 2}};
        input[3].lines = {{0, 0, 0.5f, 0.25f, 1, 1}};
        const auto synthetic = buildDetailMesh(input, sheet(argv[1]), 14, 1000);
        // Light in 3D: level ground just over 1, a side facing away from the sun (east) clearly darker than one facing it (west).
        require(std::abs(street_light::factor(0, 0, 1) - 1.02) < 0.01, "level ground light");
        require(street_light::factor(0.87, 0, -0.5) < 0.75 && street_light::factor(0.87, 0, 0.5) < street_light::factor(-0.87, 0, 0.5) - 0.2, "side light");
        require(synthetic.vertices.size() == 10, "triangle vertices not shared / lane point duplication");
        require(synthetic.indices.size() == 30 && synthetic.segments == 2, "detail topology changed");
        const auto styled = styleMesh(*synthetic.style, 14);
        for (unsigned pass : {0u, 3u, 4u, 5u})
            require(std::any_of(styled.batches.begin(), styled.batches.end(),
                               [pass](const auto& b) { return b.pass == pass; }), "detail pass missing");
        for (const auto& b : styled.batches) {
            if (b.pass == 4) require(b.widthInTileUnits && std::abs(b.halfWidthPt - 0.002f) < 1e-7f &&
                                     b.argb == 0xfffffb00u, "lane metre width/palette changed");
            if (b.pass == 5) require(b.stripe == std::array<float, 4>{4, 0, -1, 0.5f}, "crosswalk mapping changed");
        }
        roundtrip(synthetic, argv[5]);
        auto live = sheet(argv[2]);
        std::size_t lanes = 0, crosswalks = 0;
        for (int i = 3; i <= 4; ++i) {
            const auto raw = bytes(argv[i]);
            const auto chapter = readTileChapter(raw.data(), raw.size(), 100);
            require(!chapter.empty(), "real detail chapter absent");
            const auto decoded = iosmaps::read_surface_meshes(chapter.data(), chapter.size());
            const auto mesh = buildDetailMesh(decoded, live, i == 3 ? 14 : 17, i == 3 ? 1850 : 231);
            require(!mesh.vertices.empty() && !mesh.style->features.empty(), "real detail decoded empty");
            const auto flat = expand(mesh);
            for (const auto& f : mesh.style->features) {
                if (!f.rings) { ++lanes; continue; }
                require(f.source < decoded.size(), "source material identity lost");
                const auto& src = decoded[f.source];
                require(f.indexCount * 2 == src.triangles.size(), "source triangle count changed");
                for (std::size_t p = 0; p < f.indexCount; ++p) {
                    const auto& v = flat[f.firstIndex + p];
                    require(std::abs(v.x / 32767.f * mesh.quant[0] + mesh.quant[2] - src.triangles[p * 2]) <= mesh.quant[0] / 32767.f + 1e-6f &&
                            std::abs(v.y / 32767.f * mesh.quant[1] + mesh.quant[3] - src.triangles[p * 2 + 1]) <= mesh.quant[1] / 32767.f + 1e-6f,
                            "source position exceeds quantization error");
                }
                const auto material = attrValue(mesh.style->attrs[f.attrs], 100);
                if (material && *material == 11) ++crosswalks;
            }
            roundtrip(mesh, argv[5]);
            std::cout << "detail file=" << argv[i] << " records=" << decoded.size() << " features=" << mesh.style->features.size()
                      << " vertices=" << mesh.vertices.size() << " indices=" << mesh.indices.size() << " gpu_bytes=" << mesh.gpuBytes()
                      << " unmatched=" << mesh.unmatched << '\n';
        }
        require(lanes > 0 && crosswalks > 0, "real fixtures did not exercise lanes and crosswalks");
        const auto serialized = bytes(argv[5]);
        { std::ofstream truncated(argv[5], std::ios::binary | std::ios::trunc);
          truncated.write(reinterpret_cast<const char*>(serialized.data()), serialized.size() - 1); }
        TileMesh bad; std::string error;
        require(!readMesh(argv[5], 2, live, bad, error), "truncated mapping accepted");
        std::remove(argv[5]);
        std::cout << "detail: source triangles, compact indexing, lane units, stripe mapping, restyles and disk retention passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
