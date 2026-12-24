// latitude_cache_check — latitude-line tiles (layer 5, buildGeoLineMesh) must come back from disk with the kind the app reads them with
// (core.cpp Work::Load, diskKind). Phone log 2026-12-24 (build 122): every one was refused, deleted and downloaded again.
// Two tiles: one without any latitude line (as most are) and one with the Equator.
// Usage: latitude_cache_check <full stylesheet .styl> <scratch file>. Exit 0 = passed.
#include "mesh.hpp"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
using namespace iosmaps::core;

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("usage: latitude_cache_check style.styl scratch.imc");
        std::ifstream in(argv[1], std::ios::binary);
        const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), {}};
        const std::shared_ptr<const style::Sheet> sheet = style::Sheet::parse(bytes.data(), bytes.size());
        for (const bool equator : {false, true}) {
            VectorTile tile;
            tile.lines.attrs = {{}, equator ? style::Attrs{{5, 1}, {161, 4}} : style::Attrs{{1, 2}}};
            tile.lines.xy = {0.f, .5f, 1.f, .5f}; tile.lines.shapes = {{0, 2}}; tile.lines.shapeAttrs = {1};
            const TileMesh built = buildGeoLineMesh(tile, sheet, 5);
            TileMesh loaded; std::string error;
            if (built.vertices.empty() == equator) throw std::runtime_error("latitude line geometry");
            if (!writeMesh(argv[2], built, error) || !readMesh(argv[2], diskKind(5), sheet, loaded, error)) throw std::runtime_error("latitude lines: " + error);
            if (loaded.vertices.size() != built.vertices.size() || loaded.indices != built.indices) throw std::runtime_error("changed on disk");
            if (readMesh(argv[2], 5, sheet, loaded, error)) throw std::runtime_error("another kind was accepted");
            std::printf("%s: %zu vertices kept on disk; read as kind 5: %s\n", equator ? "Equator" : "no latitude line", built.vertices.size(), error.c_str());
        }
        std::remove(argv[2]);
        return 0;
    } catch (const std::exception& e) { std::fprintf(stderr, "FAIL %s\n", e.what()); return 1; }
}
