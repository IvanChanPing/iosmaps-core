// mesh.cpp — see mesh.hpp. Build-once compact tile geometry, per-zoom styling, disk form.
#include "mesh.hpp"
#include "street_light.hpp"
#include "third_party/meshoptimizer/meshoptimizer.h"
#include <algorithm>
#include <type_traits>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace iosmaps::core {
// Changes a feature's client attributes to the Transit look (styleMesh in mesh.hpp).
style::Attrs transitLook(style::Attrs attrs) {
    for (const auto& kv : {std::pair<std::uint32_t, std::uint32_t>{65549, 2}, {65605, 0}}) {
        const auto i = std::lower_bound(attrs.begin(), attrs.end(), kv.first, [](const auto& a, auto key) { return a.first < key; });
        if (i != attrs.end() && i->first == kv.first) i->second = kv.second;
        else attrs.insert(i, kv);
    }
    return attrs;
}
static void setAttr(style::Attrs& attrs, std::pair<std::uint32_t, std::uint32_t> kv) {
    const auto i = std::lower_bound(attrs.begin(), attrs.end(), kv.first, [](const auto& a, auto key) { return a.first < key; });
    if (i != attrs.end() && i->first == kv.first) i->second = kv.second;
    else attrs.insert(i, kv);
}
style::Attrs lookAttrs(style::Attrs attrs, int look) {
    if (look == kLookTransit) return transitLook(std::move(attrs));
    if (look == kLookNav) for (const auto& kv : {std::pair<std::uint32_t, std::uint32_t>{65536, 3}, {65605, 1}}) setAttr(attrs, kv);
    return attrs;
}
std::pair<int, style::Attrs> lookStyle(const style::Sheet& sheet, int own, const style::Attrs& attrs, int look) {
    if (look == kLookBrowse) return {own, attrs};
    auto changed = lookAttrs(attrs, look);
    int s = sheet.match(changed);
    if (look != kLookNav || s >= 0 || own < 0) return {s, std::move(changed)};
    setAttr(changed, {65617, 1});
    s = sheet.match(changed);
    return s >= 0 ? std::pair{s, std::move(changed)} : std::pair{own, attrs};
}

namespace {
// Client attributes for style matching: the values the earlier verified stylesheet test used (light map, standard, GroundMode
// 0 = not the DaVinci detail mode, normal). Meanings inferred from style names (JOURNAL "SLICE 2 FACTS"). Moved from scene.cpp.
constexpr std::pair<std::uint32_t, std::uint32_t> kClient[] = {{65536, 0}, {65537, 0}, {65605, 2}, {65617, 0}};
constexpr float kQ = 32767.f;

// ground: client GroundMode 65617 (StyleLogic::setGroundMode 0x1b675cacc writes 0x10051: Cartographic 0, DaVinci 1).
// Only the globe latitude lines (style 66, buildGeoLineMesh) use 1: their styles 6708/6712/6716 match only with ground 1.
style::Attrs withClient(const AttrList& feature, std::uint32_t ground = 0) {
    style::Attrs out(feature.begin(), feature.end());
    // Client state overrides an identically numbered tile attribute; Sheet requires unique sorted keys.
    for (auto kv : kClient) {
        if (kv.first == 65617) kv.second = ground;
        const auto i = std::lower_bound(out.begin(), out.end(), kv.first, [](const auto& a, auto key) { return a.first < key; });
        if (i != out.end() && i->first == kv.first) i->second = kv.second;
        else out.insert(i, kv);
    }
    return out;
}

std::vector<std::vector<std::uint32_t>> shapesByFeature(const ShapeLayer& layer) {
    std::vector<std::vector<std::uint32_t>> out(layer.attrs.size());
    for (std::uint32_t s = 0; s < layer.shapes.size(); ++s)
        if (layer.shapeAttrs[s] < out.size()) out[layer.shapeAttrs[s]].push_back(s);
    return out;
}

bool visible(std::uint32_t argb) { return (argb >> 24) != 0; }
std::string hex(std::uint32_t argb) { char t[8]; std::snprintf(t, sizeof t, "%06x", argb & 0xFFFFFFu); return t; }
std::string attrText(const AttrList& attrs) {
    std::string list;
    for (const auto& kv : attrs) list += (list.empty() ? "" : ",") + std::to_string(kv.first) + ":" + std::to_string(kv.second);
    return list;
}

// Quantisation box: the tile square plus every point (Apple shapes can reach past the tile edge), per axis.
void setQuant(TileMesh& m, const std::vector<float>& xy, const std::vector<float>& extra = {},
              const std::vector<float>& points = {}) {
    float minX = 0, maxX = 1, minY = 0, maxY = 1;
    // One quantization domain includes both base chapters before any vertex is packed, including border-crossing lines.
    for (const auto* source : {&xy, &extra, &points}) for (std::size_t i = 0; i + 1 < source->size(); i += 2) {
        if (std::isfinite((*source)[i])) { minX = std::min(minX, (*source)[i]); maxX = std::max(maxX, (*source)[i]); }
        if (std::isfinite((*source)[i + 1])) { minY = std::min(minY, (*source)[i + 1]); maxY = std::max(maxY, (*source)[i + 1]); }
    }
    m.quant[0] = std::max((maxX - minX) / 2, 1e-6f);
    m.quant[1] = std::max((maxY - minY) / 2, 1e-6f);
    m.quant[2] = (minX + maxX) / 2;
    m.quant[3] = (minY + maxY) / 2;
}
std::int16_t q16(float v) { return static_cast<std::int16_t>(std::lrint(std::clamp(v, -1.f, 1.f) * kQ)); }
void pushVertex(TileMesh& m, float x, float y, float nx, float ny) {
    // Normals are stored halved (miter length <= 2); map.vert multiplies by 2.
    m.vertices.push_back({q16((x - m.quant[2]) / m.quant[0]), q16((y - m.quant[3]) / m.quant[1]), q16(nx / 2), q16(ny / 2)});
}
// Street-ground height of the vertex just pushed (TileMesh::heights, 2 SNORM16 per vertex). m.heightMetres set first.
// side: sideways offset of a transit line at this vertex (kOffsetRange), 0 everywhere else.
void pushHeight(TileMesh& m, float metres, float side = 0) {
    m.heights.push_back(q16(metres / m.heightMetres)); m.heights.push_back(q16(side / kOffsetRange));
}
// Lane lines: the second number holds the distance along the line instead, along = 0..1 of the length of its Apple mesh, sign = side of the line
// (+ left, - right). map.vert takes both apart again.
void pushAlong(TileMesh& m, float metres, float along, int side) {
    m.heights.push_back(q16(metres / m.heightMetres));
    m.heights.push_back(static_cast<std::int16_t>(side * (1 + std::lrint(std::clamp(along, 0.f, 1.f) * (kQ - 1)))));
}

// Distinct attribute lists + style resolution cache for one build.
struct Interner {
    std::map<style::Attrs, std::uint32_t> index;
    std::vector<style::Attrs> list;
    std::uint32_t of(style::Attrs a) {
        const auto it = index.find(a);
        if (it != index.end()) return it->second;
        const auto n = static_cast<std::uint32_t>(list.size());
        index.emplace(a, n);
        list.push_back(std::move(a));
        return n;
    }
};

// Features that matched a style, sorted by (order at orderZoom, style, attribute list, tile feature): equal looks end up
// next to each other in the index list.
struct Candidate { std::uint32_t order; int style; std::uint32_t attrs; std::uint32_t feature; };
std::vector<Candidate> candidates(const ShapeLayer& layer, const std::vector<std::vector<std::uint32_t>>& shapes,
                                  const style::Sheet& sheet, int orderZoom, Interner& interner, TileMesh& m,
                                  std::uint32_t ground = 0, std::uint32_t requireKey = 0, std::uint32_t excludeKey = 0, bool ownMaterials = false) {
    std::vector<Candidate> out;
    std::map<std::pair<int, std::uint32_t>, std::uint32_t> orderCache;
    for (std::uint32_t f = 1; f < layer.attrs.size(); ++f) {
        // requireKey: keep only features carrying this attribute (style-66 GeographicLineType 161; its borders are not used).
        if (requireKey && std::none_of(layer.attrs[f].begin(), layer.attrs[f].end(),
                                       [&](const auto& kv) { return kv.first == requireKey; })) continue;
        // excludeKey: drop features carrying this attribute (style-66 roads without the globe-only latitude lines, key 161).
        if (excludeKey && std::any_of(layer.attrs[f].begin(), layer.attrs[f].end(),
                                      [&](const auto& kv) { return kv.first == excludeKey; })) continue;
        ++m.featuresIn;
        auto attrs = withClient(layer.attrs[f], ground);
        int s = sheet.match(attrs);
        if (s < 0) {   // station areas (attribute 3 = 59, 60, 61) have a style only in Transit: kept with style -1 = not drawn otherwise
            const auto other = transitLook(attrs);
            const int t = sheet.match(other);
            if (t < 0 && !ownMaterials) { ++m.unmatched; m.unmatchedAttrs.push_back(attrText(layer.attrs[f])); continue; }
            if (shapes[f].empty()) continue;
            if (t < 0) { out.push_back({0, -1, interner.of(std::move(attrs)), f}); continue; }   // a lane line: drawn from its own Apple material
            out.push_back({sheet.resolve(t, other, orderZoom).integer(style::kOrder), -1, interner.of(std::move(attrs)), f});
            continue;
        }
        if (shapes[f].empty()) continue;   // matched but no geometry: nothing to draw at any zoom
        const std::uint32_t a = interner.of(std::move(attrs));
        auto it = orderCache.find({s, a});
        if (it == orderCache.end())
            it = orderCache.emplace(std::make_pair(s, a), sheet.resolve(s, interner.list[a], orderZoom).integer(style::kOrder)).first;
        out.push_back({it->second, s, a, f});
    }
    std::stable_sort(out.begin(), out.end(), [](const Candidate& x, const Candidate& y) {
        return std::tie(x.order, x.style, x.attrs, x.feature) < std::tie(y.order, y.style, y.attrs, y.feature);
    });
    return out;
}

std::shared_ptr<MeshStyle> newStyle(std::uint8_t kind, std::shared_ptr<const style::Sheet> sheet) {
    auto st = std::make_shared<MeshStyle>();
    st->kind = kind;
    st->sheet = std::move(sheet);
    return st;
}

void appendRoadGeometry(TileMesh& m, MeshStyle& st, const ShapeLayer& layer, const style::Sheet& sheet,
                        int orderZoom, Interner& interner, TileMesh& evidence,
                        std::uint32_t ground = 0, std::uint32_t requireKey = 0, std::uint32_t excludeKey = 0, const std::vector<float>* along = nullptr);

// Purpose: port NativeMapGeometry::roadAnchor's longest source path into compact retained label data.
// Invocation: base/road builders before finishMesh; same worker and same attribute interner as geometry.
// Contract: source text/locales stay intact even without a matching style; no glyph work or zoom-specific pruning.
// Paths use the tile quantization domain and 4 bytes per point, including source points beyond the tile boundary.
// Verification: mesh_check checks source attrs, quantization, disk round trip and restyle identity on Actions.
// ground: client GroundMode for the labels' style query (withClient); 1 on the DaVinci road layer, same as its lines.
void appendLabels(TileMesh& m, MeshStyle& st, const ShapeLayer& layer,
                  const std::vector<VectorTile::Label>& labels, bool points, Interner& interner, std::uint32_t ground = 0,
                  const std::vector<std::uint32_t>* floors = nullptr) {
    // One source path per shape, shared by every language; same range owner used elsewhere in the compact tile.
    std::map<std::uint32_t, ShapeRange> paths;
    for (const auto& source : labels) {
        if (source.text.empty() && !points && !source.isShield && !source.way) continue;
        if (std::uint64_t{source.first} + source.count > layer.shapes.size()) throw DecodeError("label shape range");
        std::uint32_t best = source.first;
        double longest = -1;
        for (std::uint32_t s = source.first; s < source.first + source.count; ++s) {
            const auto& shape = layer.shapes[s];
            if (std::uint64_t{shape.start} + shape.count > layer.xy.size() / 2) throw DecodeError("label point range");
            double length = 0;
            for (std::uint32_t p = 1; p < shape.count; ++p) {
                const std::size_t a = 2 * std::size_t{shape.start + p};
                length += std::hypot(layer.xy[a] - layer.xy[a - 2], layer.xy[a + 1] - layer.xy[a - 1]);
            }
            if (shape.count >= (points ? 1u : 2u) && length > longest) { longest = length; best = s; }
        }
        if (longest < 0) continue;
        if (best >= layer.shapeAttrs.size() || layer.shapeAttrs[best] >= layer.attrs.size()) throw DecodeError("label attributes");
        MeshLabel label;
        label.text = source.text; label.language = source.language;label.shield=source.shield;label.isShield=source.isShield;label.arrow=source.way!=0;
        const auto& attrs = layer.attrs[layer.shapeAttrs[best]];
        auto value = [&](std::uint32_t key, std::uint32_t fallback) {
            const auto* v = attrValue(attrs, key); return v ? *v : fallback;
        };
        if (floors) label.floor = best < floors->size() ? (*floors)[best] : 0;
        if (floors && !label.floor) continue;
        label.point = points ? 1 : 0;
        label.type = points ? value(6, 0) : 0;
        label.rank = value(10, 99); label.minZoom = value(85, 0);
        label.attrs = interner.of(withClient(attrs, ground));
        label.style = st.sheet->match(interner.list[label.attrs]);
        auto found = paths.find(best);
        if (found == paths.end()) {
            const auto& shape = layer.shapes[best];
            const std::size_t count = points ? 1 : shape.count;
            ShapeRange range{static_cast<std::uint32_t>(st.labelPoints.size()), 0};
            for (std::size_t p = 0; p < count; ++p) {
                const auto a = 2 * (std::size_t{shape.start} + (source.way == 2 ? count - 1 - p : p));
                if (!std::isfinite(layer.xy[a]) || !std::isfinite(layer.xy[a + 1])) throw DecodeError("nonfinite label point");
                const LabelPoint q{q16((layer.xy[a] - m.quant[2]) / m.quant[0]), q16((layer.xy[a + 1] - m.quant[3]) / m.quant[1])};
                if (range.count == 0 || q.x != st.labelPoints.back().x || q.y != st.labelPoints.back().y) {
                    st.labelPoints.push_back(q); ++range.count;
                }
            }
            found = paths.emplace(best, range).first;
        }
        label.path = found->second;
        if (label.path.count >= (points ? 1u : 2u)) st.labels.push_back(std::move(label));
    }
}

// Purpose: port the retained RoadLabelChains499f67a source, so block-sized name records have usable continuous paths.
// Invocation: finishMesh once on the tile worker. Contract: source1e-5 tile-unit endpoint tolerance, dot<=0 links,
// straightest continuation and1000-piece walk limit; as in that port, iOS's attribute/distance tie-break is not copied.
// Language/name groups retain their original attrs; identical chain descriptors share one packed point range.
// Verification: Actions shared-path/multilingual/cache checks plus connected/branched line fixture.
void stitchLabels(TileMesh& m,MeshStyle& st) {
    if(st.labels.empty())return;
    auto old=std::move(st.labelPoints);st.labelPoints.clear();std::vector<MeshLabel> labels;
    using Descriptor=std::vector<std::tuple<std::uint32_t,std::uint32_t,bool>>;
    std::map<Descriptor,ShapeRange> ranges;
    auto retain=[&](MeshLabel label,const Descriptor& descriptor){
        auto found=ranges.find(descriptor);
        if(found==ranges.end()){
            ShapeRange range{static_cast<std::uint32_t>(st.labelPoints.size()),0};
            for(const auto& part:descriptor){const auto first=std::get<0>(part),count=std::get<1>(part);const bool reverse=std::get<2>(part);
                for(std::uint32_t i=range.count?1u:0u;i<count;++i){st.labelPoints.push_back(old[first+(reverse?count-1-i:i)]);++range.count;}}
            found=ranges.emplace(descriptor,range).first;
        }
        label.path=found->second;labels.push_back(std::move(label));
    };
    std::map<std::pair<std::string,std::uint32_t>,std::vector<std::size_t>> groups;
    std::map<std::pair<std::uint32_t,std::uint32_t>,std::vector<std::size_t>> onPath;std::map<std::size_t,std::vector<std::size_t>> signs;
    for(std::size_t i=0;i<st.labels.size();++i){const auto& label=st.labels[i];
        if(label.point)retain(label,{{label.path.start,label.path.count,false}});
        else if(label.isShield)onPath[{label.path.start,label.path.count}].push_back(i);
        else if(label.arrow)groups[{"\x02"+std::to_string(label.attrs)+":"+std::to_string(label.minZoom)+"\n"+label.text,0}].push_back(i);
        else groups[{label.text,label.language}].push_back(i);}
    // Road signs: Apple's label of a road carries the signs of ALL its routes (UniLineLabelFeature::newShieldPart 0x1b68ed65c), so pieces are joined
    // where the whole set is the same, and the signs of one line end up next to each other with one path (label_gpu.cpp SignPlan).
    for(auto& [path,ids]:onPath){const auto name=[&](std::size_t i){return std::to_string(st.labels[i].shield)+"="+st.labels[i].text;};
        std::sort(ids.begin(),ids.end(),[&](std::size_t a,std::size_t b){return name(a)<name(b);});
        ids.erase(std::unique(ids.begin(),ids.end(),[&](std::size_t a,std::size_t b){return name(a)==name(b);}),ids.end());
        const auto& first=st.labels[ids.front()];
        std::string key="\x01"+std::to_string(first.attrs)+":"+std::to_string(first.minZoom);for(const auto i:ids)key+="\n"+name(i);
        groups[{key,0}].push_back(ids.front());signs[ids.front()]=ids;}
    for(const auto& group:groups){const auto& ids=group.second;const auto n=ids.size();const bool arrows=st.labels[ids.front()].arrow;
        std::vector<int> links(n*2,-1),cluster(n*2);std::vector<LabelPoint> ends;
        auto endpoint=[&](std::size_t e){const auto r=st.labels[ids[e/2]].path;return old[r.start+((e&1)?r.count-1:0)];};
        auto direction=[&](std::size_t e){const auto r=st.labels[ids[e/2]].path;const auto a=old[r.start+((e&1)?r.count-1:0)],b=old[r.start+((e&1)?r.count-2:1)];
            const float dx=(b.x-a.x)*m.quant[0],dy=(b.y-a.y)*m.quant[1],length=std::hypot(dx,dy);return std::array<float,2>{length>0?dx/length:0,length>0?dy/length:0};};
        for(std::size_t e=0;e<n*2;++e){const auto p=endpoint(e);std::size_t c=0;
            for(;c<ends.size();++c)if(std::abs(int(p.x)-ends[c].x)*m.quant[0]/32767.f<=1e-5f&&std::abs(int(p.y)-ends[c].y)*m.quant[1]/32767.f<=1e-5f)break;
            if(c==ends.size())ends.push_back(p);cluster[e]=static_cast<int>(c);}
        for(std::size_t c=0;c<ends.size();++c)for(std::size_t i=0;i<n*2;++i){if(cluster[i]!=static_cast<int>(c)||links[i]>=0)continue;const auto di=direction(i);
            int best=-1;float score=2;
            for(std::size_t j=i+1;j<n*2;++j){if(cluster[j]!=static_cast<int>(c)||links[j]>=0||j/2==i/2||(arrows&&((i^j)&1)==0))continue;const auto dj=direction(j);const float dot=di[0]*dj[0]+di[1]*dj[1];
                if(dot<=0&&dot<score){score=dot;best=static_cast<int>(j);}}
            if(best>=0){links[i]=best;links[best]=static_cast<int>(i);}}
        std::vector<bool> used(n);
        for(int pass=0;pass<2;++pass)for(std::size_t i=0;i<n;++i){if(used[i])continue;int end=-1;
            if(links[i*2]<0)end=static_cast<int>(i*2);else if(links[i*2+1]<0)end=static_cast<int>(i*2+1);else if(pass)end=static_cast<int>(i*2);
            if(end<0)continue;Descriptor descriptor;const auto owner=ids[std::size_t(end)/2];
            for(unsigned walked=0;end>=0&&!used[std::size_t(end)/2]&&walked<1000;++walked){const auto piece=std::size_t(end)/2;const bool reverse=(end&1)!=0;used[piece]=true;
                const auto r=st.labels[ids[piece]].path;descriptor.emplace_back(r.start,r.count,reverse);end=links[piece*2+(reverse?0:1)];}
            // One way lines are joined end to start only, so a walk that began at the far end is backwards as a whole.
            if(arrows&&std::get<2>(descriptor.front())){std::reverse(descriptor.begin(),descriptor.end());for(auto& part:descriptor)std::get<2>(part)=false;}
            if(const auto all=signs.find(owner);all!=signs.end())for(const auto i:all->second)retain(st.labels[i],descriptor);
            else retain(st.labels[owner],descriptor);
        }
    }
    st.labels=std::move(labels);
}

// Purpose: finish either source through one attribute/index owner. Invocation: both build-once builders.
// Contract: shared attrs span all feature kinds, one partition pass, no geometry work in styleMesh.
// Verification: CI mixed base plus oversized road and disk round-trip cases.
void finishMesh(TileMesh& m, std::shared_ptr<MeshStyle> st, Interner& interner) {
    stitchLabels(m,*st);
    st->attrs = std::move(interner.list);
    st->roadClass.assign(st->attrs.size(), 0);
    for (std::size_t a = 0; a < st->attrs.size(); ++a)
        for (const auto& kv : st->attrs[a]) if (kv.first == 1) { st->roadClass[a] = kv.second; break; }
    m.style = std::move(st);
    partitionMesh(m);
}
}  // namespace

// Purpose: retain triangle order and feature ranges while bounding each index domain.
// Invocation: both geometry builders, once before saving; never from styleMesh.
// Contract: no topology changes; only vertices shared across a 65536-vertex boundary
// are duplicated. Casing/fill share the same index list. Invalid topology is rejected.
// Verification: oversized rings/roads and repeated styling in the CI host check.
template<class Mesh> void partitionDomain(Mesh& m) {
    if (m.indices.size() % 3) throw style::StyleError("mesh: incomplete triangle");
    // The usual tile already fits one UInt16 domain; preserve its arrays without hashing or copying vertices.
    if (m.vertices.size() <= 65536) {
        for (auto i : m.indices) if (i >= m.vertices.size()) throw style::StyleError("mesh: vertex outside tile");
        m.chunks.clear();
        if (!m.indices.empty()) m.chunks.push_back({0, static_cast<std::uint32_t>(m.indices.size()), 0});
        return;
    }
    decltype(m.vertices) vertices;
    std::vector<std::int16_t> heights;   // TileMesh street-ground heights follow their vertex (2 per vertex)
    constexpr bool kHeights = std::is_same_v<Mesh, TileMesh>;
    std::unordered_map<std::uint32_t, std::uint32_t> local;
    m.chunks.clear();
    for (std::size_t i = 0; i < m.indices.size(); i += 3) {
        unsigned added = 0;
        for (unsigned j = 0; j < 3; ++j) {
            if (m.indices[i + j] >= m.vertices.size()) throw style::StyleError("mesh: vertex outside tile");
            if (!local.count(m.indices[i + j])) ++added;
        }
        if (m.chunks.empty() || local.size() + added > 65536) {
            local.clear();
            m.chunks.push_back({static_cast<std::uint32_t>(i), 0, static_cast<std::uint32_t>(vertices.size())});
        }
        for (unsigned j = 0; j < 3; ++j) {
            const auto original = m.indices[i + j];
            auto it = local.find(original);
            if (it == local.end()) {
                it = local.emplace(original, static_cast<std::uint32_t>(local.size())).first;
                vertices.push_back(m.vertices[original]);
                if constexpr (kHeights) if (!m.heights.empty())
                    heights.insert(heights.end(), m.heights.begin() + 2 * original, m.heights.begin() + 2 * original + 2);
            }
            m.indices[i + j] = it->second;
        }
        m.chunks.back().count += 3;
    }
    m.vertices = std::move(vertices);
    if constexpr (kHeights) if (!m.heights.empty()) m.heights = std::move(heights);
}
void partitionMesh(TileMesh& m) { partitionDomain(m); }
void partitionMesh(SolidMesh& m) { partitionDomain(m); }

void preparePieces(TileMesh& m) {
    if (m.style && (m.style->kind <= 2 || m.style->kind == 6 || m.style->kind >= 10)) {   // areas, roads and street detail: styleMesh goes by style, attributes, material and stripes alone
        const auto& s = *m.style; const auto& f = s.features;
        const auto alike = [&](std::size_t a, std::size_t b) {
            return f[a].style == f[b].style && f[a].attrs == f[b].attrs && f[a].floor == f[b].floor && !f[a].rings == !f[b].rings && f[a].firstIndex + f[a].indexCount == f[b].firstIndex &&
                (s.materials.empty() || (std::max(a, b) < s.materials.size() && s.materials[a] == s.materials[b])) &&
                (s.stripes.empty() || (std::max(a, b) < s.stripes.size() && s.stripes[a] == s.stripes[b])); };
        for (std::size_t i = 0, j; i < f.size(); i = j) {
            for (j = i + 1; j < f.size() && alike(j - 1, j); ++j) {}
            PieceBlocks::sort(m, f[i].firstIndex, f[j - 1].firstIndex + f[j - 1].indexCount);
        }
    }
    m.blocks.build(m);
}

// Purpose: source13 anchors/captions/attributes without per-POI tile vertex/index buffers.
// Invocation: core local worker once per source identity, or Actions real fixture. Contract: shared source paths,
// same LBL2 transaction/interner/quantization as names; the process text/artwork caches own display pixels.
// Verification: content_check roundtrip and real tour POI draw gate; geometry never rebuilds on zoom.
TileMesh buildPointMesh(const VectorTile& points,std::shared_ptr<const style::Sheet> sheet) {
    TileMesh m;auto st=newStyle(4,sheet);Interner interner;setQuant(m,points.points.xy);
    appendLabels(m,*st,points.points,points.placeLabels,true,interner);
    m.featuresIn=static_cast<std::uint32_t>(points.points.shapes.size());finishMesh(m,std::move(st),interner);return m;
}

namespace {
// Purpose: area triangles that stay right on the bent globe (owner phone build 3: blue inside South America, straight beige
// wedges, a beige equator seam; GLOBE_SPEC "00:40 phone build 3"). The old ring fans + stencil winding broke wherever the
// globe's horizon cut sliced a fan triangle, and long ring edges stayed straight chords across the curved surface.
// iOS VectorKit 24B156 fills areas with indexed ear-clipped triangles (addFillForSection 0x1b75c7254 ->
// md::Triangulator<float>::triangulate 0x1b733721c -> geo::Triangulator::earclipPolygon 0x1b6b666d8), no stencil fans.
// OURS: the feature's rings are first cut on a fillGrid(z) x fillGrid(z) tile grid (Sutherland-Hodgman; one crossing point is
// computed per edge and given to both sides, so neighbouring cells share vertices), then each cell is triangulated with
// libtess2 NONZERO (the old fill rule). Host replay on the phone's real z1 tiles: this "Pre64" removes the wedges, the
// South America leak and the equator seam. Invocation: buildAreaMesh per feature. Contract: appends vertices (zero
// normals) and indices to m; flat and globe draw the same triangles. Verification: Codex real-tile gate, phone captures.
// Grid size per tile level (item 10 "grid cost", 2026-12-17): MapLibre's globe fill granularity, read from
// maplibre-gl-js main src/geo/projection/vertical_perspective_projection.ts (fill = SubdivisionGranularityExpression(128, 2))
// and subdivision_granularity_settings.ts getGranularityForZoomLevel = max(floor(128 / 2^z), 2, 1): z1 keeps the
// verified 64 cells, deeper tiles (small on the globe, flat on the map) get 32, 16, ... down to 2 instead of 64 each.
int fillGrid(int tileZ) { return std::max(128 >> std::clamp(tileZ, 0, 7), 2); }
using FillRing = std::vector<float>;   // x,y pairs, tile units
void clipRing(const FillRing& in, int axis, float v, FillRing& lo, FillRing& hi) {
    lo.clear(); hi.clear();
    const std::size_t n = in.size() / 2;
    for (std::size_t i = 0; i < n; ++i) {
        const float* a = &in[2 * i];
        const float* b = &in[2 * ((i + 1) % n)];
        const float da = a[axis] - v, db = b[axis] - v;
        if (da <= 0) lo.insert(lo.end(), a, a + 2);
        if (da >= 0) hi.insert(hi.end(), a, a + 2);
        if ((da < 0 && db > 0) || (da > 0 && db < 0)) {
            const float t = da / (da - db);
            float p[2] = {a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1])};
            p[axis] = v;   // exactly on the grid line for both sides
            lo.insert(lo.end(), p, p + 2);
            hi.insert(hi.end(), p, p + 2);
        }
    }
    if (lo.size() < 6) lo.clear();
    if (hi.size() < 6) hi.clear();
}
// Cells [cx0,cx1) x [cy0,cy1) in grid units; halves along the longer side until one cell, then triangulates.
void fillCells(TileMesh& m, std::vector<FillRing>& rings, int cx0, int cy0, int cx1, int cy1,
               std::vector<float>& xy, std::vector<std::uint32_t>& tri, int grid) {
    if (rings.empty()) return;
    if (cx1 - cx0 <= 1 && cy1 - cy0 <= 1) {
        tessellateNonzero(rings, xy, tri);
        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        for (std::size_t i = 0; i + 1 < xy.size(); i += 2) pushVertex(m, xy[i], xy[i + 1], 0, 0);
        for (const auto t : tri) m.indices.push_back(base + t);
        return;
    }
    const int axis = (cx1 - cx0) >= (cy1 - cy0) ? 0 : 1;
    const int mid = axis == 0 ? cx0 + (cx1 - cx0) / 2 : cy0 + (cy1 - cy0) / 2;
    const float v = static_cast<float>(mid) / grid;
    std::vector<FillRing> lo, hi;
    FillRing a, b;
    for (const auto& r : rings) {
        clipRing(r, axis, v, a, b);
        if (!a.empty()) lo.push_back(a);
        if (!b.empty()) hi.push_back(b);
    }
    rings.clear();
    rings.shrink_to_fit();
    if (axis == 0) { fillCells(m, lo, cx0, cy0, mid, cy1, xy, tri, grid); fillCells(m, hi, mid, cy0, cx1, cy1, xy, tri, grid); }
    else { fillCells(m, lo, cx0, cy0, cx1, mid, xy, tri, grid); fillCells(m, hi, cx0, mid, cx1, cy1, xy, tri, grid); }
}
void appendGridFill(TileMesh& m, std::vector<FillRing> rings, int grid) {
    if (rings.empty()) return;
    float minX = rings[0][0], maxX = minX, minY = rings[0][1], maxY = minY;
    for (const auto& r : rings) for (std::size_t i = 0; i + 1 < r.size(); i += 2) {
        minX = std::min(minX, r[i]); maxX = std::max(maxX, r[i]); minY = std::min(minY, r[i + 1]); maxY = std::max(maxY, r[i + 1]);
    }
    const int cx0 = static_cast<int>(std::floor(minX * grid)), cy0 = static_cast<int>(std::floor(minY * grid));
    const int cx1 = std::max(cx0 + 1, static_cast<int>(std::ceil(maxX * grid)));
    const int cy1 = std::max(cy0 + 1, static_cast<int>(std::ceil(maxY * grid)));
    std::vector<float> xy;
    std::vector<std::uint32_t> tri;
    fillCells(m, rings, cx0, cy0, cx1, cy1, xy, tri, grid);
}
}  // namespace

// Purpose: retain all matched style-1 area and line content in one immutable tile allocation.
// Invocation: core local worker and legacy scene host adapter. Contract: shared quantization and interner, cover quad
// remains indices 0..5; positive rings identify areas, zero rings identify lines. Polygon evidence stays separate.
// Verification: CI mixed-content/oversized/disk fixture; real-tile content is visible in the existing tour captures.
TileMesh buildAreaMesh(const VectorTile& base, std::shared_ptr<const style::Sheet> sheet, int orderZoom) {
    TileMesh m;
    auto st = newStyle(0, sheet);
    const ShapeLayer& layer = base.polygons;
    setQuant(m, layer.xy, base.lines.xy, base.points.xy);
    // Cover quad = the tile square: vertices 0..3, indices 0..5 (the Cover batch of every area).
    const float quad[8] = {0, 0, 1, 0, 1, 1, 0, 1};
    for (int i = 0; i < 4; ++i) pushVertex(m, quad[2 * i], quad[2 * i + 1], 0, 0);
    m.indices = {0, 1, 2, 0, 2, 3};
    const auto shapes = shapesByFeature(layer);
    Interner interner;
    for (const auto& c : candidates(layer, shapes, *sheet, orderZoom, interner, m)) {
        MeshFeature f;
        f.firstIndex = static_cast<std::uint32_t>(m.indices.size());
        f.style = c.style; f.attrs = c.attrs; f.source = c.feature;
        std::vector<std::vector<float>> rings;   // this feature's rings (x,y tile units), filled together NONZERO
        for (const auto s : shapes[c.feature]) {
            const auto& r = layer.shapes[s];
            if (r.count < 3) continue;
            const float* p = layer.xy.data() + 2 * std::size_t{r.start};
            std::vector<float> ring;
            ring.reserve(2 * std::size_t{r.count});
            for (std::uint32_t i = 0; i < r.count; ++i)
                if (std::isfinite(p[2 * i]) && std::isfinite(p[2 * i + 1])) { ring.push_back(p[2 * i]); ring.push_back(p[2 * i + 1]); }
            if (ring.size() >= 6) rings.push_back(std::move(ring));
            ++f.rings; ++m.rings;
        }
        appendGridFill(m, std::move(rings), fillGrid(orderZoom));
        f.indexCount = static_cast<std::uint32_t>(m.indices.size()) - f.firstIndex;
        if (f.indexCount) st->features.push_back(f);
    }
    TileMesh lineEvidence;
    appendRoadGeometry(m, *st, base.lines, *sheet, orderZoom, interner, lineEvidence);
    m.baseLineFeatures = lineEvidence.featuresIn;
    m.baseLineUnmatched = lineEvidence.unmatched;
    m.unmatchedBaseLines = std::move(lineEvidence.unmatchedAttrs);
    appendLabels(m, *st, base.lines, base.roadLabels, false, interner);
    appendLabels(m, *st, base.points, base.placeLabels, true, interner);
    finishMesh(m, std::move(st), interner);
    return m;
}

namespace {
// One line (xy pairs, pz = metres per point or null) as two vertices per point with miter joins; repeated points are dropped.
// Transit only: offset = points to the right per point (needs pz), ends = cut direction at the start and the end (0, 0 = square).
// Lane lines only: along = distance per point (needs pz, pushAlong).
void appendStroke(TileMesh& m, const float* p, const float* pz, std::uint32_t count, std::vector<float>& pts, std::vector<float>& nrm,
                  std::vector<float>& zs, const float* offset = nullptr, const float* ends = nullptr, const float* along = nullptr) {
    pts.clear(); zs.clear();
    std::vector<float> side, run;
    for (std::uint32_t i = 0; i < count; ++i) {   // drop repeated points (zero-length segments)
        if (pts.size() >= 2 && pts[pts.size() - 2] == p[2 * i] && pts.back() == p[2 * i + 1]) continue;
        pts.push_back(p[2 * i]); pts.push_back(p[2 * i + 1]);
        if (pz) zs.push_back(pz[i]);
        if (offset) side.push_back(offset[i]);
        if (along) run.push_back(along[i]);
    }
    const std::size_t n = pts.size() / 2;
    if (n < 2) return;
    nrm.assign(2 * (n - 1), 0.f);   // left normal of each segment
    for (std::size_t i = 0; i + 1 < n; ++i) {
        const float dx = pts[2 * i + 2] - pts[2 * i], dy = pts[2 * i + 3] - pts[2 * i + 1];
        const float len = std::sqrt(dx * dx + dy * dy);
        nrm[2 * i] = len > 0 ? -dy / len : 0; nrm[2 * i + 1] = len > 0 ? dx / len : 0;
    }
    const auto first = static_cast<std::uint32_t>(m.vertices.size());
    for (std::size_t i = 0; i < n; ++i) {
        float mx, my;
        if (i == 0) { mx = nrm[0]; my = nrm[1]; }
        else if (i + 1 == n) { mx = nrm[2 * i - 2]; my = nrm[2 * i - 1]; }
        else {
            // Miter: bisector of the two segment normals, lengthened so the stroke keeps its width; limit 2.
            const float ax = nrm[2 * i - 2], ay = nrm[2 * i - 1], bx = nrm[2 * i], by = nrm[2 * i + 1];
            const float sx = ax + bx, sy = ay + by, sl = std::sqrt(sx * sx + sy * sy);
            if (sl < 1e-4f) { mx = bx; my = by; }   // hairpin: no usable bisector
            else {
                const float ux = sx / sl, uy = sy / sl, d = std::max(ux * bx + uy * by, 0.5f);
                mx = ux / d; my = uy / d;
            }
        }
        if (const float* e = !ends ? nullptr : i == 0 ? ends : i + 1 == n ? ends + 2 : nullptr; e && (e[0] != 0 || e[1] != 0)) {
            const float shorter = std::min(1.f, 2 / std::hypot(e[0], e[1]));   // stored length <= 2 (iOS: 4)
            mx = e[0] * shorter; my = e[1] * shorter;
        }
        const float o = offset ? side[i] : 0;   // + = right: the left vertex moves in, the right one out
        pushVertex(m, pts[2 * i], pts[2 * i + 1], mx, my);
        if (along) pushAlong(m, zs[i], run[i], 1);
        else if (pz) pushHeight(m, zs[i], -o);
        pushVertex(m, pts[2 * i], pts[2 * i + 1], -mx, -my);
        if (along) pushAlong(m, zs[i], run[i], -1);
        else if (pz) pushHeight(m, zs[i], o);
    }
    for (std::uint32_t i = 0; i + 1 < n; ++i) {
        const std::uint32_t a = first + 2 * i;   // a = left, a+1 = right, a+2 / a+3 = next point
        for (const std::uint32_t k : {a, a + 1, a + 2, a + 2, a + 1, a + 3}) m.indices.push_back(k);
        ++m.segments;
    }
}
// Purpose: share the existing compact two-vertices-per-point stroke builder between styles 1 and 20.
// Invocation: buildAreaMesh/buildRoadMesh once per source generation. Contract: caller fixes quantization first;
// casing/fill reuse the same topology, zero-length points and miter rules are unchanged. No uploads or zoom rebuilds.
// Verification: mesh_check compares immutable triangles and mixed-kind disk reloads on Actions.
void appendRoadGeometry(TileMesh& m, MeshStyle& st, const ShapeLayer& layer, const style::Sheet& sheet,
                        int orderZoom, Interner& interner, TileMesh& evidence,
                        std::uint32_t ground, std::uint32_t requireKey, std::uint32_t excludeKey, const std::vector<float>* along) {
    const auto shapes = shapesByFeature(layer);
    // zs: per-point street-ground metres when layer.z is given (style-58 lanes, style-66 roads) AND the builder set
    // m.heightMetres (detail / DaVinci roads); the base and style-20 road builders keep no heights.
    std::vector<float> pts, nrm, zs;
    const bool withHeights = !layer.z.empty() && m.heightMetres > 0;
    for (const auto& c : candidates(layer, shapes, sheet, orderZoom, interner, evidence, ground, requireKey, excludeKey, along && &m == &evidence && st.kind == 2)) {
        MeshFeature f;
        f.firstIndex = static_cast<std::uint32_t>(m.indices.size());
        f.style = c.style; f.attrs = c.attrs; f.source = c.feature;
        for (const auto s : shapes[c.feature]) {
            const auto& r = layer.shapes[s];
            const float* p = layer.xy.data() + 2 * std::size_t{r.start};
            const float* pz = withHeights ? layer.z.data() + r.start : nullptr;
            appendStroke(m, p, pz, r.count, pts, nrm, zs, nullptr, nullptr, along && pz ? along->data() + r.start : nullptr);
        }
        f.indexCount = static_cast<std::uint32_t>(m.indices.size()) - f.firstIndex;
        if (f.indexCount) st.features.push_back(f);
    }
}
}  // namespace

namespace {
// Distance of every point along its line, 0..1 = 0..kAlongTiles tile widths (pushAlong), for dashes.
std::vector<float> distances(const ShapeLayer& lines) {
    std::vector<float> along(lines.xy.size() / 2, 0.f);
    for (const auto& s : lines.shapes) {
        double run = 0;
        for (std::uint32_t i = 1; i < s.count; ++i) {
            const float* p = lines.xy.data() + 2 * (std::size_t{s.start} + i);
            run += std::hypot(double(p[0]) - p[-2], double(p[1]) - p[-1]);
            along[s.start + i] = static_cast<float>(run / kAlongTiles);
        }
    }
    return along;
}
constexpr std::uint32_t kBorderKey = 2;   // attribute of country and state borders
bool hasBorder(const std::vector<style::Attrs>& lists) {
    for (const auto& a : lists) for (const auto& kv : a) if (kv.first == kBorderKey) return true;
    return false;
}
}  // namespace

TileMesh buildIndoorMesh(const VectorTile& tile, std::shared_ptr<const style::Sheet> sheet, int orderZoom, std::vector<IndoorFloor> floors,
                         const std::vector<std::uint32_t>& shapeFloor, const std::vector<std::uint32_t>& pointFloor, std::shared_ptr<const void> places) {
    TileMesh m;
    auto st = newStyle(10, sheet);
    Interner interner;
    const ShapeLayer& layer = tile.polygons;
    setQuant(m, layer.xy, tile.points.xy);
    const auto shapes = shapesByFeature(layer);
    struct Part { std::uint32_t floor; int style; std::uint32_t attrs, feature; };
    std::vector<Part> parts;
    for (std::uint32_t f = 1; f < layer.attrs.size(); ++f) {
        const auto floor = f - 1 < shapeFloor.size() ? shapeFloor[f - 1] : 0;
        if (!floor || floor > floors.size() || shapes[f].empty()) continue;
        ++m.featuresIn;
        auto attrs = withClient(layer.attrs[f]);
        setAttr(attrs, {65550, 0});   // state of the building; without it the stylesheet has no rooms
        const int s = sheet->match(attrs);
        if (s < 0) { ++m.unmatched; m.unmatchedAttrs.push_back(attrText(layer.attrs[f])); continue; }
        parts.push_back({floor, s, interner.of(std::move(attrs)), f});
    }
    const auto look = [](const Part& p) { return std::tie(p.floor, p.style, p.attrs); };
    std::stable_sort(parts.begin(), parts.end(), [&](const Part& a, const Part& b) { return look(a) < look(b); });
    std::vector<float> pts, nrm, zs;
    for (std::size_t i = 0, end; i < parts.size(); i = end) {   // all areas of one look, then their outlines: two draws
        for (end = i + 1; end < parts.size() && look(parts[end]) == look(parts[i]); ++end) {}
        for (const bool area : {true, false}) {
            MeshFeature f;
            f.firstIndex = static_cast<std::uint32_t>(m.indices.size());
            f.style = parts[i].style; f.attrs = parts[i].attrs; f.floor = parts[i].floor; f.source = parts[i].feature;
            for (std::size_t p = i; p < end; ++p) {
                std::vector<std::vector<float>> rings;
                for (const auto s : shapes[parts[p].feature]) {
                    const auto& r = layer.shapes[s];
                    const float* xy = layer.xy.data() + 2 * std::size_t{r.start};
                    std::vector<float> ring;
                    for (std::uint32_t k = 0; k < r.count; ++k) if (std::isfinite(xy[2 * k]) && std::isfinite(xy[2 * k + 1])) { ring.push_back(xy[2 * k]); ring.push_back(xy[2 * k + 1]); }
                    if (ring.size() < 6) continue;
                    if (area) { rings.push_back(std::move(ring)); ++f.rings; ++m.rings; continue; }
                    ring.push_back(ring[0]); ring.push_back(ring[1]);   // all the way round
                    appendStroke(m, ring.data(), nullptr, static_cast<std::uint32_t>(ring.size() / 2), pts, nrm, zs);
                }
                if (area) appendGridFill(m, std::move(rings), fillGrid(orderZoom));
            }
            f.indexCount = static_cast<std::uint32_t>(m.indices.size()) - f.firstIndex;
            if (f.indexCount) st->features.push_back(f);
        }
    }
    appendLabels(m, *st, tile.points, tile.placeLabels, true, interner, 0, &pointFloor);
    st->floors = std::move(floors);
    st->places = std::move(places);
    finishMesh(m, std::move(st), interner);
    return m;
}

TileMesh buildHeightMesh(const VectorTile& lines, std::shared_ptr<const style::Sheet> sheet, int orderZoom) {
    TileMesh m;
    auto st = newStyle(11, sheet);
    setQuant(m, lines.lines.xy);
    Interner interner;
    appendRoadGeometry(m, *st, lines.lines, *sheet, orderZoom, interner, m);
    appendLabels(m, *st, lines.lines, lines.roadLabels, false, interner);
    finishMesh(m, std::move(st), interner);
    return m;
}
TileMesh buildRoadMesh(const VectorTile& roads, std::shared_ptr<const style::Sheet> sheet, int orderZoom) {
    TileMesh m;
    auto st = newStyle(1, sheet);
    setQuant(m, roads.lines.xy);
    Interner interner;
    // A tile with a border keeps the distance along its lines (in the height numbers, all heights 0): Apple's borders are long-short-dot dashes.
    bool border = false;
    for (const auto& a : roads.lines.attrs) border = border || attrValue(a, kBorderKey);
    if (border) {
        ShapeLayer lines = roads.lines;
        lines.z.assign(lines.xy.size() / 2, 0.f);
        m.heightMetres = 1;
        st->measured = true;
        const auto along = distances(lines);
        appendRoadGeometry(m, *st, lines, *sheet, orderZoom, interner, m, 0, 0, 0, &along);
        if (m.heights.size() != 2 * m.vertices.size()) throw style::StyleError("roads: distance per vertex");
    } else appendRoadGeometry(m, *st, roads.lines, *sheet, orderZoom, interner, m);
    appendLabels(m, *st, roads.lines, roads.roadLabels, false, interner);
    appendLabels(m, *st, roads.lines, roads.oneWays, false, interner);
    finishMesh(m, std::move(st), interner);
    return m;
}

TileMesh buildStrokeMesh(std::uint8_t kind, std::shared_ptr<const style::Sheet> sheet, const std::vector<float>& xy, const std::vector<float>& z,
                         const std::vector<StrokeRun>& runs) {
    TileMesh m;
    auto st = newStyle(kind, std::move(sheet));
    setQuant(m, xy);
    float maxMetres = 0;
    for (float v : z) maxMetres = std::max(maxMetres, std::abs(v));
    if (!std::isfinite(maxMetres) || maxMetres > 1e5f || (!z.empty() && z.size() * 2 != xy.size())) throw style::StyleError("strokes: invalid height");
    if (!z.empty()) m.heightMetres = std::max(1.f, maxMetres);
    Interner interner;
    std::vector<float> pts, nrm, zs;
    for (const auto& run : runs) {
        MeshFeature f;
        f.firstIndex = static_cast<std::uint32_t>(m.indices.size());
        f.attrs = interner.of(run.attrs); f.source = m.featuresIn++;
        for (const auto& r : run.shapes)
            appendStroke(m, xy.data() + 2 * std::size_t{r.start}, z.empty() ? nullptr : z.data() + r.start, r.count, pts, nrm, zs);
        f.indexCount = static_cast<std::uint32_t>(m.indices.size()) - f.firstIndex;
        if (f.indexCount) st->features.push_back(f);
    }
    finishMesh(m, std::move(st), interner);
    return m;
}

TileMesh buildOffsetStrokeMesh(std::uint8_t kind, std::shared_ptr<const style::Sheet> sheet, const std::vector<float>& xy, const std::vector<float>& z,
                               const std::vector<float>& offset, const std::vector<OffsetRun>& runs) {
    TileMesh m;
    auto st = newStyle(kind, std::move(sheet));
    setQuant(m, xy);
    float maxMetres = 0;
    for (float v : z) maxMetres = std::max(maxMetres, std::abs(v));
    if (!std::isfinite(maxMetres) || maxMetres > 1e5f || z.size() * 2 != xy.size() || offset.size() != z.size()) throw style::StyleError("offset strokes: invalid input");
    m.heightMetres = std::max(1.f, maxMetres);   // always there: the offset travels with the height
    Interner interner;
    std::vector<float> pts, nrm, zs;
    for (const auto& run : runs) {
        MeshFeature f;
        f.firstIndex = static_cast<std::uint32_t>(m.indices.size());
        f.attrs = interner.of(run.attrs); f.source = m.featuresIn++;
        for (const auto& s : run.strips)
            appendStroke(m, xy.data() + 2 * std::size_t{s.start}, z.data() + s.start, s.count, pts, nrm, zs, offset.data() + s.start, s.ends);
        f.indexCount = static_cast<std::uint32_t>(m.indices.size()) - f.firstIndex;
        if (f.indexCount) st->features.push_back(f);
    }
    finishMesh(m, std::move(st), interner);
    return m;
}

// Globe latitude lines (owner 2026-12-17 open list item 7; iOS stop frame shows a solid Equator and dashed tropic / polar
// circles). Source = Apple style-66 tiles (DaVinci centre-line roads, World 0x1b688ab64 style 66 -> resource 0x1e),
// chapter 31 features {5:1, 161:GeographicLineType} (2 PolarCircle, 3 TropicCircle, 4 Equator; gss::to_string 0x1b761a350).
// Their styles (6708/6712/6716) match only with client GroundMode 1 (DaVinci), so they are matched with ground 1; the
// tile's other lines (borders, key 2) are dropped: style 20 already draws borders. Same stroke geometry as roads.
TileMesh buildGeoLineMesh(const VectorTile& lines, std::shared_ptr<const style::Sheet> sheet, int orderZoom) {
    TileMesh m;
    auto st = newStyle(1, sheet);
    setQuant(m, lines.lines.xy);
    Interner interner;
    appendRoadGeometry(m, *st, lines.lines, *sheet, orderZoom, interner, m, 1, 161);
    finishMesh(m, std::move(st), interner);
    return m;
}

// iOS raised roads (terrain-on step 2, owner 2026-12-20 "You need to add raised roas too"). In DaVinci mode iOS drops the
// legacy road layers (styles 1/20) and draws DaVinciCenterLineRoadsRenderLayer from style-66 tiles (Codex cx-roadlines2,
// resolveMode 0x1b65a2f68; JOURNAL 212-220) with client GroundMode 65617 = 1; each point carries its height (tag-20 tail,
// vertex_pool), drawn as z = (elevation + bias) * G * T * W (DaVinci elevatedStroke). Host probe 2026-12-20: the style-66
// tile 14/4825/6157 has the style-20 tile's road classes and all 203 road labels, every point with a height; only the 12
// style-20 features with key 160 are absent. The globe latitude lines (key 161) stay in buildGeoLineMesh. Kind 6 keeps
// TileMesh::heights (2 SNORM16 per vertex, 0 where a shape has no heights) on disk like detail.
TileMesh buildDaVinciRoadMesh(const VectorTile& roads, std::shared_ptr<const style::Sheet> sheet, int orderZoom) {
    TileMesh m;
    auto st = newStyle(6, sheet);
    setQuant(m, roads.lines.xy);
    float maxMetres = 0;
    for (float z : roads.lines.z) maxMetres = std::max(maxMetres, std::abs(z));
    if (!std::isfinite(maxMetres) || maxMetres > 1e5f) throw style::StyleError("droads: invalid height");
    m.heightMetres = std::max(1.f, maxMetres);
    Interner interner;
    // Railway ties need the distance along each line; it travels with the height, so a tile without heights gets zeros.
    ShapeLayer flat;
    if (roads.lines.z.empty()) { flat = roads.lines; flat.z.assign(flat.xy.size() / 2, 0.f); }
    const ShapeLayer& lines = roads.lines.z.empty() ? flat : roads.lines;
    st->measured = true;
    const auto along = distances(lines);
    appendRoadGeometry(m, *st, lines, *sheet, orderZoom, interner, m, 1, 0, 161, &along);
    if (m.heights.empty()) m.heights.assign(2 * m.vertices.size(), 0);   // tile without a height tail: flat
    if (m.heights.size() != 2 * m.vertices.size()) throw style::StyleError("droads: height per vertex");
    // Item 15 of the 2026-12-21 list (owner: street name colour): the labels use GroundMode 1 like the lines. With 0, FLUSHING AVE
    // matched style 9988 (z18 #999793 on a white halo); with 1 it matches 10014 (z18 #f0f0f0 on #5c6466), the iOS z19/z20
    // look (sim run 50787579888 parkslope_z20 "6TH AVE": fill ~#F7F6F5, halo ~#6A7072). Probe: tmp/streetname/probe.
    appendLabels(m, *st, roads.lines, roads.roadLabels, false, interner, 1);
    finishMesh(m, std::move(st), interner);
    return m;
}

// Purpose: port the old flat map's street beds, sidewalks, lane paint and mapped crosswalks into retained compact tiles.
// Invocation: style-58 local worker, using dv3d::read_surface_meshes without a Java wire/expanded GPU stream.
// Contract: XY is the flat-map projection of the source; elevations are not claimed as rendered here. Source triangles
// keep material boundaries/order, meshoptimizer merges only identical packed vertices, and the shared stroke builder
// keeps two vertices per lane point. Source stripe mappings and ground-metre widths survive disk reload/restyling.
// Verification: Actions synthetic/real detail checks; tour content counts and screenshots cover the rendering path.
TileMesh buildDetailMesh(const std::vector<iosmaps::SurfaceMesh>& surfaces, std::shared_ptr<const style::Sheet> sheet,
                         int orderZoom, double tileMetres, std::shared_ptr<const ElevationRaster> elevation,
                         std::uint32_t ground) {
    if (!std::isfinite(tileMetres) || tileMetres <= 0) throw style::StyleError("detail: invalid metre scale");
    TileMesh m;
    auto st = newStyle(2, sheet);
    st->tileMetres = static_cast<float>(tileMetres);
    ShapeLayer lanes;
    lanes.attrs.emplace_back();
    std::vector<std::uint64_t> laneMaterial(1);   // per entry of lanes.attrs: Apple's material and the length of the line mesh in tile units
    std::vector<float> laneLength(1), laneAlong;  // laneAlong: per point, 0..1 of that length
    std::vector<float> positions;
    for (const auto& s : surfaces) {
        if (s.triangles.size() % 6) throw style::StyleError("detail: incomplete triangle");
        positions.insert(positions.end(), s.triangles.begin(), s.triangles.end());
        for (const auto& line : s.lines) {
            if (line.size() % 2) throw style::StyleError("detail: incomplete lane point");
            positions.insert(positions.end(), line.begin(), line.end());
        }
    }
    for (float v : positions) if (!std::isfinite(v)) throw style::StyleError("detail: nonfinite position");
    setQuant(m, positions);
    positions.clear(); positions.shrink_to_fit();
    // iOS terrain-on (owner 2026-12-20): street ground keeps its source height. Metres = local Z * z_div (dv3d.hpp), the same
    // absolute datum as style-73 building Z (Codex verify_building_datum 2026-12-05). One SNORM scale per tile.
    float maxMetres = 0;
    for (const auto& s : surfaces) {
        for (float z : s.triangle_z) maxMetres = std::max(maxMetres, std::abs(z * s.z_div));
        for (const auto& lineZ : s.line_z) for (float z : lineZ) maxMetres = std::max(maxMetres, std::abs(z * s.z_div));
    }
    if (!std::isfinite(maxMetres) || maxMetres > 1e5f) throw style::StyleError("detail: invalid height");
    m.heightMetres = std::max(1.f, maxMetres);
    Interner interner;
    for (std::size_t source = 0; source < surfaces.size(); ++source) {
        const auto& s = surfaces[source];
        // Apple's material list is not required to be sorted; the stylesheet owner requires unique sorted keys.
        const std::map<std::uint32_t, std::uint32_t> ordered(s.attributes.begin(), s.attributes.end());
        const AttrList attrs(ordered.begin(), ordered.end());
        const auto material = attrValue(attrs, 100);
        const bool crosswalk = material && *material == 11;
        if (!s.lines.empty()) {
            lanes.attrs.push_back(attrs);
            // Dashes: VectorKit BuildRibbons (0x1b68c7834) starts at 0 for each line mesh, adds the straight 3D length from point to point and
            // carries on over the gaps between its lines. (It keeps that number as a 16-bit float; ours is finer.)
            const auto firstPoint = laneAlong.size();
            double run = 0;
            for (std::size_t j = 0; j < s.lines.size(); ++j) {
                const auto& line = s.lines[j];
                lanes.shapes.push_back({static_cast<std::uint32_t>(lanes.xy.size() / 2), static_cast<std::uint32_t>(line.size() / 2)});
                lanes.shapeAttrs.push_back(static_cast<std::uint32_t>(lanes.attrs.size() - 1));
                lanes.xy.insert(lanes.xy.end(), line.begin(), line.end());
                const bool hasZ = j < s.line_z.size() && s.line_z[j].size() * 2 == line.size();
                for (std::size_t k = 0; k < line.size() / 2; ++k) {
                    lanes.z.push_back(hasZ ? s.line_z[j][k] * s.z_div : 0.f);
                    if (k) run += std::hypot(double(line[2 * k]) - line[2 * k - 2], double(line[2 * k + 1]) - line[2 * k - 1],
                                             hasZ ? double(s.line_z[j][k]) - s.line_z[j][k - 1] : 0.);
                    laneAlong.push_back(static_cast<float>(run));
                }
            }
            if (run > 0) for (auto k = firstPoint; k < laneAlong.size(); ++k) laneAlong[k] = static_cast<float>(laneAlong[k] / run);
            laneMaterial.push_back(s.material_id); laneLength.push_back(static_cast<float>(run));
        }
        if (s.triangles.empty()) continue;
        ++m.featuresIn;
        // Item 16: iOS DaVinciBaseMapEngineMode::didBecomeActive 0x1b6a6b5f4 sets GroundMode 1 for every style query
        // (StyleLogic::setGroundMode 0x1b675cacc); e.g. Vondelpark park land cover GM0 style 7741 #bce2a1 -> GM1 7751 #9cdb6e.
        auto client = withClient(attrs, ground);
        int matched = sheet->match(client);
        auto ownMaterial = s.material_id;
        // Lakes and rivers (kind 21) name a depth-shaded material and no rule of the sheet fits them: they take iOS's own flat water look
        // (waterFeatureAttributes 0x1b6ca6e80 = {3,18},{5,2}), the same blue as the base map, on their own height (owner 2026-12-25).
        if (matched < 0 && material && *material == 21) {
            client = withClient(AttrList{{3, 18}, {5, 2}, {100, 21}}, ground);
            matched = sheet->match(client);
            ownMaterial = 0;
        }
        // Without a rule an area is still drawn from its own Apple material (style -1). Kind 24 is a sheet over the whole tile, hidden in Apple's file.
        if (matched < 0 && !crosswalk && (ownMaterial < 256 || (material && *material == 24))) { ++m.unmatched; m.unmatchedAttrs.push_back(attrText(attrs)); continue; }
        MeshFeature f;
        f.firstIndex = static_cast<std::uint32_t>(m.indices.size());
        f.style = matched; f.attrs = interner.of(std::move(client)); f.source = static_cast<std::uint32_t>(source);
        f.rings = static_cast<std::uint32_t>(s.triangles.size() / 6);
        const bool hasZ = s.triangle_z.size() * 2 == s.triangles.size();
        // The second height number of an area = its light in 3D minus 1 (street_light.hpp), in steps of 1/256 so equal corners stay one vertex.
        const auto light = street_light::corners(s.triangles, s.triangle_z, s.z_div / (40075016.686 / std::exp2(orderZoom)));
        for (std::size_t i = 0; i < s.triangles.size(); i += 2) {
            m.indices.push_back(static_cast<std::uint32_t>(m.vertices.size()));
            pushVertex(m, s.triangles[i], s.triangles[i + 1], 0, 0);
            m.heights.push_back(q16((hasZ ? s.triangle_z[i / 2] * s.z_div : 0.f) / m.heightMetres));
            m.heights.push_back(q16(std::round((light[i / 2] - 1) * 256) / 256));
        }
        f.indexCount = static_cast<std::uint32_t>(m.indices.size()) - f.firstIndex;
        st->features.push_back(f);
        st->materials.push_back(ownMaterial);
        std::array<float, 4> stripe{};
        if (s.has_mapping) {   // crosswalks and painted marks: where the material's stripe picture repeats
            for (float v : s.mapping) if (!std::isfinite(v)) throw style::StyleError("detail: nonfinite mapping");
            const double length = double(s.mapping[2]) * s.mapping[2] + double(s.mapping[3]) * s.mapping[3];
            if (length > 0) {
                stripe[0] = static_cast<float>(s.mapping[2] / length);
                stripe[1] = static_cast<float>(s.mapping[3] / length);
                stripe[2] = -(stripe[0] * s.mapping[0] + stripe[1] * s.mapping[1]);
                stripe[3] = 1;
                for (float v : stripe) if (!std::isfinite(v)) throw style::StyleError("detail: mapping overflow");
            }
        }
        st->stripes.push_back(stripe);
        m.rings += f.rings;
    }
    appendRoadGeometry(m, *st, lanes, *sheet, orderZoom, interner, m, 0, 0, 0, &laneAlong);
    for (std::size_t i = st->materials.size(); i < st->features.size(); ++i) {   // the lines: f.source = their entry in lanes.attrs
        st->materials.push_back(laneMaterial[st->features[i].source]);
        st->stripes.push_back({laneLength[st->features[i].source], 0, 0, 0});
    }
    if (m.heights.size() != 2 * m.vertices.size()) throw style::StyleError("detail: height per vertex");
    if (!m.indices.empty()) {
        // Merge only vertices equal in BOTH streams: a raised deck and the street under it share XY, not height.
        std::vector<unsigned int> remap(m.vertices.size());
        const meshopt_Stream streams[] = {{m.vertices.data(), sizeof(MeshVertex), sizeof(MeshVertex)},
                                          {m.heights.data(), 4, 4}};
        const auto count = meshopt_generateVertexRemapMulti(remap.data(), m.indices.data(), m.indices.size(),
                                                            m.vertices.size(), streams, 2);
        std::vector<MeshVertex> compact(count);
        std::vector<std::int16_t> compactHeights(2 * count);
        meshopt_remapVertexBuffer(compact.data(), m.vertices.data(), m.vertices.size(), sizeof(MeshVertex), remap.data());
        meshopt_remapVertexBuffer(compactHeights.data(), m.heights.data(), m.vertices.size(), 4, remap.data());
        meshopt_remapIndexBuffer(m.indices.data(), m.indices.data(), m.indices.size(), remap.data());
        m.vertices = std::move(compact);
        m.heights = std::move(compactHeights);
    }
    if (elevation && elevation->valid()) st->elevation = std::move(elevation);
    finishMesh(m, std::move(st), interner);
    return m;
}

// Purpose: retain the old chapter142 decoder's XY/ring semantics in the existing compact stencil/stroke owners.
// Invocation: style73 build worker, once per source generation. Contract: normalize outer/hole winding for nonzero
// stencil, preserve complete border buildings, and reuse two-vertices-per-point outlines. The reference's no-terrain/
// zero-roof placeholder filter is retained as an app policy, not claimed as an iOS rule. Flat roofs use stencil;
// the same worker adds courtyard-safe12-byte solid roofs/walls through buildSolidMesh before one atomic save.
// Verification: Actions synthetic courtyard/index/cache tests and live Central Park source tile/screenshots.
TileMesh buildFootprintMesh(const iosmaps::BuildingTopology& t,std::shared_ptr<const style::Sheet> sheet,int styleIndex) {
    TileMesh m;auto st=newStyle(3,sheet);
    if(t.stream.empty()){m.style=st;return m;}
    if(t.xyScaleBits<1||t.xyScaleBits>32)throw DecodeError("footprint XY scale");
    const double scale=1.0/double(std::uint64_t{1}<<(t.xyScaleBits-1));
    ShapeLayer rings;rings.attrs={{},{{19,0},{85,16},{65573,0},{65671,0}}};
    std::vector<std::pair<std::uint32_t,std::uint32_t>> parts;std::vector<std::uint32_t> partBuilding;
    const auto& s=t.stream;std::size_t at=0;
    auto need=[&](std::size_t n){if(n>s.size()-at)throw DecodeError("footprint topology truncated");};
    while(at<s.size()){
        need(6);const auto count=s[at];at+=6;++m.featuresIn;
        for(std::uint32_t p=0;p<count;++p){need(4);const auto holes=s[at];const auto roof=static_cast<std::int32_t>(s[at+2]);at+=4;
            const auto first=static_cast<std::uint32_t>(rings.shapes.size());std::int32_t ground=INT32_MAX;bool anyZ=false;double outerArea=0;
            for(std::uint32_t r=0;r<=holes;++r){need(1);const auto count=s[at++];need(std::size_t{count}*3);
                std::vector<std::array<float,2>> points;points.reserve(count);
                for(std::uint32_t i=0;i<count;++i){
                    const auto x=static_cast<std::int32_t>(s[at++]),y=static_cast<std::int32_t>(s[at++]),z=static_cast<std::int32_t>(s[at++]);
                    ground=std::min(ground,z);anyZ=anyZ||z!=0;
                    const float px=static_cast<float>((t.xyOffset+double(x))*scale),py=static_cast<float>((t.xyOffset+double(y))*scale);
                    if(!std::isfinite(px)||!std::isfinite(py))throw DecodeError("footprint coordinate");points.push_back({px,py});
                }
                if(points.size()>1&&points.front()==points.back())points.pop_back();
                double area=0;for(std::size_t i=0;i<points.size();++i){const auto& a=points[i];const auto& b=points[(i+1)%points.size()];area+=double(a[0])*b[1]-double(b[0])*a[1];}
                if(r==0)outerArea=std::abs(area)/2;
                if((r==0&&area<0)||(r!=0&&area>0))std::reverse(points.begin(),points.end());
                ShapeRange range{static_cast<std::uint32_t>(rings.xy.size()/2),static_cast<std::uint32_t>(points.size())};
                for(const auto& v:points){rings.xy.push_back(v[0]);rings.xy.push_back(v[1]);}
                rings.shapes.push_back(range);rings.shapeAttrs.push_back(1);
            }
            if(!buildingSliver(anyZ,outerArea)&&roof>ground){parts.push_back({first,holes+1});partBuilding.push_back(m.featuresIn-1);}
        }
    }
    setQuant(m,rings.xy);const float quad[]={0,0,1,0,1,1,0,1};
    for(unsigned i=0;i<4;++i)pushVertex(m,quad[i*2],quad[i*2+1],0,0);m.indices={0,1,2,0,2,3};
    st->attrs={withClient(rings.attrs[1])};st->roadClass={0};
    // Smoothness item 6 (owner 2026-12-21): buildings were one stencil + one cover draw per building plus one outline draw
    // (phone: 22,227 buildings visited, 238,303 GPU pushes in one second). iOS cuts footprints into triangles once
    // (geo::Triangulator::earclipPolygon 0x1b6b666d8, see buildAreaMesh's note) and draws them directly. Here each part's
    // rings are triangulated on this worker (convex single ring = fan; holes/concave = libtess2 NONZERO, the old stencil
    // fill rule), and parts are grouped by the VectorKit 4x4 culling cell of their bounds centre (DrawCullingGrid), so a
    // tile draws at most 16 fills + 16 outlines and off-screen cells are still skipped. Group bounds = union of its parts.
    std::array<std::vector<std::size_t>,16> cellParts;std::vector<std::array<float,4>> partBounds(parts.size());
    for(std::size_t k=0;k<parts.size();++k){auto& b=partBounds[k];b={1e30f,1e30f,-1e30f,-1e30f};
        for(std::uint32_t r=parts[k].first;r<parts[k].first+parts[k].second;++r){const auto range=rings.shapes[r];if(range.count<3)continue;
            for(std::uint32_t i=0;i<range.count;++i){const auto p=2*std::size_t{range.start+i};
                b[0]=std::min(b[0],rings.xy[p]);b[1]=std::min(b[1],rings.xy[p+1]);b[2]=std::max(b[2],rings.xy[p]);b[3]=std::max(b[3],rings.xy[p+1]);}}
        if(!(b[0]<=b[2]))continue;
        const int cx=std::clamp(int(std::floor((b[0]+b[2])*2)),0,3),cy=std::clamp(int(std::floor((b[1]+b[3])*2)),0,3);
        cellParts[cy*4+cx].push_back(k);}
    m.solid=buildSolidMesh(t,m.quant);const auto slots=buildingMaterials(m.solid.runs);
    const auto own=[&](std::uint32_t building){   // white = no colour of its own (0,0,1 in the tile), as Apple's texture has it
        std::uint8_t c[3]={255,255,255};const auto k=3*std::size_t{building};
        if(k+2<t.rgb.size()&&(t.rgb[k]!=0||t.rgb[k+1]!=0||t.rgb[k+2]!=1))std::copy_n(t.rgb.data()+k,3,c);
        return packOwn(c,slotOf(slots,building<t.buildingMaterials.size()?t.buildingMaterials[building]:0));};
    std::vector<std::vector<float>> contours;std::vector<float> tessXY;std::vector<std::uint32_t> tessTri;
    for(const auto& group:cellParts){if(group.empty())continue;
        std::array<float,4> bounds{1e30f,1e30f,-1e30f,-1e30f};
        for(auto k:group){const auto& b=partBounds[k];bounds[0]=std::min(bounds[0],b[0]);bounds[1]=std::min(bounds[1],b[1]);bounds[2]=std::max(bounds[2],b[2]);bounds[3]=std::max(bounds[3],b[3]);}
        MeshFeature fill;fill.firstIndex=static_cast<std::uint32_t>(m.indices.size());fill.style=styleIndex;fill.attrs=0;fill.source=parts[group.front()].first;
        for(auto k:group){const auto& part=parts[k];unsigned valid=0;bool convex=true;const auto firstCorner=m.vertices.size();
            for(std::uint32_t r=part.first;r<part.first+part.second;++r){const auto range=rings.shapes[r];if(range.count<3)continue;++valid;
                for(std::uint32_t i=0;i<range.count&&convex;++i){const auto a=2*std::size_t{range.start+i},b=2*std::size_t{range.start+(i+1)%range.count},c=2*std::size_t{range.start+(i+2)%range.count};
                    if((double(rings.xy[b])-rings.xy[a])*(double(rings.xy[c+1])-rings.xy[b+1])-(double(rings.xy[b+1])-rings.xy[a+1])*(double(rings.xy[c])-rings.xy[b])<0)convex=false;}}
            if(valid==1&&convex){   // one CCW ring (outer rings were turned CCW above) with no reflex corner: the fan is exact
                for(std::uint32_t r=part.first;r<part.first+part.second;++r){const auto range=rings.shapes[r];if(range.count<3)continue;
                    const auto hub=static_cast<std::uint32_t>(m.vertices.size());
                    for(std::uint32_t i=0;i<range.count;++i){const auto p=2*std::size_t{range.start+i};pushVertex(m,rings.xy[p],rings.xy[p+1],0,0);}
                    for(std::uint32_t i=1;i+1<range.count;++i){m.indices.push_back(hub);m.indices.push_back(hub+i);m.indices.push_back(hub+i+1);}++fill.rings;}
            }else if(valid){
                contours.clear();
                for(std::uint32_t r=part.first;r<part.first+part.second;++r){const auto range=rings.shapes[r];if(range.count<3)continue;
                    contours.emplace_back(rings.xy.begin()+2*std::size_t{range.start},rings.xy.begin()+2*std::size_t{range.start+range.count});++fill.rings;}
                tessellateNonzero(contours,tessXY,tessTri);
                const auto base=static_cast<std::uint32_t>(m.vertices.size());
                for(std::size_t i=0;i+1<tessXY.size();i+=2)pushVertex(m,tessXY[i],tessXY[i+1],0,0);
                for(auto i:tessTri)m.indices.push_back(base+i);
            }
            const auto colour=own(partBuilding[k]);
            for(auto i=firstCorner;i<m.vertices.size();++i){m.vertices[i].nx=colour[0];m.vertices[i].ny=colour[1];}
        }
        fill.indexCount=static_cast<std::uint32_t>(m.indices.size())-fill.firstIndex;if(fill.indexCount){st->features.push_back(fill);st->bounds.push_back(bounds);m.rings+=fill.rings;}
        MeshFeature line;line.firstIndex=static_cast<std::uint32_t>(m.indices.size());line.style=styleIndex;line.source=parts[group.front()].first;
        for(auto k:group){const auto& part=parts[k];
        for(std::uint32_t r=part.first;r<part.first+part.second;++r){const auto range=rings.shapes[r];if(range.count<3)continue;
            const auto first=static_cast<std::uint32_t>(m.vertices.size());
            for(std::uint32_t i=0;i<=range.count;++i){const auto a=range.start+(i+range.count-1)%range.count,b=range.start+i%range.count,c=range.start+(i+1)%range.count;
                const float ax=rings.xy[b*2]-rings.xy[a*2],ay=rings.xy[b*2+1]-rings.xy[a*2+1],bx=rings.xy[c*2]-rings.xy[b*2],by=rings.xy[c*2+1]-rings.xy[b*2+1];
                const float al=std::hypot(ax,ay),bl=std::hypot(bx,by);float nx=0,ny=0;
                if(al>0&&bl>0){const float sx=-ay/al-by/bl,sy=ax/al+bx/bl,len=std::hypot(sx,sy);if(len>0){const float d=std::max((sx/len)*(-by/bl)+(sy/len)*(bx/bl),0.5f);nx=sx/len/d;ny=sy/len/d;}}
                pushVertex(m,rings.xy[b*2],rings.xy[b*2+1],nx,ny);pushVertex(m,rings.xy[b*2],rings.xy[b*2+1],-nx,-ny);
            }
            for(std::uint32_t i=0;i<range.count;++i){const auto a=first+i*2;for(auto v:{a,a+1,a+2,a+2,a+1,a+3})m.indices.push_back(v);++m.segments;}
        }}
        line.indexCount=static_cast<std::uint32_t>(m.indices.size())-line.firstIndex;if(line.indexCount){st->features.push_back(line);st->bounds.push_back(bounds);}
    }
    m.style=std::move(st);partitionMesh(m);return m;
}

bool lanePavement(const style::Attrs& attrs) {
    const auto kind = attrValue(attrs, 100), marking = attrValue(attrs, 101);
    return kind && *kind == 18 && marking && *marking == 1;
}

// Purpose: derive material batches for retained areas and lines without changing packed geometry.
// Invocation: local restyle/build worker. Contract: rings distinguish feature geometry inside a base tile; all area
// batches precede line passes, and Vulkan sorts casing/fill across both source layers by native PID104.
// Verification: existing style fixtures plus mixed base restyle/disk checks; no new renderer or data source.
bool isTrail(const style::Attrs& attrs) {
    const auto kind = attrValue(attrs, 185), line = attrValue(attrs, 5);
    return kind && *kind == 2 && line && *line == 1;
}
std::pair<int, style::Attrs> trailStyle(const style::Sheet& sheet, int own, const style::Attrs& attrs, bool hikingMap) {
    auto changed = attrs;
    setAttr(changed, {65659, 1});
    setAttr(changed, {65660, hikingMap ? 4u : 3u});
    const int s = sheet.match(changed);
    return s >= 0 ? std::pair{s, std::move(changed)} : std::pair{own, attrs};
}
static StyledTile styleAtZoom(const MeshStyle& mesh, int zoom, int look, bool notes) {
    const bool hikingMap = look == kLookHiking;
    if (hikingMap) look = kLookBrowse;
    // Navigation changes the street detail only. Read from real New York tiles (2026-12-24): Apple's sheet has no navigation style for part of the
    // base water (two blues side by side), and gives small roads zero width (its detailed ground draws them), which would erase them here.
    if (look == kLookNav && mesh.kind != 2) look = kLookBrowse;
    StyledTile out;
    out.features = mesh.features.size();
    const style::Sheet& sheet = *mesh.sheet;
    std::map<std::pair<int, std::uint32_t>, style::Sheet::Values> cache;   // one resolve per distinct (style, attrs)
    // Values of a feature at a zoom in the wanted look; no style there = no values, so nothing is drawn.
    const auto valuesAt = [&](const MeshFeature& f, int z) {
        if (look == kLookBrowse && !f.rings && isTrail(mesh.attrs[f.attrs])) {
            const auto [s, attrs] = trailStyle(sheet, f.style, mesh.attrs[f.attrs], hikingMap);
            return s < 0 ? style::Sheet::Values{} : sheet.resolve(s, attrs, z);
        }
        if (look == kLookBrowse) return f.style < 0 ? style::Sheet::Values{} : sheet.resolve(f.style, mesh.attrs[f.attrs], z);
        const auto [s, attrs] = lookStyle(sheet, f.style, mesh.attrs[f.attrs], look);
        return s < 0 ? style::Sheet::Values{} : sheet.resolve(s, attrs, z);
    };
    const auto resolve = [&](const MeshFeature& f) -> const style::Sheet::Values& {
        auto it = cache.find({f.style, f.attrs});
        if (it == cache.end()) it = cache.emplace(std::make_pair(f.style, f.attrs), valuesAt(f, zoom)).first;
        return it->second;
    };
    if(mesh.kind==3){
        // Native standard-map building style4023: PID163 roof,93 outline,97 width; shared geometry is zoom-independent.
        // Invocation: worker restyle/cache reload. Verification: actual sheet provenance and Actions footprint checks.
        if(mesh.bounds.size()!=mesh.features.size())throw DecodeError("footprint bounds count");
        for(std::size_t i=0;i<mesh.features.size();++i){const auto& f=mesh.features[i];const auto& v=resolve(f);std::uint32_t color=0;float width=0;
            const auto firstBatch=out.batches.size();
            // The outline is always prepared; the renderer leaves it out unless "Building lines" is on (VkRenderer::setBuildingLines).
            if(f.rings&&mesh.buildings&&mesh.buildings->own){   // Apple's detailed city: own colours (building_look.hpp)
                out.batches.push_back({DrawBatch::Kind::Fill,f.firstIndex,f.indexCount,0xfff7f7f1u,0,0,0});out.batches.back().ownColours=true;
            }else if(f.rings){v.colour(163,color);if(visible(color))out.batches.push_back({DrawBatch::Kind::Fill,f.firstIndex,f.indexCount,color,0,0,0});}   // item 6: triangles, one direct draw
            else{v.colour(93,color);v.number(97,width);if(visible(color)&&width>0)out.batches.push_back({DrawBatch::Kind::Line,f.firstIndex,f.indexCount,color,width/2,0,0});}
            for(auto b=firstBatch;b<out.batches.size();++b){out.batches[b].bounds=mesh.bounds[i];out.batches[b].bounded=true;}
        }
        return out;
    }
    if (mesh.kind == 10) {   // floor plans: colour 92, outline 93 with width 97; hidden parts have 91 = 0 (rooms below style zoom 18). An outline lies over its own area.
        for (const auto& f : mesh.features) {
            const auto& v = resolve(f);
            std::uint32_t colour = 0;
            float width = 0;
            v.colour(f.rings ? style::kFillColour : style::kCasingColour, colour);
            v.number(style::kCasingWidth, width);
            if ((v.has(91) && !v.integer(91)) || !visible(colour) || (!f.rings && !(width > 0))) { ++out.invisible; continue; }
            DrawBatch b{f.rings ? DrawBatch::Kind::Fill : DrawBatch::Kind::Line, f.firstIndex, f.indexCount, colour, f.rings ? 0.f : width / 2, v.integer(style::kOrder) * 2 + !f.rings, 9};
            b.floor = f.floor;
            out.batches.push_back(b);
        }
        std::stable_sort(out.batches.begin(), out.batches.end(), [](const DrawBatch& a, const DrawBatch& b) { return a.order < b.order; });
        return out;
    }
    if (mesh.kind == 11) {   // height lines of the hiking map: colour 92, width 94, shown by 91, each line see-through (addContourLinesToBatches 0x1b6cee284)
        for (const auto& f : mesh.features) {
            const auto& v = resolve(f);
            std::uint32_t colour = 0;
            float width = 0;
            v.colour(style::kFillColour, colour);
            v.number(style::kWidth, width);
            if ((v.has(91) && !v.integer(91)) || !visible(colour) || !(width > 0)) { ++out.invisible; continue; }
            DrawBatch b{DrawBatch::Kind::Line, f.firstIndex, f.indexCount, colour, width / 2, v.integer(style::kOrder), 10};
            b.zoomColour = v.integer(108) != 0;
            out.batches.push_back(b);
        }
        return out;
    }
    if (mesh.kind == 2) {
        // Purpose: reproduce MapFlatLayers' flat detail passes without its per-frame style/geometry work.
        // Contract: terrain below base, land cover above base but below roads, then surfaces, lanes, crosswalks;
        // native PID104 sorts only within its semantic pass. A lane line takes colour, width, dashes and doubling from its own Apple material
        // (layoutRibbons 0x1b6aae4ec: the stylesheet counts only for a line without one); if that file cannot be read, PINEMarkingColor
        // attr101 selects the retained palette (the lane PID92 is a placeholder) and width PID94 is in metres.
        // Crosswalk white/1:1 affine stripe matches the existing flat reference; DvMt textures/3D are separate work.
        // Verification: detail_check exercises all passes, width units, mappings and identical post-cache batches.
        constexpr std::uint32_t paint[] = {0, 0xfffffb00u, 0xfff0f0f0u, 0xff0096ffu, 0xffff2600u, 0xff9437ffu};
        for (std::size_t i = 0; i < mesh.features.size(); ++i) {
            const auto& f = mesh.features[i];
            const auto& attrs = mesh.attrs[f.attrs];
            const auto material = attrValue(attrs, 100);
            const auto marking = attrValue(attrs, 101);
            const bool crosswalk = f.rings && material && *material == 11;
            std::uint32_t color = 0, order = 0;
            float half = 0;
            std::uint8_t pass = 3;
            // Owner 2026-12-24: every street area takes the colour of its own Apple material (streetPaint); the stylesheet's is the spare one.
            const auto own = i < mesh.materials.size() ? mesh.streetPaint.find(mesh.materials[i]) : mesh.streetPaint.end();
            const bool painted = own != mesh.streetPaint.end();
            const auto at = std::size_t(std::clamp(zoom, 0, 23));
            const std::uint32_t paintColor = painted ? own->second.argb[std::size_t(look)][at] : 0;
            if (crosswalk) { color = painted ? paintColor : 0xffffffffu; pass = 5; }
            else if (material && *material == kRoadDecal) { color = paintColor; order = 0xffff; pass = 5; }   // arrows and words: above all other paint
            else if (f.style >= 0 || painted) {
                const auto& value = resolve(f);
                order = value.integer(style::kOrder);
                if (!f.rings && painted) {
                    color = paintColor;
                    order = own->second.order[std::size_t(look)][at];
                    half = own->second.width[std::size_t(look)][at] / (2 * mesh.tileMetres);
                    pass = 4;
                    if (!(half > 0)) color = 0;
                } else if (!f.rings) {
                    float width = 0;
                    value.number(style::kWidth, width);
                    if (marking && *marking < sizeof paint / sizeof *paint) color = paint[*marking];
                    half = width / (2 * mesh.tileMetres);
                    pass = 4;
                    if (!(half > 0)) color = 0;
                } else {
                    value.colour(style::kFillColour, color);
                    if (painted) color = paintColor;
                    else if (lanePavement(attrs)) color = 0;
                    // iOS draws the ground kinds {3, 10, 20, 21, 23} as one layer and every other street area as the next one, each by the material's
                    // own order (core.cpp streetPaintOf); the sheet's order only breaks ties. Marks with stripes go with the crosswalks.
                    if (painted) order = std::uint32_t(own->second.order[std::size_t(look)][at]) << 4 | std::min(material && *material == 18 ? std::max(order, 2u) : order, 15u);   // 18 = painted areas: at a tie over the road (sheet order 1)
                    if (material && *material == 3) pass = 0;
                    else if (painted && own->second.stripe > 0) pass = 5;
                    else if (material && (*material == 21 || (painted && (*material == 20 || *material == 23)))) pass = 6;
                    // Purpose: prevent high-order PINE land-cover fills from painting over low-order road beds.
                    // Invocation: detailed-tile build/restyle; renderer consumes pass6 before all road passes.
                    // Contract: preserve source triangles, colour, and within-land-cover PID104 order.
                    // Visual: roads remain visible inside parks when zooming into detailed tiles.
                    // Verification: captured17/38676/49274 --road-cover regression at zoom16..19.
                    else if (material && *material == 10) pass = 6;
                    // Zoomed out Apple's road surface is hidden (material 11020000000000012e, first shown at style zoom 16) but its bridge decks and
                    // pavements are not: the roads there are the line roads, which iOS draws above this ground. So these go first in the lowest road pass.
                    if (pass == 3 && zoom < 16) { pass = 1; order = order >= 0xfff0 ? 2 : order ? 1 : 0; }
                }
            }
            if (!visible(color)) { ++out.invisible; continue; }
            DrawBatch b{DrawBatch::Kind::Line, f.firstIndex, f.indexCount, color, half, order, pass};
            if (f.rings) b.stripe = mesh.stripes[i];
            if (b.stripe[3] != 0) b.stripe[3] = painted ? own->second.stripe : crosswalk ? 0.5f : 0.f;   // painted share, 0 = plain
            b.widthInTileUnits = !f.rings;
            b.lit = f.rings != 0;
            if (!f.rings && painted) {
                // The picture lies across the width and repeats every width * height / width-of-picture along the line (ribbon_vertex vScale).
                const auto& p = own->second;
                if (p.stripe > 0 && p.repeat > 0) { b.stripe[3] = p.stripe; b.runPeriods = mesh.stripes[i][0] / (2 * half * p.repeat); }
                if (p.twin) {   // Apple's double-line pictures: a third painted, a third empty, a third painted
                    b.halfWidthPt = half / 3; b.sideOffset = -half * 2 / 3;
                    out.batches.push_back(b);
                    b.sideOffset = -b.sideOffset;
                }
            }
            b.once = !painted;   // a material area's triangles never overlap: no mask
            out.batches.push_back(b);
        }
        std::stable_sort(out.batches.begin(), out.batches.end(), [](const DrawBatch& a, const DrawBatch& b) {
            return std::tie(a.pass, a.order) < std::tie(b.pass, b.order);
        });
        return out;
    }
    if (mesh.kind == 0) {
        struct Area { std::uint32_t order, argb, first, count; };
        std::vector<Area> areas;
        for (const auto& f : mesh.features) {
            if (!f.rings) continue;
            const auto& v = resolve(f);
            std::uint32_t argb = 0;
            const bool hidden = look != kLookBrowse && v.has(91) && !v.integer(91);   // PID 91 as for lines: station areas start at style zoom 13
            if (hidden || !v.colour(style::kFillColour, argb) || !visible(argb)) { ++out.invisible; continue; }
            areas.push_back({v.integer(style::kOrder), argb, f.firstIndex, f.indexCount});
        }
        std::stable_sort(areas.begin(), areas.end(), [](const Area& a, const Area& b) { return a.order < b.order; });
        for (const auto& a : areas) out.batches.push_back({DrawBatch::Kind::Fill, a.first, a.count, a.argb, 0, a.order, 0});
    }
    struct Road { std::uint32_t order, fill, casing; float fillHalf, casingHalf; std::uint32_t first, count; float dash; bool zoomColour; std::array<float, 2> ties; std::vector<std::array<float, 2>> dashes; std::uint32_t edge = 0; float edgeHalf = 0; };
    // PID 300 dash pattern: uint16 little-endian lengths in points with two fraction bits (VectorKit dash decoder
    // 0x1b69167fc: [4,0] -> [1,0] solid, [12,12,12,12] -> 3 pt on / 3 pt off). The shader stripe (map.frag) draws a
    // 50 % duty pattern, so only equal on/off lengths become a dash (period = on + off); anything else stays solid (OURS).
    const auto dashPeriod = [](const style::Sheet::Values& v) {
        for (const auto& [pid, bytes] : v.raw) {
            if (pid != 300 || bytes.size() < 4 || bytes.size() % 4) continue;
            const auto at = [&](std::size_t i) { return (bytes[2 * i] | bytes[2 * i + 1] << 8) / 4.f; };
            const float on = at(0);
            if (!(on > 0)) return 0.f;
            for (std::size_t i = 0; i < bytes.size() / 2; ++i) if (at(i) != on) return 0.f;
            return 2 * on;
        }
        return 0.f;
    };
    // PID 301 = the dash pattern of the edge (PatternedLayer::layout 0x1b67e2ea0: the edge strip takes colour 93, width 94 + 2 * 97 and this
    // pattern, the middle strip colour 92, width 94 and pattern 300). Railways use it for their cross ties: [4, 32, 4, 32] -> 1 pt on, 8 pt off.
    const auto tiesOf = [&](const style::Sheet::Values& v) {
        std::array<float, 2> out{};   // period in points, painted share
        if (mesh.kind != 6) return out;   // only these lines carry their length
        for (const auto& [pid, bytes] : v.raw) {
            if (pid != 301 || bytes.size() < 4 || bytes.size() % 4) continue;
            const float on = (bytes[0] | bytes[1] << 8) / 4.f, off = (bytes[2] | bytes[3] << 8) / 4.f;
            bool same = on > 0 && off > 0;   // the sheet writes the pair twice
            for (std::size_t i = 4; i < bytes.size(); ++i) same = same && bytes[i] == bytes[i - 4];
            if (same) out = {on + off, on / (on + off)};
        }
        return out;
    };
    // PID 300 with uneven lengths, [on, off, on, off ...]: state and country borders are 4.5 on, 1 off, 2.5 on, 1 off, 1 on, 1 off. {start, length} of
    // each dash in points; the last entry is {the whole pattern, 0}. Empty = solid or the even dashes above.
    using Dashes = std::vector<std::array<float, 2>>;
    const auto dashesOf = [&](const style::Sheet::Values& v) {
        Dashes out;
        if (!mesh.measured || dashPeriod(v) > 0) return out;
        for (const auto& [pid, bytes] : v.raw) {
            if (pid != 300 || bytes.size() < 8 || bytes.size() % 4 || bytes.size() > 28) continue;
            float at = 0;
            for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
                const float length = (bytes[i] | bytes[i + 1] << 8) / 4.f;
                if (i % 4 == 0 && length > 0) out.push_back({at, length});
                at += length;
            }
            if (at > 0 && !out.empty()) out.push_back({at, 0}); else out.clear();
        }
        return out;
    };
    std::vector<Road> list;
    std::map<std::uint32_t, std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t>> classes;
    std::map<std::pair<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>>, const MeshFeature*> example;
    for (const auto& f : mesh.features) {
        if (f.rings) continue;
        const auto& v = resolve(f);
        // PID 91 Visible (absent = visible, same convention as style.cpp label visibility): VectorKit RoadStyle::layout
        // 0x1b6b8b168 and PatternedLayer::layout 0x1b67e2ea0 drop a line whose 91 is false. Apple's country borders
        // (styles 5045/5046, style-20 tiles) set it false at style z0-1, so the zoomed-out globe shows none, like iOS
        // (owner 2026-12-17; Codex VectorKit trace, tmp/codex-globe-borders-answer.md).
        if (v.has(91) && !v.integer(91)) {
            if (mesh.kind == 0) ++out.baseLineInvisible; else ++out.invisible;
            continue;
        }
        std::uint32_t fill = 0, casing = 0;
        float width = 0, casingExtra = 0;
        const bool hasFill = v.colour(style::kFillColour, fill) && visible(fill);
        const bool hasCasing = v.colour(style::kCasingColour, casing) && visible(casing);
        v.number(style::kWidth, width);
        v.number(style::kCasingWidth, casingExtra);
        const float casingWidth = width + 2 * casingExtra;
        if (!std::isfinite(casingWidth)) throw style::StyleError("stylesheet: casing width overflow");
        if ((!hasFill || !(width > 0)) && (!hasCasing || !(casingWidth > 0))) {
            if (mesh.kind == 0) ++out.baseLineInvisible; else ++out.invisible;
            continue;
        }
        list.push_back({v.integer(style::kOrder), hasFill ? fill : 0u, hasCasing ? casing : 0u, width / 2, casingWidth / 2,
                        f.firstIndex, f.indexCount, dashPeriod(v), v.integer(108) != 0, tiesOf(v), dashesOf(v)});
        // The third strip (getRoadWidths 0x1b65216c8): colour 403, as wide as the wider of the other two + 2 * PID 404. Read for trails only; other roads
        // were matched to iPhone pictures without it.
        float edge = 0;
        if (look == kLookBrowse && isTrail(mesh.attrs[f.attrs]) && v.number(404, edge) && edge > 0 && v.colour(403, list.back().edge))
            list.back().edgeHalf = std::max(width, casingExtra > 0 ? casingWidth : 0.f) / 2 + edge;
        if (const std::uint32_t cls = notes ? mesh.roadClass[f.attrs] : 0u) {
            const std::pair<std::uint32_t, std::uint32_t> look{hasFill ? fill : 0u, hasCasing ? casing : 0u};
            ++classes[cls][look];
            example.emplace(std::make_pair(cls, look), &f);
        }
    }
    std::stable_sort(list.begin(), list.end(), [](const Road& a, const Road& b) { return a.order < b.order; });
    for (const auto& road : list) {   // pass 11: under all streets
        if (!visible(road.edge) || !(road.edgeHalf > 0) || !road.count) continue;
        DrawBatch paint{DrawBatch::Kind::Line, road.first, road.count, road.edge, road.edgeHalf, road.order, 11};
        paint.zoomColour = road.zoomColour; paint.once = true;
        out.batches.push_back(paint);
    }
    for (const bool casingPass : {true, false}) {
        // See-through strokes are masked, then covered (once), so they blend once per feature. joinZooms puts equal neighbours together.
        for (const auto& road : list) {
            const auto colour = casingPass ? road.casing : road.fill;
            const float half = casingPass ? road.casingHalf : road.fillHalf;
            if (!visible(colour) || !(half > 0) || !road.count) continue;
            DrawBatch paint{DrawBatch::Kind::Line, road.first, road.count, colour, half, road.order, std::uint8_t(casingPass ? 1 : 2)};
            paint.dashPeriodPt = road.dash; paint.zoomColour = road.zoomColour; paint.once = true;
            if (!casingPass && !road.dashes.empty()) {   // the band under the dashes (casing) stays whole
                const float period = road.dashes.back()[0];
                paint.dashPeriodPt = period; paint.once = false;
                for (std::size_t d = 0; d + 1 < road.dashes.size(); ++d) {
                    paint.dashPart = std::uint8_t(d); paint.dashShare = road.dashes[d][1] / period; paint.dashEnd = (road.dashes[d][0] + road.dashes[d][1]) / period;
                    out.batches.push_back(paint);
                }
                continue;
            }
            if (road.ties[0] > 0) {
                if (casingPass) { paint.dashPeriodPt = road.ties[0]; paint.dashShare = road.ties[1]; }
                // From zoom 16 the street surface is painted over the line roads. Apple's rails lie 0.2-0.3 m above the deck they run on, so
                // they go in the pass after it and are tested by height like it: over their own deck, under a bridge that crosses them.
                if (zoom >= 16) { paint.pass = 4; paint.once = false; }
            }
            out.batches.push_back(paint);
        }
    }
    for (const auto& [cls, pairs] : classes) {
        std::size_t n = 0, best = 0;
        std::pair<std::uint32_t, std::uint32_t> top{};
        for (const auto& [pair, count] : pairs) { n += count; if (count > best) { best = count; top = pair; } }
        // The same feature resolved at zoom 16: the independently decoded table (JOURNAL) is a zoom-16 table.
        const MeshFeature* ex = example.at({cls, top});
        const auto z16 = valuesAt(*ex, 16);
        std::uint32_t fill16 = 0, casing16 = 0;
        z16.colour(style::kFillColour, fill16);
        z16.colour(style::kCasingColour, casing16);
        out.roadClasses.push_back("class=" + std::to_string(cls) + " features=" + std::to_string(n) + " fill=#" + hex(top.first) +
                                  " casing=#" + hex(top.second) + " z16 fill=#" + hex(fill16) + " casing=#" + hex(casing16));
    }
    return out;
}

// Paint order as height for the test (DrawBatch::rise): every next order of a tile's street areas counts as 2 cm higher, 30 cm at most, so
// areas at the same height never flicker and a real step (Apple's streets lie 36 cm above the land, a bridge metres) still decides. The rails
// get 50 cm: near Fayette St Apple's rail dips up to 16 cm under its own deck. OURS; Apple's line shader has an elevationBias of its own.
static void riseInOrder(std::vector<DrawBatch>& batches, bool streets) {
    if (!streets) { for (auto& b : batches) b.rise = b.pass == 4 ? .5f : 0.f; return; }
    constexpr std::uint8_t painted[] = {0, 6, 1, 3, 4, 5};   // vk_renderer.cpp: the passes in the order they are drawn
    float step = 0;
    for (const bool count : {true, false}) {
        int rank = 0; bool any = false; std::uint32_t last = 0;
        for (const auto pass : painted) { any = false;
            for (auto& b : batches) if (b.pass == pass) {
                if (!any || b.order != last) { ++rank; any = true; last = b.order; }
                if (!count) b.rise = rank * step;
            } }
        if (count) step = std::min(.02f, .3f / std::max(rank, 1));
    }
}
StyledTile joinZooms(StyledTile below, StyledTile now, StyledTile above) {
    auto& out = now.batches;
    // One shape in the lists of two zooms: same triangles, same pass, same side of a double line, same half (edge / fill) of a transit line or a railway.
    const auto key = [](const DrawBatch& b) {
        return std::uint64_t(b.first) << 16 | std::uint64_t(b.pass) << 8 | (b.sideOffset < 0 ? 128u : 0u) | ((b.pass == 8 && b.order & 1) || b.dashShare > 0 ? 64u : 0u) | std::uint64_t(b.dashPart & 7u) << 3 | std::uint64_t(b.kind);
    };
    for (auto& b : out) { b.paired = true; b.halfWidthNextPt = b.halfWidthPt; b.sideOffsetNext = b.sideOffset; }
    const std::size_t own = out.size();
    std::unordered_map<std::uint64_t, std::size_t> at;
    const auto join = [&](const std::vector<DrawBatch>& other, bool next) {
        const auto put = [&](DrawBatch& b, const DrawBatch& o) {
            if (next) { b.argbNext = o.argb; b.halfWidthNextPt = o.halfWidthPt; b.sideOffsetNext = o.sideOffset; } else b.argbPrev = o.argb;
        };
        bool alike = other.size() == out.size();   // the usual case: the same shapes in the same order
        for (std::size_t i = 0; alike && i < out.size(); ++i) alike = key(out[i]) == key(other[i]);
        if (alike) { for (std::size_t i = 0; i < out.size(); ++i) put(out[i], other[i]); return; }
        if (at.empty()) { at.reserve(out.size() + other.size()); for (std::size_t i = 0; i < out.size(); ++i) at.emplace(key(out[i]), i); }
        for (const auto& o : other) {
            const auto [it, fresh] = at.try_emplace(key(o), out.size());
            if (fresh) {   // drawn at that zoom only
                DrawBatch b = o; b.paired = true; b.argb = b.argbPrev = b.argbNext = 0; b.halfWidthNextPt = b.halfWidthPt; b.sideOffsetNext = b.sideOffset;
                out.push_back(b);
            }
            put(out[it->second], o);
        }
    };
    join(below.batches, false);
    join(above.batches, true);
    if (out.size() != own) std::stable_sort(out.begin(), out.end(), [](const DrawBatch& a, const DrawBatch& b) { return std::tie(a.pass, a.order) < std::tie(b.pass, b.order); });
    // Neighbouring road pieces that look the same at all three zooms become one draw; see-through ones stay apart (each blends once).
    const auto plain = [](std::uint32_t c) { return !shows(c) || c >> 24 == 255; };
    std::size_t kept = 0;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const DrawBatch b = out[i];
        if (kept && (b.pass == 1 || b.pass == 2) && b.kind == DrawBatch::Kind::Line && !b.widthInTileUnits && b.stripe[3] == 0 && plain(b.argb) && plain(b.argbPrev) && plain(b.argbNext)) {
            DrawBatch& l = out[kept - 1];
            const auto look = [](const DrawBatch& d) { return std::tie(d.kind, d.pass, d.order, d.argb, d.argbPrev, d.argbNext, d.halfWidthPt, d.halfWidthNextPt, d.dashPeriodPt, d.dashShare, d.dashEnd, d.zoomColour, d.once, d.widthInTileUnits, d.stripe); };
            if (l.first + l.count == b.first && look(l) == look(b)) { l.count += b.count; continue; }
        }
        out[kept++] = b;
    }
    out.resize(kept);
    return now;
}
StyledTile styleMesh(const MeshStyle& mesh, int zoom, int look) {
    auto styled = styleAround(std::clamp(zoom, 0, 23), [&](int z, bool notes) { return styleAtZoom(mesh, z, look, notes); });
    if (mesh.kind == 2 || mesh.kind == 6) riseInOrder(styled.batches, mesh.kind == 2);
    return styled;
}

// ---- disk form ------------------------------------------------------------------------------------------------------
namespace {
constexpr char kMagic[4] = {'I', 'M', 'C', '2'};
// Version 3 (2026-12-17): base-tile areas are grid-cut NONZERO triangles instead of ring fans. Version-2 files of the
// other kinds are unchanged and still read; a version-2 base file is refused (the caller rebuilds it).
// Version 4 (2026-12-20): building (kind 3) solid meshes use the iOS section base (solid_mesh.cpp part.base); older
// building files are refused and rebuilt, other kinds of version 2/3 still read.
// Version 5 (2026-12-20, iOS terrain-on): street-detail (kind 2) files carry f32 heightMetres + 2 SNORM16 heights per vertex
// after the vertices; building SolidVertex grew to 16 bytes (absolute z + section base). Older kind 2/3 files are refused.
// Version 6 (2026-12-21, terrain-on step 3): kind-2 files end their detail extension with the chapter-101 elevation raster
// (u8 present, then u32 width, u32 height, f32 scale, f32 offset, u16 samples). Version-5 kind-2 files are refused (rebuilt);
// version-5 files of every other kind are unchanged and still read.
// Version 7 (2026-12-21, terrain-on step 5): kind-2 files end with the chapter-100 tree instances (LDMK block). Version-6
// kind-2 files are refused (rebuilt); version 5/6 files of every other kind still read.
constexpr std::uint32_t kVersion = 17;  // 17 (2026-12-25): road tiles (kind 1) with a border keep the distance along their lines; 16 (2026-12-25): areas of the street detail (kind 2) keep their light in 3D; 15 (2026-12-24): street detail (kind 2) ends with the arrows and words painted on the roads; 14 (2026-12-24): lane lines (kind 2) keep their material and the distance along the line; 13 (2026-12-24): street detail (kind 2) keeps the stripe mapping of painted marks; 12: each area's material number; version 10 and 11 files of the other kinds still read
                                         // 11 (2026-12-23): base tiles (kind 0) keep the areas only Transit shows; version-10 files of every other kind still read
                                         // 10 (2026-12-21): 512ccab (reverted) gave many tiles the same downloaded bytes; every cache < 10 may hold a wrong tile
                                         // 9 (2026-12-21): kind-6 road labels matched with GroundMode 1; kind-6 caches < 9 hold GroundMode 0 label attrs
                                         // 8 (2026-12-21): footprints are triangles grouped per culling cell; kind-3 caches < 8 hold stencil fans
struct Header {
    char magic[4];
    std::uint32_t version, kind;
    float quant[4];
    std::uint32_t vertices, indices, features, attrs, indexSize;
    std::uint32_t featuresIn, unmatched, rings, segments;
    std::uint32_t chunks;
};
struct DiskFeature { std::uint32_t first, count; std::int32_t style; std::uint32_t attrs, source, rings; };

struct Writer {
    std::vector<std::uint8_t> bytes;
    void put(const void* p, std::size_t n) { if (!n) return; const auto* b = static_cast<const std::uint8_t*>(p); bytes.insert(bytes.end(), b, b + n); }
    void u32(std::uint32_t v) { put(&v, 4); }
};
struct Reader {
    const std::uint8_t* p; std::size_t left;
    bool get(void* out, std::size_t n) { if (n > left) return false; if (n) { std::memcpy(out, p, n); p += n; left -= n; } return true; }
    bool u32(std::uint32_t& v) { return get(&v, 4); }
};
}  // namespace

// Purpose: retain the finished artifact before releasing raw bytes. Invocation: localWorker only, off UI/render threads.
// Contract: one owner per versioned path; file sync -> rename -> directory sync -> successful acknowledgment. A sync
// failure retains the caller's raw bytes. Verification: CI round-trip/truncation; power-cut behavior follows fsync's contract.
bool writeMesh(const std::string& path, const TileMesh& mesh, std::string& error) {
    if (!mesh.style) { error = "no style table"; return false; }
    const MeshStyle& st = *mesh.style;
    Writer w;
    Header h{};
    std::memcpy(h.magic, kMagic, 4);
    h.version = kVersion; h.kind = st.kind;
    std::memcpy(h.quant, mesh.quant, sizeof h.quant);
    h.vertices = static_cast<std::uint32_t>(mesh.vertices.size());
    h.indices = static_cast<std::uint32_t>(mesh.indices.size());
    h.features = static_cast<std::uint32_t>(st.features.size());
    h.attrs = static_cast<std::uint32_t>(st.attrs.size());
    h.indexSize = mesh.smallIndices() ? 2 : 4;
    h.featuresIn = mesh.featuresIn; h.unmatched = mesh.unmatched; h.rings = mesh.rings; h.segments = mesh.segments;
    h.chunks = static_cast<std::uint32_t>(mesh.chunks.size());
    w.put(&h, sizeof h);
    w.put(mesh.vertices.data(), mesh.vertices.size() * sizeof(MeshVertex));
    if (st.kind == 2 || st.kind == 6) {   // street detail and DaVinci roads keep their heights
        if (mesh.heights.size() != 2 * mesh.vertices.size()) { error = "detail heights missing"; return false; }
        w.put(&mesh.heightMetres, 4);
        w.put(mesh.heights.data(), mesh.heights.size() * 2);
    }
    if (st.kind == 1) {   // 0 = no distances
        const float scale = st.measured ? mesh.heightMetres : 0.f;
        if (st.measured && mesh.heights.size() != 2 * mesh.vertices.size()) { error = "road distances missing"; return false; }
        w.put(&scale, 4);
        if (st.measured) w.put(mesh.heights.data(), mesh.heights.size() * 2);
    }
    if (h.indexSize == 2) {
        for (const auto i : mesh.indices) { const auto s = static_cast<std::uint16_t>(i); w.put(&s, 2); }
    } else {
        w.put(mesh.indices.data(), mesh.indices.size() * 4);
    }
    for (const auto& f : st.features) {
        const DiskFeature d{f.firstIndex, f.indexCount, f.style, f.attrs, f.source, f.rings};
        w.put(&d, sizeof d);
    }
    for (const auto& c : mesh.chunks) { w.u32(c.first); w.u32(c.count); w.u32(c.vertexOffset); }
    for (std::size_t a = 0; a < st.attrs.size(); ++a) {
        w.u32(static_cast<std::uint32_t>(st.attrs[a].size()));
        for (const auto& kv : st.attrs[a]) { w.u32(kv.first); w.u32(kv.second); }
        w.u32(st.roadClass[a]);
    }
    // Kind-2 extension only: base/road IMC2 bytes and producer identities stay compatible.
    // Purpose: make paint metadata as durable as geometry. Invocation: existing atomic writer/reloader.
    // Contract: one mapping per feature plus metre scale; no independent file or partial publication.
    // Verification: detail_check round-trip/truncation on Actions.
    if (st.kind == 2) {
        if (st.stripes.size() != st.features.size()) { error = "detail mapping count"; return false; }
        w.put(&st.tileMetres, sizeof st.tileMetres);
        for (const auto& mapping : st.stripes) w.put(mapping.data(), sizeof(float) * 4);
        if (st.materials.size() != st.features.size()) { error = "detail material count"; return false; }
        w.put(st.materials.data(), st.materials.size() * 8);   // version 12
        const std::uint8_t present = st.elevation && st.elevation->valid() ? 1 : 0;   // version 6 elevation raster
        w.put(&present, 1);
        if (present) {
            const auto& e = *st.elevation;
            w.u32(e.width); w.u32(e.height); w.put(&e.scale, 4); w.put(&e.offset, 4);
            w.put(e.samples.data(), e.samples.size() * 2);
        }
        w.u32(static_cast<std::uint32_t>(mesh.decals.size()));   // version 15
        for (const auto& d : mesh.decals) {
            const float f[9] = {d.x, d.y, d.z, d.cosine, d.sine, d.width, d.height, d.slopeX, d.slopeY};
            w.put(&d.material, 8); w.put(f, sizeof f);
        }
        // Version 7 (step 5): chapter-100 tree instances, same LDMK layout as the building tile's landmarks.
        w.u32(0x4b4d444c); w.u32(static_cast<std::uint32_t>(mesh.landmarks.size()));
        for (const auto& t : mesh.landmarks) {
            w.put(&t.assetKey, 8); w.put(&t.materialMapKey, 8);
            const float f[7] = {t.x, t.y, t.z, t.yaw, t.sx, t.sy, t.sz}; w.put(f, sizeof f);
        }
    }
    // Purpose: persist per-building raster bounds in the same existing durable transaction as geometry.
    // Invocation: footprint producer v2. Contract: kind3 only, one finite XY box per feature; no extra GPU data.
    // Verification: Actions exact bounds round trip and rejection of truncated metadata.
    if(st.kind==3){
        if(st.bounds.size()!=st.features.size()){error="footprint bounds count";return false;}
        for(const auto& box:st.bounds)w.put(box.data(),sizeof(float)*4);
        // SOL1 belongs to this same fsync/rename transaction; no acknowledged flat-only artifact for producer v3.
        // Invocation: source73 worker. Contract: length-delimited12-byte vertices/UInt16 chunks/material identity.
        // Verification: Actions exact round trip plus truncation rejection; no secondary save/publication path.
        const auto& s=mesh.solid;w.u32(0x314c4f53);w.put(&s.heightScale,4);
        w.u32(static_cast<std::uint32_t>(s.vertices.size()));w.u32(static_cast<std::uint32_t>(s.indices.size()));
        w.u32(static_cast<std::uint32_t>(s.chunks.size()));w.u32(static_cast<std::uint32_t>(s.runs.size()));
        w.put(s.vertices.data(),s.vertices.size()*sizeof(SolidVertex));
        for(auto index:s.indices){if(index>65535){error="solid index width";return false;}const auto v=static_cast<std::uint16_t>(index);w.put(&v,2);}
        for(const auto& c:s.chunks){w.u32(c.first);w.u32(c.count);w.u32(c.vertexOffset);}
        for(const auto& run:s.runs){w.u32(run.first);w.u32(run.count);w.put(&run.material,8);}
        // LDMK (item 13): chapter-147 landmark instances, u32 count x (u64 asset, u64 map, f32 x, y, z, yaw, sx, sy, sz).
        w.u32(0x4b4d444c);w.u32(static_cast<std::uint32_t>(mesh.landmarks.size()));
        for(const auto& t:mesh.landmarks){w.put(&t.assetKey,8);w.put(&t.materialMapKey,8);
            const float f[7]={t.x,t.y,t.z,t.yaw,t.sx,t.sy,t.sz};w.put(f,sizeof f);}
    }
    // Purpose: atomically persist complete label metadata alongside its immutable source tile.
    // Invocation: base/road/point cache writer. Contract: LBL2 retains full shield kind and explicit presence;
    // detail bytes stay compatible. Existing sync/rename/directory-sync owns the whole transaction.
    // Verification: Actions multilingual label/cache round trip and truncated extension rejection.
    if (st.kind < 2 || st.kind == 4 || st.kind == 6) {
        w.u32(0x324C424C); w.u32(static_cast<std::uint32_t>(st.labels.size()));
        w.u32(static_cast<std::uint32_t>(st.labelPoints.size()));
        w.put(st.labelPoints.data(), st.labelPoints.size() * sizeof(LabelPoint));
        for (const auto& label : st.labels) {
            w.u32(label.language); w.u32(label.attrs); w.u32(label.type); w.u32(label.rank); w.u32(label.minZoom);
            w.u32(label.point|(label.isShield?2u:0u)|(label.arrow?4u:0u)); // LBL2 flags:point0,shield1,one way arrows2; retain even a numerical kind0
            w.u32(static_cast<std::uint32_t>(label.style));
            w.u32(static_cast<std::uint32_t>(label.text.size())); w.u32(label.path.start); w.u32(label.path.count);
            w.put(&label.shield,sizeof label.shield);
            w.put(label.text.data(), label.text.size());
        }
    }
    const std::string tmp = path + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f && errno == ENOENT) {
        // The cache folder vanished while the app ran (phone CPH2583 2026-12-21: "open .../cache/tiles/...: ENOENT" bursts;
        // developer.android.com app-specific storage: the system may delete cache files to recover space). Make the
        // folder (and its parent, the app cache) again and retry once.
        const auto s = path.find_last_of('/');
        if (s != std::string::npos && s > 0) {
            const std::string dir = path.substr(0, s);
            const auto p = dir.find_last_of('/');
            if (p != std::string::npos && p > 0) mkdir(dir.substr(0, p).c_str(), 0700);
            mkdir(dir.c_str(), 0700);
        }
        f = std::fopen(tmp.c_str(), "wb");
    }
    if (!f) { error = "open " + tmp + ": " + std::strerror(errno); return false; }
    const bool wrote = std::fwrite(w.bytes.data(), 1, w.bytes.size(), f) == w.bytes.size();
    const bool synced = wrote && std::fflush(f) == 0 && fsync(fileno(f)) == 0;
    const bool closed = std::fclose(f) == 0;
    if (!synced || !closed) { error = "write/sync failed"; std::remove(tmp.c_str()); return false; }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) { error = std::string("rename: ") + std::strerror(errno); std::remove(tmp.c_str()); return false; }
    const auto slash = path.find_last_of('/');
    const std::string dir = slash == std::string::npos ? "." : slash == 0 ? "/" : path.substr(0, slash);
    const int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) { error = "directory open after rename failed"; return false; }
    const bool durable = fsync(fd) == 0;
    const bool dirClosed = close(fd) == 0;
    if (!durable || !dirClosed) { error = "directory sync after rename failed"; return false; }
    return true;
}

// Purpose: restore immutable geometry without decoding. Invocation: disk load worker / CI.
// Contract: validate section sizes, local indices, chunk bases, quantization and attributes before publishing style.
// Verification: mesh_check compares every triangle after a round trip and rejects a truncated artifact.
bool readMesh(const std::string& path, std::uint8_t kind, std::shared_ptr<const style::Sheet> sheet, TileMesh& out,
              std::string& error) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { error = "missing"; return false; }
    std::vector<std::uint8_t> bytes;
    std::uint8_t chunk[65536];
    for (std::size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) bytes.insert(bytes.end(), chunk, chunk + n);
    const bool readError = std::ferror(f) != 0;
    std::fclose(f);
    if (readError) { error = "read error"; return false; }
    Reader r{bytes.data(), bytes.size()};
    Header h{};
    if (!r.get(&h, sizeof h) || std::memcmp(h.magic, kMagic, 4) != 0 || (h.version != kVersion && h.version != 16 && !(h.version == 15 && h.kind != 2) && !(h.version == 14 && h.kind != 2) && !(h.version == 13 && h.kind != 2) && !(h.version == 12 && h.kind != 2) && !(h.version == 11 && h.kind != 2) && !(h.version == 10 && h.kind != 0 && h.kind != 2) && !(h.version == 8 && h.kind != 6) && !(h.version == 7 && h.kind != 3 && h.kind != 6) && !((h.version == 5 || h.version == 6) && h.kind != 2 && h.kind != 3) && !(h.version >= 3 && h.version <= 4 && h.kind != 2 && h.kind != 3) && !(h.version == 2 && h.kind != 0 && h.kind != 2 && h.kind != 3))) { error = "bad header"; return false; }
    if (h.version < 10) { error = "cache before v10 (512ccab era: may hold another tile's data)"; return false; }
    if (h.kind != kind || h.indexSize != 2) { error = "wrong kind or index size"; return false; }
    // Size check before any allocation: every section must fit in what is left of the file.
    const std::uint64_t need = std::uint64_t{h.vertices} * sizeof(MeshVertex) + (kind == 2 || kind == 6 ? 4 + std::uint64_t{h.vertices} * 4 : 0) +
                               std::uint64_t{h.indices} * h.indexSize +
                               std::uint64_t{h.features} * sizeof(DiskFeature) + std::uint64_t{h.chunks} * 12 +
                               std::uint64_t{h.attrs} * 8;
    if (need > r.left) { error = "truncated"; return false; }
    auto st = std::make_shared<MeshStyle>();
    st->kind = kind;
    st->sheet = sheet;
    out = TileMesh{};
    std::memcpy(out.quant, h.quant, sizeof out.quant);
    for (float q : out.quant) if (!std::isfinite(q)) { error = "invalid quantization"; return false; }
    if (!(out.quant[0] > 0) || !(out.quant[1] > 0)) { error = "invalid quantization scale"; return false; }
    out.featuresIn = h.featuresIn; out.unmatched = h.unmatched; out.rings = h.rings; out.segments = h.segments;
    out.vertices.resize(h.vertices);
    r.get(out.vertices.data(), out.vertices.size() * sizeof(MeshVertex));
    if (kind == 2 || kind == 6) {
        out.heights.resize(2 * std::size_t{h.vertices});
        if (!r.get(&out.heightMetres, 4) || !r.get(out.heights.data(), out.heights.size() * 2)) { error = "truncated heights"; return false; }
        if (!std::isfinite(out.heightMetres) || !(out.heightMetres > 0)) { error = "invalid height scale"; return false; }
        st->measured = kind == 6;
    }
    if (kind == 1 && h.version >= 17) {
        float scale = 0;
        if (!r.get(&scale, 4) || !std::isfinite(scale) || scale < 0) { error = "invalid road distances"; return false; }
        if (scale > 0) {
            if (std::uint64_t{h.vertices} * 4 > r.left) { error = "truncated road distances"; return false; }
            out.heightMetres = scale; out.heights.resize(2 * std::size_t{h.vertices});
            r.get(out.heights.data(), out.heights.size() * 2);
            st->measured = true;
        }
    }
    out.indices.resize(h.indices);
    for (auto& i : out.indices) {
        // Header validation admits UInt16 only; consume the checked value, never an unwritten output parameter.
        std::uint16_t s = 0;
        if (!r.get(&s, sizeof s)) { error = "truncated indices"; return false; }
        i = s;
        if (i >= h.vertices) { error = "index out of range"; return false; }
    }
    st->features.resize(h.features);
    for (auto& feature : st->features) {
        DiskFeature d;
        r.get(&d, sizeof d);
        if (std::uint64_t{d.first} + d.count > h.indices || d.style < -1 ||
            (d.style >= 0 && static_cast<std::size_t>(d.style) >= sheet->styleCount()) ||
            d.attrs >= h.attrs) { error = "feature out of range"; return false; }
        feature = {d.first, d.count, d.style, d.attrs, d.source, d.rings};
    }
    out.chunks.resize(h.chunks);
    std::uint64_t nextIndex = 0;
    for (auto& c : out.chunks) {
        r.u32(c.first); r.u32(c.count); r.u32(c.vertexOffset);
        if (c.first != nextIndex || !c.count || c.count % 3 || nextIndex + c.count > h.indices || c.vertexOffset > INT32_MAX) {
            error = "invalid chunk range"; return false;
        }
        for (std::uint64_t i = c.first; i < nextIndex + c.count; ++i)
            if (std::uint64_t{c.vertexOffset} + out.indices[i] >= h.vertices) { error = "invalid chunk vertex"; return false; }
        nextIndex += c.count;
    }
    if (nextIndex != h.indices) { error = "incomplete chunks"; return false; }
    st->attrs.resize(h.attrs);
    st->roadClass.resize(h.attrs);
    for (std::uint32_t a = 0; a < h.attrs; ++a) {
        std::uint32_t n = 0;
        if (!r.u32(n) || n > 64 || std::uint64_t{n} * 8 + 4 > r.left) { error = "attrs out of range"; return false; }
        st->attrs[a].resize(n);
        for (auto& kv : st->attrs[a]) { r.u32(kv.first); r.u32(kv.second); }
        for (std::size_t i = 1; i < st->attrs[a].size(); ++i)
            if (st->attrs[a][i - 1].first >= st->attrs[a][i].first) { error = "unordered attributes"; return false; }
        r.u32(st->roadClass[a]);
    }
    if (kind == 1 && h.version < 17 && hasBorder(st->attrs)) { error = "border saved without its dashes"; return false; }   // built again from Apple's tile
    if (kind == 2) {
        if (!r.get(&st->tileMetres, sizeof st->tileMetres) || !std::isfinite(st->tileMetres) || st->tileMetres <= 0 ||
            std::uint64_t{h.features} * 16 > r.left) { error = "invalid detail metadata"; return false; }
        st->stripes.resize(h.features);
        for (auto& mapping : st->stripes) {
            if (!r.get(mapping.data(), sizeof(float) * 4)) { error = "truncated detail mapping"; return false; }
            for (float v : mapping) if (!std::isfinite(v)) { error = "invalid detail mapping"; return false; }
        }
        st->materials.resize(h.features);
        if (!r.get(st->materials.data(), st->materials.size() * 8)) { error = "truncated detail materials"; return false; }
        std::uint8_t present = 0;
        if (!r.get(&present, 1)) { error = "truncated elevation flag"; return false; }
        if (present) {
            auto e = std::make_shared<ElevationRaster>();
            if (!r.u32(e->width) || !r.u32(e->height) || !r.get(&e->scale, 4) || !r.get(&e->offset, 4) ||
                e->width > 4096 || e->height > 4096 || std::uint64_t{e->width} * e->height * 2 > r.left ||
                !std::isfinite(e->scale) || !std::isfinite(e->offset)) { error = "invalid elevation raster"; return false; }
            e->samples.resize(std::size_t{e->width} * e->height);
            r.get(e->samples.data(), e->samples.size() * 2);
            if (!e->valid()) { error = "invalid elevation raster"; return false; }
            st->elevation = std::move(e);
        }
        std::uint32_t decals = 0;   // version 15
        if (!r.u32(decals) || std::uint64_t{decals} * 44 > r.left) { error = "invalid road paint"; return false; }
        out.decals.resize(decals);
        for (auto& d : out.decals) {
            float f[9]; r.get(&d.material, 8); r.get(f, sizeof f);
            for (float v : f) if (!std::isfinite(v)) { error = "nonfinite road paint"; return false; }
            d.x = f[0]; d.y = f[1]; d.z = f[2]; d.cosine = f[3]; d.sine = f[4]; d.width = f[5]; d.height = f[6]; d.slopeX = f[7]; d.slopeY = f[8];
        }
        std::uint32_t treeMagic = 0, treeCount = 0;   // version 7 trees (LDMK)
        if (!r.u32(treeMagic) || treeMagic != 0x4b4d444c || !r.u32(treeCount) || std::uint64_t{treeCount} * 44 > r.left) {
            error = "invalid tree extension"; return false;
        }
        out.landmarks.resize(treeCount);
        for (auto& t : out.landmarks) {
            float f[7]; r.get(&t.assetKey, 8); r.get(&t.materialMapKey, 8); r.get(f, sizeof f);
            for (float v : f) if (!std::isfinite(v)) { error = "nonfinite tree"; return false; }
            t.x = f[0]; t.y = f[1]; t.z = f[2]; t.yaw = f[3]; t.sx = f[4]; t.sy = f[5]; t.sz = f[6];
        }
    }
    if(kind==3){
        if(std::uint64_t{h.features}*16>r.left){error="truncated footprint bounds";return false;}
        st->bounds.resize(h.features);
        for(auto& box:st->bounds){
            if(!r.get(box.data(),sizeof(float)*4)){error="truncated footprint box";return false;}
            for(float v:box)if(!std::isfinite(v)){error="nonfinite footprint box";return false;}
            if(box[0]>box[2]||box[1]>box[3]){error="inverted footprint box";return false;}
        }
        auto& s=out.solid;std::uint32_t magic=0,nv=0,ni=0,nc=0,nr=0;
        if(!r.u32(magic)||magic!=0x314c4f53||!r.get(&s.heightScale,4)||!std::isfinite(s.heightScale)||s.heightScale<=0||
           !r.u32(nv)||!r.u32(ni)||!r.u32(nc)||!r.u32(nr)||std::uint64_t{nv}*12+std::uint64_t{ni}*2+std::uint64_t{nc}*12+std::uint64_t{nr}*16>r.left){error="invalid solid extension";return false;}
        s.vertices.resize(nv);s.indices.resize(ni);s.chunks.resize(nc);s.runs.resize(nr);
        r.get(s.vertices.data(),s.vertices.size()*sizeof(SolidVertex));
        for(auto& index:s.indices){std::uint16_t v=0;r.get(&v,2);index=v;}
        std::uint64_t next=0;
        for(auto& c:s.chunks){r.u32(c.first);r.u32(c.count);r.u32(c.vertexOffset);
            if(c.first!=next||!c.count||c.count%3||next+c.count>ni||c.vertexOffset>INT32_MAX){error="solid chunk range";return false;}
            for(auto i=next;i<next+c.count;++i)if(std::uint64_t{c.vertexOffset}+s.indices[i]>=nv){error="solid vertex range";return false;}next+=c.count;}
        if(next!=ni){error="solid chunks incomplete";return false;}next=0;
        for(auto& run:s.runs){r.u32(run.first);r.u32(run.count);r.get(&run.material,8);
            if(run.first!=next||!run.count||run.count%3||next+run.count>ni){error="solid material range";return false;}next+=run.count;}
        if(next!=ni){error="solid materials incomplete";return false;}
        std::uint32_t lmMagic=0,lmCount=0;
        if(!r.u32(lmMagic)||lmMagic!=0x4b4d444c||!r.u32(lmCount)||std::uint64_t{lmCount}*44>r.left){error="invalid landmark extension";return false;}
        out.landmarks.resize(lmCount);
        for(auto& t:out.landmarks){float f[7];r.get(&t.assetKey,8);r.get(&t.materialMapKey,8);r.get(f,sizeof f);
            for(float v:f)if(!std::isfinite(v)){error="nonfinite landmark";return false;}
            t.x=f[0];t.y=f[1];t.z=f[2];t.yaw=f[3];t.sx=f[4];t.sy=f[5];t.sz=f[6];}
    }
    // Purpose: validate the whole retained-label extension before publishing the shared style owner.
    // Invocation: base/road disk load. Contract: lengths are bounded by remaining bytes before allocation;
    // attrs/style indices must name this tile's tables. Geometry-only producers use different cache keys.
    // Verification: Actions truncated-label and metadata equality checks.
    if (kind < 2 || kind == 4 || kind == 6) {
        std::uint32_t magic = 0, count = 0, points = 0;
        if (!r.u32(magic) || magic != 0x324C424C || !r.u32(count) || !r.u32(points) ||
            std::uint64_t{points} * sizeof(LabelPoint) + std::uint64_t{count} * 48 > r.left) {
            error = "invalid label extension"; return false;
        }
        st->labelPoints.resize(points);
        if (!r.get(st->labelPoints.data(), std::size_t{points} * sizeof(LabelPoint))) { error = "truncated label paths"; return false; }
        st->labels.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            MeshLabel label;
            std::uint32_t s = 0, text = 0, flags = 0;
            if (!r.u32(label.language) || !r.u32(label.attrs) || !r.u32(label.type) || !r.u32(label.rank) ||
                !r.u32(label.minZoom) || !r.u32(flags) || !r.u32(s) || !r.u32(text) ||
                !r.u32(label.path.start) || !r.u32(label.path.count) || !r.get(&label.shield,sizeof label.shield) ||
                (flags > 2 && flags != 4) || (!(flags&2)&&label.shield) || label.attrs >= h.attrs ||
                (s != UINT32_MAX && s >= sheet->styleCount()) || (text == 0 && flags==0) || text > 4096 ||
                label.path.count < ((flags&1) ? 1u : 2u) ||
                std::uint64_t{label.path.start} + label.path.count > points || text > r.left) {
                error = "invalid label record"; return false;
            }
            label.style = s == UINT32_MAX ? -1 : static_cast<std::int32_t>(s);
            label.point=flags&1;label.isShield=(flags&2)!=0;label.arrow=(flags&4)!=0;
            label.text.resize(text);
            if (!r.get(label.text.data(), text) ||
                label.text.find('\0') != std::string::npos) { error = "invalid label payload"; return false; }
            st->labels.push_back(std::move(label));
        }
    }
    if (r.left != 0) { error = "trailing bytes"; return false; }
    out.style = std::move(st);
    return true;
}
}  // namespace iosmaps::core
