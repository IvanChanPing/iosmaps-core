"""Run the local 24B156 Rattle audit. No app, REA session or input is modified.

python3 -B core-app/tools/ground_audit.py > report.tsv
Exit 1 is expected for gaps. 2 means an invalid scan. Use --prior FILE for a
replacement list of reviewed keys (one per line). MENTIONED means explicit
coverage in the six-stage answer and follow-up only. UNCONFIRMED means no
street draw binding supplied. Supply --bindings TSV of key and capture citation
for manual review. A citation or direct REA record alone does not prove parity.
"""
import argparse
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
TMP = Path("/mnt/HC_Volume_105518598/tmp")
REVIEW = Path("/root/agent-work/projects/iosmaps-rea/codex-review")
SHA = "306f85474974832f7fcae2c2593cfc463c231f68ec8c204f7711096c3c8a1749"
BASE = "DaVinci__ground_base_vertex"
# Specific claims in the prior answer, scoped to the named shader. No automatic
# credit for another shader sharing the same numeric function constant.
PRIOR = [
    "native/0x1b6752150", "native/0x1b655b5dc", "native/0x1b6da3370",
    "shader/" + BASE, "setting/groundElevationScale",
    "port/triangle_z", "port/line_z",
] + ["control/" + BASE + "/" + s for s in (
    "Tile::splineEnabled", "DaVinci::preserveHeight", "DaVinci::preserveHeightDisabled",
    "DaVinci::dualElevationEnabled", "DaVinci::useCameraZBias")]
FC = re.compile(r'MTL_FC_INIT_(\d+)_\w+, !"[^"]+", !"([^"]+)", i32 (\d+)')
FUNCTION = re.compile(r'^([0-9a-fA-F]+)\s+\S+\s+F\s+__TEXT,__text\s+(.+)$')
TOPIC = re.compile(r'ground|elevation|terrain|flattening|heightmap|heightfield', re.I)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def read(path):
    data = path.read_bytes()
    print("SOURCE", path, hashlib.sha256(data).hexdigest(), sep="\t")
    return data.decode()


def scan(args):
    items, facts = defaultdict(list), defaultdict(list)
    bundle = json.loads(read(args.export / "vectorkit-session-evidence-final-20261213.bundle.json"))
    require([a["digest"]["sha256"] for a in bundle["artifacts"]] == [SHA], "wrong target")
    records = bundle["records"]
    require(len({r["evidence_id"] for r in records}) == len(records) == 740,
            "incomplete or different 20261213 snapshot")
    print("SNAPSHOT", SHA, len(records), sep="\t")
    # REA accepts both symbolic and numeric selectors. Resolve only exact, unique
    # names from this snapshot. Never attribute a body to a guessed address.
    addresses = defaultdict(set)
    for r in records:
        if r["operation"] == "list_procedures":
            for proc in r["normalized_result"]:
                addresses[proc["value"]].add(proc["address"])
    for r in records:
        if r["operation"] not in ("procedure_pseudo_code", "procedure_assembly", "analyze_function"):
            continue
        result = r["normalized_result"]
        if isinstance(result, dict):
            result = result.get("assembly") or result.get("pseudocode")
        if result:
            selector = r["parameters"]["procedure"]
            if not re.fullmatch(r"0x[0-9a-fA-F]+", selector):
                matches = addresses[selector]
                require(len(matches) == 1, "unresolved selector " + selector)
                selector = next(iter(matches))
            addr = hex(int(selector, 16))
            facts["native/" + addr].append(r["operation"] + " " + r["evidence_id"])
    # Match the owning function name, excluding unrelated parameter types.
    symbols = args.export / "vectorkit-original-symbols.txt"
    for i, line in enumerate(read(symbols).splitlines(), 1):
        m = FUNCTION.match(line)
        if m and TOPIC.search(m[2].split("(")[0]):
            items["native/" + hex(int(m[1], 16))].append(f"{symbols.name}:{i} {m[2]}")
    require(any(k.startswith("native/") for k in items), "no ground symbols")

    files = sorted(args.ir.glob("*.ll"))
    require(len(files) >= 23, "incomplete shader export")
    for path in files:
        source = read(path)
        matches = list(FC.finditer(source))
        require(len(matches) == source.count('section "air.fc_initializer"'), path.name)
        if not re.search("ground|ribbon|elevated", path.stem, re.I) and not any(
                TOPIC.search(m[2]) or "preserveHeight" in m[2] for m in matches):
            continue
        items["shader/" + path.stem].append(path.name)
        indices = set()
        for m in matches:
            key = f"control/{path.stem}/{m[2]}"
            require(m[1] == m[3] and m[1] not in indices and key not in items, key)
            indices.add(m[1])
            location = source.count("\n", 0, m.start()) + 1
            items[key].append(f"{path.name}:{location} FC{m[1]}")
    require("shader/" + BASE in items, "missing base vertex shader")

    for name in ("groundSettings.json", "groundSettingsNight.json"):
        settings = json.loads(read(args.settings / name))
        for level in range(1, 21):
            require("groundElevationScale" in settings[str(level)], f"{name} zoom {level}")
        for level, properties in settings.items():
            for prop, value in properties.items():
                items["setting/" + prop].append(f"{name}/{level}={value}")

    # Detect direct field consumption only. An indirect reader needs separate review.
    cpp = HERE.parent / "app/src/main/cpp"
    header = read(HERE.parents[1] / "renderer-core/dv3d.hpp")
    mesh = read(cpp / "mesh.cpp")
    start = mesh.index("TileMesh buildDetailMesh(")
    body = mesh[start:mesh.index("TileMesh buildFootprintMesh(", start)]
    body = re.sub(r"//[^\n]*|/\*.*?\*/", "", body, flags=re.S)
    for field in ("triangle_z", "line_z", "z_div"):
        require(re.search(r"\b" + field + r"\b", header), field)
        key = "port/" + field
        items[key].append("dv3d.hpp -> mesh.cpp buildDetailMesh")
        if re.search(r"(?:\.|->)\s*" + field + r"\b", body):
            facts[key].append("direct reference only")

    if args.bindings:
        for line in read(args.bindings).splitlines():
            key, citation = line.split("\t")
            require(key in items and key.startswith(("control/", "shader/", "setting/"))
                    and citation.strip(), "invalid binding " + key)
            facts[key].append("manual citation " + citation)
    prior = read(args.prior).splitlines() if args.prior else PRIOR
    require(prior, "empty prior list")
    rows = [("prior", k, "named") for k in prior]
    rows.extend(("fact", k, " | ".join(facts[k])) for k in sorted(items) if facts.get(k))
    rows.extend(("item", k, " | ".join(v)) for k, v in sorted(items.items()))
    rows.append(("end", str(len(items)), "complete"))
    require(all(v and not re.search(r"[\r\n\t]", v) for row in rows for v in row), "invalid TSV")
    return "".join("\t".join(row) + "\n" for row in rows), len(items)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rattle", type=Path, default=TMP / "rattle-20261220-1507")
    parser.add_argument("--export", type=Path, default=REVIEW / "native-reconstruction-20261213")
    parser.add_argument("--ir", type=Path, default=TMP / "vk-metal-davinci")
    parser.add_argument("--settings", type=Path, default=REVIEW /
                        "engine-locations/resources/24B156__iPhone17,1/root/System/Library/PrivateFrameworks/VectorKit.framework")
    parser.add_argument("--prior", type=Path)
    parser.add_argument("--bindings", type=Path)
    args = parser.parse_args()
    data, count = scan(args)
    require(TMP.stat().st_dev != Path("/").stat().st_dev, "need mounted temporary storage")
    libs = ["core", "os,core", "access,core,os", "heap,core,access,os", "global,core",
            "alloc,core,global", "std,core,access,alloc,global,heap,os"]
    with tempfile.TemporaryDirectory(dir=TMP) as work:
        exe = Path(work) / "ground_audit"
        cmd = ["./rattle", "build", "--unproved", "--crate-name", "ground_audit",
               "--output", exe, "--library-crates", "core,os,access,heap,global,alloc,std"]
        for lib in libs:
            name, sep, deps = lib.partition(",")
            cmd.append(f"{name}=library/{name}/src/lib.rt{sep}{deps}")
        cmd.append(f"ground_audit={HERE}/ground_audit.rt,core,std")
        subprocess.run(cmd, cwd=args.rattle, env=dict(os.environ, TMPDIR=work),
                       stdout=sys.stderr, check=True)
        result = subprocess.run([exe], input=data, text=True, stdout=subprocess.PIPE)
        require(result.returncode in (0, 1) and result.stdout.splitlines()[-1].startswith(
            f"TOTAL\t{count}\t"), "invalid or incomplete Rattle scan")
        print(result.stdout, end="")
        return result.returncode


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError, subprocess.SubprocessError, IndexError) as error:
        print(f"Invalid audit: {error}", file=sys.stderr)
        sys.exit(2)
