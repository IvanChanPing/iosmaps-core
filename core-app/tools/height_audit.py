"""Height audit: every engine part where iOS uses terrain height vs whether ours applies one. Read-only.

python3 -B core-app/tools/height_audit.py > report.tsv     (exit 1 = GAP rows remain, 2 = invalid scan)

Owner 2026-12-21: "enumerate every instance where height of tiles or other things matter, rather than doing them one at
a time as we discover them". iOS side: VectorKit 24B156 per-function dump names (Ghidra, 2026-12-13). The authoritative
list is md::Logic<X, ..., LogicDependencies<TypeList<...ElevationContext...>>>: every engine part that takes the
elevation context says so in its own type, plus classes whose methods are named for elevation / terrain / drape / height.
Ours: exact code lines that apply a height (G = terrain-on factor). The join and the verdict run in Rattle
(height_audit.rt, same build recipe as ground_audit.py). A name match proves iOS code exists for a part, not its maths.
SCRIPTLOOKUP_OK: same driver pattern as ground_audit.py (rattle build --unproved, TSV on stdin), verified this session.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
SRC = HERE.parent / "app/src/main"
TMP = Path("/mnt/HC_Volume_105518598/tmp")
DUMP = Path("/mnt/HC_Volume_105518598/agent-work/projects/iosmaps-rea/codex-review/native-reconstruction-20261213"
            "/vectorkit-gss/functions")
NEVER = r"(?!x)x"
# name, description, iOS name regex, [(our file, regex)], not-applicable reason
PARTS = [
    ("ground", "street ground raised by terrain (DaVinci ground z*T*G*W)",
     r"HeightMeshBuilder::|DaVinciGroundRenderLayer::|ElevatedTerrainHeightProvider::|DaVinciElevationRaster::elevationInMeters",
     [("cpp/shaders/map.vert", r"liftPx = height\.x"), ("cpp/shaders/map_globe.vert", r"pc\.lift \* height\.x")], None),
    ("raised-roads", "DaVinci style-66 roads with their own heights (elevatedStroke)",
     r"DaVinciCenterLineRoads|ElevatedStroke",
     [("cpp/core.cpp", r"bool daVinciRoads\("), ("cpp/vk_renderer.cpp", r"push\.lift\[i\] = ")], None),
    ("buildings", "3D buildings on the raised ground (Z - T*(1-G))",
     r"_getBuildingTerrainElevation|BuildingRenderLayer::heightAtPoint|DaVinciMetaTileData::cellMinElevation",
     [("cpp/shaders/solid.vert", r"elevation\.y\*\(1\.0-G\)"), ("cpp/shaders/solid_globe.vert", r"elevationBase\.y \* \(1\.0 - G\)")], None),
    ("landmarks", "3D landmark models (bridges, towers) anchored on the ground",
     r"Logic<md::IdentifiedResourceLogic",
     [("cpp/vk_renderer.cpp", r"ecefFromLatLon\(lat,lon,double\(t\.z\)")], None),
    ("trees", "instanced 3D street trees", NEVER,
     [("cpp/vk_renderer.cpp", r"base=double\(t\.z\)\*\(40075016")], None),
    ("point-labels", "place / POI names and icons at a point",
     r"PointLabelFeature::labelPointWithElevationUpdate|StandardLabelMapTile::loadElevationData",
     [("cpp/label_gpu.cpp", r"const double groundH=source\.point")], None),
    ("line-labels", "road names and other labels along a line",
     r"md::LabelFeature::labelPointWithElevationUpdate|md::LabelMarker::elevationOffset|StandardLabelMarker::coordinateNoFallbackElevation",
     [("cpp/label_gpu.cpp", r"groundH=(?!source\.point)")], None),
    ("pins", "search pins / annotations (anchors that follow terrain)",
     r"Logic<md::AnchorLogic|MercatorTerrainAnchor::followsTerrain|MercatorTerrainHeightCache::heightForAnchor|GlobeMercatorTerrainAnchor::",
     [("cpp/core.cpp", r"renderer->groundMetresAt\(p\.lat, p\.lon\)")], None),
    ("route-line", "blue route line (route points' own altitude)",
     r"Logic<md::RouteLineLogic|RouteElevationSource::elevationForCoordinate",
     [("cpp/core.cpp", r"projectLineDegrees\(globeView, ln\.latLon\.data\(\), lineHeights"), ("cpp/apple_directions_net.cpp", r"core::routeHeights\(")], None),
    ("puck", "location dot / navigation puck",
     r"Logic<md::PuckLogic", [("cpp/core.cpp", r"Pins and the location dot follow the raised ground")], None),
    ("navigation-camera", "navigation camera framing", r"Logic<md::NavigationLogic",
     [("cpp/nav_session.cpp", r"elevation")], None),
    ("camera", "camera pivot / zoom against the raised ground",
     r"Logic<md::CameraLogic|MapDataAccess::_globeGroundCoordinateForScreenPoint",
     [("cpp/camera.hpp", r"elevation|terrain")], None),
    ("tap-hit-test", "screen tap -> map point on the raised ground", r"MapDataAccess::heightAtCoordinate|md::World::getElevation",
     [("cpp/core.cpp", r"bool unproject\(.*height")], None),
    ("overlays-draping", "app overlays draped on terrain (polygons, strokes)",
     r"Logic<md::DrapingLogic|Logic<md::OverlaysLogic|COverlayRenderLayer::drapeOnTerrainIfNecessary|ClientDrapedPolygonRenderLayer::",
     [("cpp/core.cpp", r"drapeMetres\[i\] = renderer->groundMetresAt")], None),
    ("tile-selection", "which tiles load, using tile height bounds",
     r"Logic<md::TileSelectionLogic|Logic<md::ResolvedSceneLogic|DaVinciGroundMetaData::elevationBoundsForTile",
     [("cpp/core.cpp", r"elevationBounds|heightBounds")], None),
    ("lighting", "lighting using elevation", r"Logic<md::LightingLogic", [("cpp/vk_renderer.cpp", r"light.*elevation")], None),
    ("flyover", "Flyover meshes on their own datum", r"Logic<md::FlyoverTileDataLogic|FlyoverDsmTileData::|FlyoverRouteElevationSource",
     [("cpp/core.cpp", r"flyover height datum|Shared height datum")], None),
    ("transit", "transit line markers at a ground point", r"TransitLogic::getTransitLineMarkersForSelectionAtGroundPoint",
     [("cpp/core.cpp", r"transit.*ground")], None),
    ("venue-indoor", "indoor venue levels", r"Logic<md::VenueLogic|VenueLogicContext::", [], "no indoor venue maps in this app"),
    ("ar-walking", "AR walking labels", r"ARWalking|HighPrecisionAltitude", [], "no AR walking in this app"),
]


def require(ok, message):
    if not ok:
        raise ValueError(message)


def ios_names():
    out = []
    for f in sorted(DUMP.iterdir()):
        if f.suffix != ".c":
            continue
        with f.open(errors="replace") as fh:
            for _ in range(4):
                line = fh.readline()
                if line.startswith("// name: "):
                    out.append((f.stem, line[len("// name: "):].strip()))
                    break
    require(len(out) > 60000, "VectorKit dump incomplete")
    return out


def rows():
    names = ios_names()
    data = []
    for name, about, ios_re, ours, na in PARTS:
        data.append(("part", name, about))
        rx = re.compile(ios_re)
        seen = set()
        for addr, fn in names:
            if not rx.search(fn) or fn.startswith("std::__function"):
                continue
            short = re.sub(r"LogicDependencies<.*", "...>", fn)[:180]
            if short not in seen:
                seen.add(short)
                data.append(("ios", name, f"{addr} {short}"))
        for rel, pat in ours:
            path = SRC / rel
            require(path.exists(), f"missing {path}")
            prx = re.compile(pat, re.I)
            for no, text in enumerate(path.read_text(errors="replace").splitlines(), 1):
                if prx.search(text):
                    data.append(("ours", name, f"{rel}:{no} {' '.join(text.split())[:160]}"))
        if na:
            data.append(("na", name, na))
    data.append(("end", str(len(data)), "complete"))
    require(all(v and not re.search(r"[\r\n\t]", v) for row in data for v in row), "invalid TSV")
    return "".join("\t".join(r) + "\n" for r in data), len(data) - 1


def main():
    data, count = rows()
    rattle = TMP / "rattle-20261220-1507"
    libs = ["core", "os,core", "access,core,os", "heap,core,access,os", "global,core",
            "alloc,core,global", "std,core,access,alloc,global,heap,os"]
    with tempfile.TemporaryDirectory(dir=TMP) as work:
        exe = Path(work) / "height_audit"
        cmd = ["./rattle", "build", "--unproved", "--crate-name", "height_audit",
               "--output", exe, "--library-crates", "core,os,access,heap,global,alloc,std"]
        for lib in libs:
            name, sep, deps = lib.partition(",")
            cmd.append(f"{name}=library/{name}/src/lib.rt{sep}{deps}")
        cmd.append(f"height_audit={HERE}/height_audit.rt,core,std")
        subprocess.run(cmd, cwd=rattle, env=dict(os.environ, TMPDIR=work), stdout=sys.stderr, check=True)
        result = subprocess.run([exe], input=data, text=True, stdout=subprocess.PIPE)
        require(result.returncode in (0, 1) and result.stdout.splitlines()[-1].startswith(f"TOTAL\t{count}\t"),
                f"invalid or incomplete Rattle join (exit {result.returncode})")
        print(result.stdout, end="")
        return result.returncode


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError, subprocess.SubprocessError, IndexError) as error:
        print(f"Invalid audit: {error}", file=sys.stderr)
        sys.exit(2)
