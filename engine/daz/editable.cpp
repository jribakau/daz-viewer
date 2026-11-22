#include "engine/daz/editable.hpp"

#include "engine/core/cancel.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/parallel.hpp"
#include "engine/daz/body_sliders.hpp"
#include "engine/daz/dhdm.hpp"
#include "engine/daz/disk_cache.hpp"
#include "engine/daz/pose.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>
#include <regex>
#include <unordered_set>

namespace fv::daz {

namespace {
// DSON's lengths are centimetres; the scene's are metres
constexpr float kMetresPerCentimetre = 0.01f;
// the property formulas name a dial's value by
constexpr std::string_view kDialValue = "value";
// a dial nearer nothing than this moves nothing to see: a hundredth of a millimetre of a 10 cm delta
constexpr float kLeastDialValue = 1e-4f;
// what an item's copy of a body's dial has after its name in place of the dial's own tag
// ("RKS_Leyla_Head-0xa749f78" on the body, "-0xa749f80" on the eyes)
constexpr std::string_view kHexTag = "-0x";
// what a figure keeps a mesh's binding to a body under, before the two geometries (the disk cache's
// file is named by it too); a dial's deltas, before its file and id; an HD morph's detail, before its
// file and the levels read
constexpr std::string_view kBindingKey = "bound:";
constexpr std::string_view kCornersKey = "bound corners:";
constexpr std::string_view kDeltasKey  = "deltas:";
constexpr std::string_view kHdKey      = "hd:";
// A binding kept on disk (AssetStore::cacheFolder): the kind its file is named by, and the version of
// how a mesh is bound. Bump it whenever bindToSurface, the limbs it binds within (limbsOf,
// limbOfName) or a mesh's strongest bones (figure.cpp's addSkin) would bind the same files' meshes
// otherwise.
constexpr std::string_view kBindingCache        = "fit";
constexpr uint32_t         kBindingCacheVersion = 1;
// the folder of a figure's dials, and what a dial of no product's folder, or a body slider, is listed under
constexpr std::string_view kMorphsFolder     = "morphs";
constexpr std::string_view kNoFolder         = "Morphs";
constexpr std::string_view kBodySliderFolder = "Shape";
// A slider's range at most either side of 0: a file can say +-10000, over which no slider is any use
constexpr float kSliderLimit = 2.0f;
// A slider whose file gives it a range of nothing (or one turned round) goes this far from its start:
// a dial's usual 0 to 1
constexpr float kEmptyRangeSpan = 1.0f;
// What a morph's name starts with when it is a joint corrective or a controller of Genesis 8's and 9's,
// not a dial, lower case (Genesis 8.1's facs_jnt_ units are the face's own dials, and are listed); and
// what an HD morph's ends with ("_hd", "_hd2") or has in it ("HDLv3")
constexpr std::string_view kHiddenPrefixes[] = {"pjcm",     "pbmc",     "pcmc",     "jcm",     "mcm",     "pmcm",
                                                "facs_cbs", "body_cbs", "head_cbs", "ctrljcm", "ctrl_jcm"};
constexpr std::string_view kHdSuffix         = "_hd";
constexpr std::string_view kHdLevel          = "hdlv";
// a channel's types that are a number to dial (none stated is one too); the presentation and the
// parameter group of what isn't a dial
constexpr std::string_view kDialTypes[] = {"float", "bool"};
constexpr std::string_view kCorrective  = "Modifier/Corrective";
constexpr std::string_view kHiddenGroup = "/Hidden";

std::string lowered(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return out;
}

// What a tool starts a morph's name with, which a label made of the name leaves off (the old app's
// prettyLabel: "blendShape<n>.", "morph_", "Genesis<n>[Female|Male]_" or "__"), lower case
constexpr std::string_view kBlendShapePrefix = "blendshape";
constexpr std::string_view kMorphPrefix      = "morph_";
constexpr std::string_view kGenesisPrefix    = "genesis";
constexpr std::string_view kGenders[]        = {"female", "male"};

// How long the tool's prefix `lower` (a name, lower case) starts with is; 0 for none
size_t toolPrefixOf(std::string_view lower) {
  const auto digitsFrom = [&](size_t at) {
    while(at < lower.size() && std::isdigit(static_cast<unsigned char>(lower[at])))
      ++at;
    return at;
  };
  if(lower.starts_with(kMorphPrefix))
    return kMorphPrefix.size();
  if(lower.starts_with(kBlendShapePrefix)) {
    const size_t at = digitsFrom(kBlendShapePrefix.size());
    return at < lower.size() && lower[at] == '.' ? at + 1 : 0;
  }
  if(lower.starts_with(kGenesisPrefix)) {
    size_t at = digitsFrom(kGenesisPrefix.size());
    for(const std::string_view gender : kGenders)
      if(lower.substr(at).starts_with(gender)) {
        at += gender.size();
        break;
      }
    if(at >= lower.size() || lower[at] != '_')
      return 0;
    ++at;
    return at < lower.size() && lower[at] == '_' ? at + 1 : at;
  }
  return 0;
}

std::filesystem::path pathOf(const std::string& utf8) {
  return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string stemOf(const std::string& file) {
  const std::u8string stem = pathOf(file).stem().u8string();
  return std::string(stem.begin(), stem.end());
}

// The product's folder a dial's file is in, under its figure's Morphs folder (".../Morphs/Daz 3D/Base
// Pose Head/x.dsf": "Base Pose Head")
std::string folderOf(const std::string& file) {
  std::vector<std::string_view> parts;
  for(size_t start = 0;;) {
    const size_t slash = file.find('/', start);
    parts.push_back(std::string_view(file).substr(start, slash == std::string::npos ? std::string::npos : slash - start));
    if(slash == std::string::npos)
      break;
    start = slash + 1;
  }
  constexpr size_t kProductAfterMorphs = 2;  // the vendor's folder, then the product's
  for(size_t i = 0; i < parts.size(); ++i)
    if(lowered(parts[i]) == kMorphsFolder)
      return parts.size() > i + kProductAfterMorphs + 1 ? std::string(parts[i + kProductAfterMorphs]) : std::string(kNoFolder);
  return std::string(kNoFolder);
}

// Whether a morph's name says it is a joint corrective, a controller or an HD morph's: not a dial
bool hiddenMorph(std::string_view name) {
  const std::string lower = lowered(name);
  if(std::ranges::any_of(kHiddenPrefixes, [&](std::string_view prefix) { return lower.starts_with(prefix); }))
    return true;
  if(lower.ends_with(kHdSuffix)
     || (lower.size() > kHdSuffix.size() && std::isdigit(static_cast<unsigned char>(lower.back()))
         && std::string_view(lower).substr(0, lower.size() - 1).ends_with(kHdSuffix)))
    return true;
  for(size_t at = lower.find(kHdLevel); at != std::string::npos; at = lower.find(kHdLevel, at + 1))
    if(at + kHdLevel.size() < lower.size() && std::isdigit(static_cast<unsigned char>(lower[at + kHdLevel.size()])))
      return true;
  return false;
}

// Whether a dial's file says it isn't one: hidden, a channel that isn't a number (an alias of another,
// a file to load), a corrective, or under the hidden parameter group
bool notADial(const MorphDial& dial) {
  return !dial.visible || (!dial.type.empty() && !std::ranges::contains(kDialTypes, dial.type))
         || dial.presentation == kCorrective || dial.group.starts_with(kHiddenGroup);
}

// Whether an item's own morph adjusts it (a garment's fit, a hair's style), as the old app told them from
// the plumbing of its rig and from copies of a body's dials: its name says it adjusts, or it isn't one
// of those (dson::adjustmentMorph's)
bool adjustmentMorph(std::string_view id) {
  const auto              icase = std::regex::ECMAScript | std::regex::icase | std::regex::optimize;
  static const std::regex plumbing("(^|_)(bs|cbs|ctrl|jcm|pjcm|facs)_", icase);
  static const std::regex copies("^(fbm|pbm|fhm|phm)[a-z0-9]|^fid_", icase);
  static const std::regex adjusts("loosen|expand|tighten|shrink|adjust|collision|smooth|length|style|open|close|fit(?!ness)", icase);
  const std::string text(id);
  return !(std::regex_search(text, plumbing) || std::regex_search(text, copies)) || std::regex_search(text, adjusts);
}

// What a rig's tool puts before an item's dial's name ("body_bs_LoosenNeck"), which its label leaves off
constexpr std::string_view kItemDialPrefixes[] = {"body_bs_",   "body_ctrl_", "head_bs_",
                                                  "head_ctrl_", "facs_bs_",   "facs_ctrl_"};

// An item's dial's label made of its name where its file gives none: "body_bs_LoosenNeck" is "Loosen
// Neck" (the old app's prettyMorphName)
std::string itemDialLabel(std::string_view stem) {
  const std::string lower = lowered(stem);
  for(const std::string_view prefix : kItemDialPrefixes)
    if(lower.starts_with(prefix))
      return prettyDialLabel(stem.substr(prefix.size()));
  return prettyDialLabel(stem);
}

// An item's own copy of a body's dial, which DAZ's tools give the dial's name and a tag of its own
// (kHexTag), in a file of the dial's name
const MorphDial* copyOf(const MorphIndex& copies, const MorphDial& dial) {
  if(const MorphDial* found = copies.find(dial.id))
    return found;
  if(const size_t tag = dial.id.rfind(kHexTag); tag != std::string::npos)
    if(const MorphDial* found = copies.find(std::string_view(dial.id).substr(0, tag)))
      return found;
  return dial.name.empty() ? nullptr : copies.find(dial.name);
}

// A dial's deltas as a figure keeps them, or why they couldn't be read
struct KeptDeltas {
  std::vector<std::pair<uint32_t, glm::vec3>> deltas;
  std::string                                 error;
};
// An HD morph's detail as a figure keeps it, or why it couldn't be read
struct KeptHd {
  HdMorph     morph;
  std::string error;
};

// The detail of `dial`'s HD morph, its levels up to `levels`: read the first time it is asked for, then
// kept in `kept` (its figure's)
std::shared_ptr<const KeptHd> keptHd(KeptOnce& kept, AssetStore& store, const MorphDial& dial, uint32_t levels) {
  return kept.get<KeptHd>(std::format("{}{}@{}", kHdKey, lowered(dial.hdFile), levels), [&] {
    const auto path = store.library().find(dial.hdFile);
    if(!path)
      return std::make_shared<const KeptHd>(
          KeptHd{.error = std::format("{}'s HD detail {} isn't in the library", dial.id, dial.hdFile)});
    const core::MappedFile mapped = core::MappedFile::open(*path);
    if(!mapped.ok())
      return std::make_shared<const KeptHd>(KeptHd{.error = mapped.error()});
    auto morph = readDhdm(mapped.bytes(), levels);
    if(!morph)
      return std::make_shared<const KeptHd>(KeptHd{.error = std::format("{}: {}", dial.hdFile, morph.error())});
    return std::make_shared<const KeptHd>(KeptHd{.morph = std::move(*morph)});
  });
}

// Points a job of a big mesh's fitting takes: a strand hair's hundreds of thousands of points shared
// by the background threads, a small mesh's a job alone
constexpr size_t kFitChunk = size_t(1) << 15;

// `job(from, to)` over 0 to `count` in chunks of kFitChunk, beside each other
template <class Job>
void inChunks(size_t count, Job&& job) {
  const size_t chunks = (count + kFitChunk - 1) / kFitChunk;
  core::parallelFor(chunks, core::backgroundThreads(),
                    [&](size_t c) { job(c * kFitChunk, std::min(count, (c + 1) * kFitChunk)); });
}

// What a vertex set of the figure's keeps as it is reshaped: all of it but its vertices
scene::ModelVertices shellOf(const scene::ModelVertices& was) {
  return scene::ModelVertices{.skin           = was.skin,
                              .influences     = was.influences,
                              .dualQuaternion = was.dualQuaternion,
                              .subdivision    = was.subdivision,
                              .detail         = was.detail,
                              .strands        = was.strands};
}

// `was` (a vertex set of the figure's) at `positions` (its polygon mesh's, centimetres), what doesn't
// change sharing it: a subdivision's or strand hair's cage, else its triangles made again
scene::ModelVertices remade(const scene::ModelVertices&   was,
                            const PolygonMesh&            mesh,
                            const UvSet*                  uvs,
                            size_t                        groups,
                            const std::vector<glm::vec3>& positions) {
  scene::ModelVertices out = shellOf(was);
  if(was.subdivision || was.strands) {
    out.vertices.positions.resize(positions.size());
    for(size_t p = 0; p < positions.size(); ++p)
      out.vertices.positions[p] = positions[p] * kMetresPerCentimetre;
    out.vertices.texCoords = was.vertices.texCoords;
  } else {
    PolygonMesh shaped{.positions = positions, .polygonStart = mesh.polygonStart, .corners = mesh.corners, .materialOf = mesh.materialOf};
    out.vertices = triangulate(shaped, uvs, groups, kMetresPerCentimetre).vertices;
  }
  return out;
}
}  // namespace

std::string prettyDialLabel(std::string_view name) {
  const std::string_view rest = name.substr(toolPrefixOf(lowered(name)));
  std::string            out;
  for(size_t i = 0; i < rest.size(); ++i) {
    const char c = rest[i];
    if(c == '_') {
      if(out.empty() || out.back() != ' ')
        out.push_back(' ');  // a run of them is one space
      continue;
    }
    // a word in camelCase: a capital after a small letter starts the next
    if(i > 0 && std::isupper(static_cast<unsigned char>(c)) && std::islower(static_cast<unsigned char>(rest[i - 1])))
      out.push_back(' ');
    out.push_back(c);
  }
  const size_t first = out.find_first_not_of(" \t"), last = out.find_last_not_of(" \t");
  return first == std::string::npos ? std::string(name) : out.substr(first, last - first + 1);  // nothing left: the name
}

/// What a figure's body made of its files, which every figure of it shares whatever it wears: its Morphs
/// folder's index, its body sliders, every formula (each kept here: the graph points into them), what
/// it read the first time it was used, and the body at rest as a surface items are fitted to
struct EditableFigure::Body {
  std::shared_ptr<const MorphIndex>          index;        // its Morphs folder's; none without one
  std::vector<MorphDial>                     extra;        // its body sliders, numbered after the index's dials
  std::vector<std::shared_ptr<const Deltas>> extraDeltas;  // a body slider's deltas, one an extra
  std::vector<Formula>                       rigFormulas;  // its skeleton's
  std::vector<Formula>                       formulas;     // its body sliders'
  ChannelGraph                               graph;        // every formula, limit and own value
  // what fitting needs, made the first time something is fitted
  mutable std::once_flag                surfaceOnce;
  mutable std::vector<Limb>             bodyLimbs;
  mutable std::vector<glm::uvec3>       triangles;
  mutable std::unique_ptr<SurfaceIndex> surface;
  // what it reads the first time it is used and keeps while a figure of it lives (its dials' deltas,
  // its HD morphs' detail, what its items are bound by): not the store's, which outlives every document
  mutable KeptOnce kept;

  size_t count() const { return (index ? index->dials.size() : 0) + extra.size(); }
};

EditableFigure::EditableFigure(AssetStore& store, Parts parts)
    : m_parts(std::move(parts)) {
  auto body = std::make_shared<Body>();
  if(!m_parts.morphFolder.empty())
    body->index = indexMorphs(store, m_parts.morphFolder);
  // its body sliders, where its body has what they need
  if(!m_parts.meshes.empty())
    for(BodySlider& slider :
        bodySliders(m_parts.rig, m_parts.meshes.front().mesh->positions, m_parts.bodySkin, body->index.get())) {
      body->extra.push_back(std::move(slider.dial));
      body->extraDeltas.push_back(slider.deltas.empty() ? nullptr : std::make_shared<const Deltas>(std::move(slider.deltas)));
      std::ranges::move(slider.formulas, std::back_inserter(body->formulas));
    }
  // every formula, limit and own value; the formulas live as long as the body does
  body->rigFormulas = m_parts.rig.formulas;
  for(const Formula& formula : body->rigFormulas)
    body->graph.add(formula);
  if(body->index)
    for(const Formula& formula : body->index->formulas)
      body->graph.add(formula);
  for(const Formula& formula : body->formulas)
    body->graph.add(formula);
  m_body = body;
  for(uint32_t d = 0; d < m_body->count(); ++d) {
    const MorphDial& each = dial(d);
    const ChannelKey key  = channelKey(each.id, kDialValue);
    if(each.value != 0.0f)
      body->graph.own[key] = each.value;
    if(each.limits)
      body->graph.limits[key] = *each.limits;
  }
  for(const auto& [id, value] : m_parts.own)
    body->graph.own[channelKey(id, kDialValue)] = value;
  wear(store);
}

EditableFigure::EditableFigure(AssetStore& store, const EditableFigure& body, Parts parts)
    : m_parts(std::move(parts))
    , m_body(body.m_body) {
  wear(store);
}

EditableFigure::~EditableFigure() = default;

void EditableFigure::wear(AssetStore& store) {
  const size_t count = m_body->count();
  // what its items hold of their own: their copies of its dials, and which of its dials they copy
  for(const WornMesh& worn : m_parts.worn)
    m_copies.push_back(worn.morphFolder.empty() ? nullptr : indexMorphs(store, worn.morphFolder));
  m_copied.assign(count, 0);
  for(uint32_t d = 0; d < count; ++d)
    for(size_t w = 0; w < m_parts.worn.size() && !m_copied[d]; ++w)
      m_copied[d] = copyFor(w, d) ? 1 : 0;
  // the dials with deltas that move with none of the user's: driven by a formula, or standing off 0
  const ChannelGraph& graph = m_body->graph;
  for(uint32_t d = 0; d < count; ++d) {
    const MorphDial& each = dial(d);
    const ChannelKey key  = channelKey(each.id, kDialValue);
    const auto       own  = graph.own.find(key);
    float            base = own == graph.own.end() ? 0.0f : own->second;
    if(each.limits)
      base = std::clamp(base, each.limits->first, each.limits->second);
    if((each.vertexCount > 0 || m_copied[d]) && (graph.into.contains(key) || base != 0.0f))
      m_meshDials.push_back(d);
  }
  nameDials();
  nameItemDials();
  findItemCorrectives();
  m_poseRig = std::make_shared<const PoseRig>(poseRigOf(m_parts.rig, m_parts.root, m_parts.itemBones));
}

const MorphDial& EditableFigure::dial(uint32_t d) const {
  const size_t indexed = m_body->index ? m_body->index->dials.size() : 0;
  return d < indexed ? m_body->index->dials[d] : m_body->extra[d - indexed];
}

const MorphDial* EditableFigure::copyFor(size_t w, uint32_t d) const {
  const size_t bodyCount = m_parts.meshes.empty() ? 0 : m_parts.meshes.front().mesh->positions.size();
  const size_t indexed   = m_body->index ? m_body->index->dials.size() : 0;
  // a body slider is the app's own: no item has a copy of it
  if(!m_copies[w] || bodyCount == 0 || d >= indexed)
    return nullptr;
  const MorphDial& each = dial(d);
  if(each.vertexCount != bodyCount && each.vertexCount != 0)
    return nullptr;  // a dial for another of its meshes
  const MorphDial* copy = copyOf(*m_copies[w], each);
  return copy && copy->vertexCount == m_parts.worn[w].mesh->positions.size() ? copy : nullptr;
}

void EditableFigure::nameItemDials() {
  // an item's own dial in its Morphs folder: one of its mesh's, not a copy of a dial the figure has, not
  // a corrective or what its file hides, and one that adjusts it (adjustmentMorph); by its file's stem
  // and the item's key, a dial of the stem once an item whatever meshes of it it moves
  std::map<std::pair<uint32_t, std::string>, uint32_t> byStem;  // (item, stem) -> item dial
  for(uint32_t w = 0; w < m_parts.worn.size(); ++w) {
    const WornMesh& worn = m_parts.worn[w];
    if(!m_copies[w] || worn.owner >= m_parts.items.size())
      continue;
    const Item& item = m_parts.items[worn.owner];
    for(uint32_t c = 0; c < m_copies[w]->dials.size(); ++c) {
      const MorphDial&  own  = m_copies[w]->dials[c];
      const std::string stem = stemOf(own.file);
      if(own.vertexCount != worn.mesh->positions.size() || notADial(own) || hiddenMorph(stem) || hiddenMorph(own.id)
         || !adjustmentMorph(stem) || find(own.id) || find(stem))
        continue;
      const auto [at, added] = byStem.try_emplace({worn.owner, lowered(stem)}, uint32_t(m_itemDials.size()));
      if(added) {
        float loaded = own.value;
        for(const auto& [id, value] : item.own)
          if(id == own.id)
            loaded = value;
        ItemDial listed{.name   = std::format("{}@{}", stem, item.key),
                        .label  = own.label.empty() ? itemDialLabel(stem) : own.label,
                        .item   = worn.owner,
                        .min    = std::max(-kSliderLimit, own.min),
                        .max    = std::min(kSliderLimit, own.max),
                        .loaded = loaded};
        if(listed.max <= listed.min)
          listed.max = listed.min + kEmptyRangeSpan;
        m_itemDials.push_back(std::move(listed));
        m_itemDialMoves.emplace_back();
      }
      m_itemDialMoves[at->second].emplace_back(w, c);
    }
  }
}

void EditableFigure::findItemCorrectives() {
  // a worn mesh's own morph that is a joint corrective (hidden by its name: the old app's
  // addItemCorrectives), of its mesh, that the figure has no dial of its name for (one it has moves the
  // item through its copy already), and that formulas drive
  for(uint32_t w = 0; w < m_parts.worn.size(); ++w) {
    if(!m_copies[w])
      continue;
    const MorphIndex&                                           index = *m_copies[w];
    std::unordered_map<ChannelKey, std::vector<const Formula*>> into;
    for(const Formula& formula : index.formulas)
      into[formula.output].push_back(&formula);
    for(uint32_t c = 0; c < index.dials.size(); ++c) {
      const MorphDial&  own  = index.dials[c];
      const std::string stem = stemOf(own.file);
      if(own.vertexCount != m_parts.worn[w].mesh->positions.size() || !(hiddenMorph(stem) || hiddenMorph(own.id)))
        continue;
      const size_t      tag  = stem.rfind(kHexTag);
      const std::string name = tag == std::string::npos ? stem : stem.substr(0, tag);  // a transfer's tag off
      if(find(name) || find(own.id))
        continue;
      const ChannelKey key    = channelKey(own.id, kDialValue);
      const auto       driven = into.find(key);
      if(driven == into.end())
        continue;
      m_itemCorrectives.push_back(
          {.worn = w, .dial = c, .key = key, .formulas = driven->second, .limits = own.limits, .value = own.value});
    }
  }
}

void EditableFigure::nameDials() {
  const size_t indexed = m_body->index ? m_body->index->dials.size() : 0;
  const size_t count   = indexed + m_body->extra.size();
  // the dials the figure's file sets, by id
  std::unordered_set<std::string> own;
  for(const auto& [id, value] : m_parts.own)
    own.insert(id);
  // each file's first dial goes by the file's name, as the old app listed a Morphs folder; one the
  // figure's file sets by its id, as a scene names it; another of its file by its id
  std::unordered_set<std::string> files;
  m_names.resize(count);
  std::vector<uint8_t> listed(count, 0);
  for(uint32_t d = 0; d < count; ++d) {
    const MorphDial& each      = dial(d);
    const bool       first     = d < indexed && files.insert(lowered(each.file)).second;
    const bool       character = own.contains(each.id);
    m_names[d]                 = d >= indexed || character ? each.id : first ? stemOf(each.file) : each.id;
    listed[d]                  = !notADial(each) && (d >= indexed || character || (first && !hiddenMorph(m_names[d])));
    m_byName.try_emplace(lowered(m_names[d]), d);
  }
  for(uint32_t d = 0; d < count; ++d) {
    if(!listed[d])
      continue;
    const MorphDial& each = dial(d);
    // a switch (off 0 untouched) moves what reads it, whatever its own file holds
    DialInfo info{.name         = m_names[d],
                  .label        = each.label.empty() ? prettyDialLabel(m_names[d]) : each.label,
                  .folder       = d >= indexed ? std::string(kBodySliderFolder) : folderOf(each.file),
                  .group        = each.group,
                  .region       = each.region,
                  .presentation = each.presentation,
                  .min          = std::max(-kSliderLimit, each.min),
                  .max          = std::min(kSliderLimit, each.max),
                  .rest         = each.value,
                  .loaded       = each.value,
                  .character    = own.contains(each.id),
                  .moves        = each.vertexCount > 0 || each.formulas || each.value != 0.0f};
    for(const auto& [id, value] : m_parts.own)
      if(id == each.id)
        info.loaded = value;
    if(info.max <= info.min)
      info.max = info.min + kEmptyRangeSpan;  // a range of nothing is no slider
    // the items with a copy of their own of it, which it moves: also a dial whose deltas only they hold
    for(size_t w = 0; w < m_parts.worn.size(); ++w)
      if(copyFor(w, d) && !std::ranges::contains(info.items, m_parts.worn[w].item))
        info.items.push_back(m_parts.worn[w].item);
    m_listed.push_back(std::move(info));
    m_listedDial.push_back(d);
  }
}

std::optional<uint32_t> EditableFigure::find(std::string_view name) const {
  if(const auto found = m_byName.find(lowered(name)); found != m_byName.end())
    return found->second;
  if(m_body->index)
    if(const MorphDial* found = m_body->index->find(name))
      return uint32_t(found - m_body->index->dials.data());
  return std::nullopt;
}

std::string EditableFigure::nameOf(std::string_view name) const {
  if(const auto d = find(name))
    return m_names[*d];
  const auto i = name.find('@') != std::string_view::npos ? findItemDial(name) : std::nullopt;
  return i ? m_itemDials[*i].name : std::string();
}

std::optional<uint32_t> EditableFigure::itemOf(std::string_view key) const {
  for(uint32_t i = 0; i < m_parts.items.size(); ++i)
    if(m_parts.items[i].key == key)
      return i;
  return std::nullopt;
}

std::optional<uint32_t> EditableFigure::findItemDial(std::string_view name) const {
  const std::string lower = lowered(name);
  for(uint32_t i = 0; i < m_itemDials.size(); ++i)
    if(lowered(m_itemDials[i].name) == lower)
      return i;
  // a file from before items kept their keys names one by the key it had then: the one item with a
  // dial of that stem is meant, whatever its key is now
  const size_t at = lower.rfind('@');
  if(at == std::string::npos)
    return std::nullopt;
  const std::string_view  stem(std::string_view(lower).substr(0, at + 1));
  std::optional<uint32_t> found;
  for(uint32_t i = 0; i < m_itemDials.size(); ++i)
    if(lowered(m_itemDials[i].name).starts_with(stem)) {
      if(found && m_itemDials[*found].item != m_itemDials[i].item)
        return std::nullopt;  // of several items: the key is all there is to go by
      found = i;
    }
  return found;
}

int EditableFigure::subdivision() const {
  for(const OwnMesh& own : m_parts.meshes)
    if(own.subdivision)
      return int(own.subdivision->levels.size());
  return 0;
}

std::vector<std::string> EditableFigure::named(DialValues& values) const {
  DialValues               out;
  std::vector<std::string> missing;
  for(const auto& [name, value] : values)
    if(const auto d = find(name))
      out[m_names[*d]] = value;
    else if(const auto i = name.find('@') != std::string::npos ? findItemDial(name) : std::nullopt)
      out[m_itemDials[*i].name] = value;  // an item's own, under the key its item has now
    else
      missing.push_back(name);
  // kept as they came, after those it has: a name it hasn't is no dial's, so none of them takes its place
  for(const std::string& name : missing)
    out.try_emplace(name, values.find(name)->second);
  values = std::move(out);
  return missing;
}

std::optional<float> EditableFigure::loadedValue(std::string_view name) const {
  const auto d = find(name);
  if(!d) {
    const auto i = name.find('@') != std::string_view::npos ? findItemDial(name) : std::nullopt;
    return i ? std::optional(m_itemDials[*i].loaded) : std::nullopt;
  }
  for(const auto& [id, value] : m_parts.own)
    if(id == dial(*d).id)
      return value;
  return dial(*d).value;
}

DialValues EditableFigure::restValues() const {
  DialValues out;
  for(const auto& [id, value] : m_parts.own)
    if(const auto d = find(id))
      out[m_names[*d]] = dial(*d).value;
  return out;
}

std::expected<std::shared_ptr<const EditableFigure::Deltas>, std::string> EditableFigure::deltasOf(AssetStore& store,
                                                                                                   uint32_t    d,
                                                                                                   std::atomic<size_t>& read) const {
  const size_t indexed = m_body->index ? m_body->index->dials.size() : 0;
  if(d >= indexed) {
    if(const auto& made = m_body->extraDeltas[d - indexed])
      return made;
    return std::make_shared<const Deltas>();
  }
  if(dial(d).vertexCount == 0)
    return std::make_shared<const Deltas>();  // a controller: its deltas, if any, are its items' copies'
  return keptDeltas(store, dial(d), read);
}

std::expected<std::shared_ptr<const EditableFigure::Deltas>, std::string> EditableFigure::keptDeltas(AssetStore& store,
                                                                                                     const MorphDial& dial,
                                                                                                     std::atomic<size_t>& read) const {
  const auto kept = m_body->kept.get<KeptDeltas>(std::format("{}{}#{}", kDeltasKey, lowered(dial.file), dial.id), [&] {
    ++read;
    auto deltas = readDeltas(store, dial);
    return std::make_shared<const KeptDeltas>(deltas ? KeptDeltas{.deltas = std::move(*deltas)} :
                                                       KeptDeltas{.error = deltas.error()});
  });
  if(!kept->error.empty())
    return std::unexpected(kept->error);
  return std::shared_ptr<const Deltas>(kept, &kept->deltas);
}

const SurfaceIndex& EditableFigure::surface() const {
  // the body's: every figure of it has the same body and the same bones under it
  const Body& shared = *m_body;
  std::call_once(shared.surfaceOnce, [&] {
    const OwnMesh&          body      = m_parts.meshes.front();
    const std::vector<Limb> boneLimbs = limbsOf(m_parts.rig);
    shared.bodyLimbs.resize(body.strongest.size());
    for(size_t v = 0; v < shared.bodyLimbs.size(); ++v)
      shared.bodyLimbs[v] = boneLimbs[body.strongest[v]];
    shared.triangles = trianglesOf(*body.mesh);
    shared.surface   = std::make_unique<SurfaceIndex>(body.mesh->positions, shared.triangles, shared.bodyLimbs);
  });
  return *shared.surface;
}

std::shared_ptr<const std::vector<SurfacePoint>> EditableFigure::bindingOf(AssetStore& store, size_t w) const {
  const OwnMesh&      body = m_parts.meshes.front();
  const WornMesh&     worn = m_parts.worn[w];
  const std::string   key  = std::format("{}{}|{}", kBindingKey, body.geometry, worn.geometry);
  const SurfaceIndex& on   = surface();
  const auto          bind = [&] {
    const std::vector<Limb> boneLimbs = limbsOf(m_parts.rig);
    std::vector<Limb>       limbs(worn.strongest.size());
    for(size_t v = 0; v < limbs.size(); ++v)
      limbs[v] = boneLimbs[worn.strongest[v]];
    return bindToSurface(on, worn.mesh->positions, limbs);
  };
  return m_body->kept.get<std::vector<SurfacePoint>>(key, [&] {
    const uint64_t bodies = body.mesh->positions.size(), points = worn.mesh->positions.size();
    // the disk cache's, where it holds them for the two geometries' files as they are
    const auto stampOfGeometry = [&](const std::string& geometry) -> std::optional<FileStamp> {
      const auto file = store.library().find(std::string_view(geometry).substr(0, geometry.rfind('#')));
      return file ? stampOf(*file) : std::nullopt;
    };
    const auto bodyStamp = stampOfGeometry(body.geometry), wornStamp = stampOfGeometry(worn.geometry);
    if(store.cacheFolder().empty() || !bodyStamp || !wornStamp)
      return std::make_shared<const std::vector<SurfacePoint>>(bind());
    const std::filesystem::path cache = cacheFile(store.cacheFolder(), kBindingCache, key);
    if(const auto bytes = readCache(cache)) {
      CacheReader               in(*bytes, kBindingCacheVersion, key);
      FileStamp                 heldBody, heldWorn;
      uint64_t                  heldBodies = 0;
      std::vector<SurfacePoint> bound;
      if(in.get(heldBody) && in.get(heldWorn) && in.get(heldBodies) && in.getAll(bound, points) && in.done()
         && heldBody == *bodyStamp && heldWorn == *wornStamp && heldBodies == bodies && bound.size() == points
         && std::ranges::all_of(bound, [&](const SurfacePoint& p) {
              return glm::all(glm::lessThan(glm::u64vec3(p.corners), glm::u64vec3(bodies)));
            }))
        return std::make_shared<const std::vector<SurfacePoint>>(std::move(bound));
    }
    std::vector<SurfacePoint> bound = bind();
    CacheWriter               kept(kBindingCacheVersion, key);
    kept.put(*bodyStamp);
    kept.put(*wornStamp);
    kept.put(bodies);
    kept.putAll(std::span<const SurfacePoint>(bound));
    writeCache(cache, kept.bytes());
    return std::make_shared<const std::vector<SurfacePoint>>(std::move(bound));
  });
}

std::shared_ptr<const std::vector<uint32_t>> EditableFigure::cornersOf(size_t w, const std::vector<SurfacePoint>& binding) const {
  const std::string key = std::format("{}{}|{}", kCornersKey, m_parts.meshes.front().geometry, m_parts.worn[w].geometry);
  return m_body->kept.get<std::vector<uint32_t>>(key, [&] {
    // a mark a body vertex, not a sort of a strand hair's millions of corners
    std::vector<uint8_t> bound(m_parts.meshes.front().mesh->positions.size(), 0);
    for(const SurfacePoint& point : binding)
      for(glm::length_t c = 0; c < 3; ++c)
        if(point.weights[c] != 0.0f && point.corners[c] < bound.size())
          bound[point.corners[c]] = 1;
    std::vector<uint32_t> corners;
    for(uint32_t v = 0; v < bound.size(); ++v)
      if(bound[v])
        corners.push_back(v);
    return std::make_shared<const std::vector<uint32_t>>(std::move(corners));
  });
}

const std::vector<SurfacePoint>& EditableFigure::itemJoints() const {
  std::call_once(m_jointsOnce, [this] {
    const std::vector<Limb> boneLimbs = limbsOf(m_parts.rig);
    std::vector<glm::vec3>  joints;
    std::vector<Limb>       limbs;
    for(const uint32_t b : m_parts.itemBones) {
      joints.push_back(m_parts.rig.bones[b].center);
      limbs.push_back(boneLimbs[b]);
    }
    m_itemJoints = bindToSurface(surface(), joints, limbs);
  });
  return m_itemJoints;
}

Reshaped EditableFigure::reshape(AssetStore&         store,
                                 const ShapeValues&  values,
                                 const scene::Model& current,
                                 const Shape*        made,
                                 std::stop_token     stop) const {
  const AssetStore::InUse inUse(store);  // the files read for it let go once it is made
  Reshaped                out{.model = current};
  auto                    shape = std::make_shared<Shape>();
  shape->values                 = values;
  const auto      note          = [&](std::string text) { out.notes.push_back(std::move(text)); };
  const Skeleton& rest          = m_parts.rig;
  // each step's time, ended as the next begins
  auto       stepped = std::chrono::steady_clock::now();
  const auto step    = [&](double Reshaped::Steps::* into) {
    const auto now = std::chrono::steady_clock::now();
    out.steps.*into += std::chrono::duration<double, std::milli>(now - stepped).count();
    stepped = now;
  };

  // every channel: the graph's, the user's dials and the bones' channels (the files', the values' over
  // them) over it
  // (a dial it hasn't, kept to be saved back, shapes nothing: its load said so, named())
  ChannelValues         channels(&m_body->graph);
  std::vector<uint32_t> candidates = m_meshDials;
  for(const auto& [name, value] : values.dials)
    if(const auto d = find(name)) {
      channels.setOwn(channelKey(dial(*d).id, kDialValue), value);
      if(dial(*d).vertexCount > 0 || m_copied[*d])
        candidates.push_back(*d);
    }
  std::vector<BoneChannels> bones;
  for(const Bone& bone : rest.bones)
    bones.push_back(bone.channels);
  size_t strays = 0;
  for(const PoseValue& value : values.pose) {
    const auto bone = rest.find(value.bone);
    if(float* to = bone ? bones[*bone].at(value.motion, value.axis) : nullptr)
      *to = value.value;
    else
      ++strays;
  }
  if(strays > 0)
    note(std::format("{} of its pose's values are for bones or channels it hasn't", strays));
  if(rest.unread > 0)
    note(std::format("{} of its skeleton's formulas aren't evaluated yet", rest.unread));
  giveOwn(rest, bones, channels);
  // what it wears of its own that its bones drive: its items' joint correctives
  for(const ItemCorrective& corrective : m_itemCorrectives) {
    for(const Formula* formula : corrective.formulas)
      channels.add(*formula);
    if(corrective.value != 0.0f)
      channels.setOwn(corrective.key, corrective.value);
    if(corrective.limits)
      channels.setLimits(corrective.key, corrective.limits->first, corrective.limits->second);
  }

  // the dials that move a mesh, and their weights, in their order; their deltas, those not read yet
  // read beside each other
  std::ranges::sort(candidates);
  const auto [unique, tail] = std::ranges::unique(candidates);
  candidates.erase(unique, tail);
  std::vector<std::pair<uint32_t, float>> moving;
  for(const uint32_t d : candidates)
    if(const float weight = channels.value(channelKey(dial(d).id, kDialValue)); std::abs(weight) >= kLeastDialValue)
      moving.emplace_back(d, weight);
  step(&Reshaped::Steps::channels);
  core::throwIfStopped(stop);
  std::vector<std::shared_ptr<const Deltas>> deltas(moving.size());
  std::vector<std::string>                   failed(moving.size());
  std::atomic<size_t>                        read{0};
  core::parallelFor(moving.size(), core::backgroundThreads(), [&](size_t i) {
    core::throwIfStopped(stop);
    if(auto got = deltasOf(store, moving[i].first, read))
      deltas[i] = std::move(*got);
    else
      failed[i] = std::move(got.error());
  });
  for(std::string& problem : failed)
    if(!problem.empty())
      note(std::move(problem));
  out.read = read;
  step(&Reshaped::Steps::read);

  // its own meshes, each from rest by the deltas of each dial for a mesh of its size, times the dial's
  // weight; its SubD ones with their HD dials' detail
  const size_t meshCount = m_parts.meshes.size();
  shape->meshes.resize(meshCount);
  shape->detail.resize(meshCount);
  for(size_t m = 0; m < meshCount; ++m) {
    const OwnMesh&         own       = m_parts.meshes[m];
    std::vector<glm::vec3> positions = own.mesh->positions;
    for(size_t i = 0; i < moving.size(); ++i) {
      const auto& [d, weight] = moving[i];
      if(dial(d).vertexCount != positions.size() || !deltas[i])
        continue;
      for(const auto& [vertex, delta] : *deltas[i])
        if(vertex < positions.size())
          positions[vertex] += weight * delta;
      ++out.shapedBy;
    }
    std::vector<std::pair<uint32_t, float>> hd;
    if(own.subdivision)
      for(const auto& [d, weight] : moving)
        if(dial(d).vertexCount == positions.size() && !dial(d).hdFile.empty())
          hd.emplace_back(d, weight);
    const bool                  samePositions = made && m < made->meshes.size() && made->meshes[m] == positions;
    const bool                  sameDetail    = made && m < made->detail.size() && made->detail[m] == hd;
    const scene::ModelVertices& was           = current.vertices[own.set];
    if(sameDetail)
      out.detailedBy += hd.size();
    if(samePositions && sameDetail)
      ++out.kept;
    else {
      scene::ModelVertices next = remade(was, *own.mesh, own.uvs.get(), own.groups, positions);
      if(!sameDetail) {
        next.detail.reset();
        auto detail = std::make_shared<scene::SubdivisionDetail>();
        for(const auto& [d, weight] : hd) {
          const auto kept = keptHd(m_body->kept, store, dial(d), uint32_t(own.subdivision->levels.size()));
          if(!kept->error.empty()) {
            note(kept->error);
            continue;
          }
          if(kept->morph.faceCount != own.mesh->polygonCount()) {
            note(std::format("{}'s HD detail is for a mesh of {} faces, not {}", dial(d).id, kept->morph.faceCount,
                             own.mesh->polygonCount()));
            continue;
          }
          if(const size_t dropped = addDetail(*detail, *own.subdivision, *own.mesh, kept->morph, weight * kMetresPerCentimetre);
             dropped > 0)
            note(std::format("{} of {}'s HD edits are for faces its mesh hasn't", dropped, dial(d).id));
          ++out.detailedBy;
        }
        if(!detail->levels.empty())
          next.detail = std::move(detail);
      }
      out.model.vertices.replace(own.set, std::move(next));
    }
    shape->meshes[m] = std::move(positions);
    shape->detail[m] = std::move(hd);
    core::throwIfStopped(stop);
  }
  step(&Reshaped::Steps::shaped);

  // what it wears, fitted to its shape as DAZ Studio's auto-follow fits it: each vertex bound to the
  // closest point of the body at rest (of its own limb), and moved as that point is by the body's dials,
  // but by the item's own copy of a dial where it has one (a character's head for her eyes); a rigid
  // group (an eyeball) as one block
  const size_t           wornCount = m_parts.worn.size();
  std::vector<glm::vec3> shift;
  std::vector<uint8_t> changed;  // the body's vertices that moved since `made`; not vector<bool>: read beside each other
  bool anyChanged = false;
  if(meshCount > 0) {
    const std::vector<glm::vec3>& body = shape->meshes.front();
    const std::vector<glm::vec3>& from = m_parts.meshes.front().mesh->positions;
    shift.resize(body.size());
    changed.assign(body.size(), made && !made->meshes.empty() && made->meshes.front().size() == body.size() ? 0 : 1);
    for(size_t v = 0; v < body.size(); ++v) {
      shift[v] = body[v] - from[v];
      if(!changed[v] && body[v] != made->meshes.front()[v])
        changed[v] = 1;
      anyChanged = anyChanged || changed[v];
    }
  }
  shape->own.resize(wornCount);
  // the items' own dials (a garment's fit, a hair's style), where they are off nothing: the user's,
  // else where their item's file stands them; each worn mesh's, by its own copies' index
  std::vector<std::vector<std::pair<uint32_t, float>>> itemOwn(wornCount);
  std::vector<float>                                   itemWeights(m_itemDials.size());
  for(uint32_t i = 0; i < m_itemDials.size(); ++i)
    itemWeights[i] = m_itemDials[i].loaded;
  for(const auto& [name, value] : values.dials)
    if(name.find('@') != std::string::npos)
      if(const auto i = findItemDial(name))
        itemWeights[*i] = value;
  for(uint32_t i = 0; i < m_itemDials.size(); ++i)
    if(const float weight = itemWeights[i]; std::abs(weight) >= kLeastDialValue)
      for(const auto& [w, c] : m_itemDialMoves[i])
        itemOwn[w].emplace_back(c, weight);
  // its items' joint correctives, as the bones drive them
  for(const ItemCorrective& corrective : m_itemCorrectives)
    if(const float weight = channels.value(corrective.key); std::abs(weight) >= kLeastDialValue)
      itemOwn[corrective.worn].emplace_back(corrective.dial, weight);
  std::vector<std::optional<scene::ModelVertices>> fitted(wornCount);
  std::vector<std::vector<std::string>>            wornNotes(wornCount);
  std::atomic<size_t>                              shapedBy{0}, kept{0};
  if(!moving.empty() && meshCount > 0 && wornCount > 0)
    (void)surface();  // made once, before the items ask for it beside each other
  core::parallelFor(wornCount, core::backgroundThreads(), [&](size_t w) {
    core::throwIfStopped(stop);
    const WornMesh& worn  = m_parts.worn[w];
    const size_t    count = worn.mesh->positions.size();
    // its own copies of the body's dials that move it
    std::vector<std::pair<uint32_t, float>> own;
    std::vector<size_t>                     copied;  // into `moving`
    if(m_copies[w] && meshCount > 0)
      for(size_t i = 0; i < moving.size(); ++i) {
        const auto& [d, weight] = moving[i];
        const MorphDial* copy   = m_copied[d] ? copyFor(w, d) : nullptr;
        if(!copy)
          continue;
        own.emplace_back(uint32_t(copy - m_copies[w]->dials.data()), weight);
        copied.push_back(i);
      }
    // then its own dials, which add to where it is fitted
    own.insert(own.end(), itemOwn[w].begin(), itemOwn[w].end());
    const bool sameOwn = made && w < made->own.size() && made->own[w] == own;
    // what it is bound to, where the body moved under it at all; kept as it was where none of the
    // body's vertices it is bound to moved, and its own copies didn't
    std::shared_ptr<const std::vector<SurfacePoint>> binding;
    if(meshCount > 0 && !moving.empty() && (anyChanged || !sameOwn))
      binding = bindingOf(store, w);
    if(sameOwn) {
      bool moved = anyChanged;
      if(moved && binding)
        moved = std::ranges::any_of(*cornersOf(w, *binding), [&](uint32_t corner) { return changed[corner] != 0; });
      if(!moved) {
        ++kept;
        shape->own[w] = std::move(own);
        return;
      }
    }
    // each vertex as the body under it moves, but by its own copy where it has one
    std::vector<glm::vec3> followed, mine;
    if(binding) {
      std::vector<glm::vec3> projected = shift;
      for(size_t k = 0; k < copied.size(); ++k) {
        const size_t i      = copied[k];
        const float  weight = moving[i].second;
        auto         theirs = keptDeltas(store, m_copies[w]->dials[own[k].first], read);
        if(!theirs || !deltas[i]) {
          wornNotes[w].push_back(theirs ? std::string() : theirs.error());
          continue;
        }
        mine.resize(count, glm::vec3(0.0f));
        for(const auto& [vertex, delta] : **theirs)
          if(vertex < count)
            mine[vertex] += weight * delta;
        for(const auto& [vertex, delta] : *deltas[i])
          if(vertex < projected.size())
            projected[vertex] -= weight * delta;
        ++shapedBy;
      }
      followed.resize(count);
      inChunks(count, [&](size_t from, size_t to) {
        for(size_t v = from; v < to; ++v)
          followed[v] = moveOf((*binding)[v], projected);
      });
      if(worn.rigidity)
        holdRigid(*worn.rigidity, followed);
    }
    for(size_t k = copied.size(); k < own.size(); ++k) {
      auto theirs = keptDeltas(store, m_copies[w]->dials[own[k].first], read);
      if(!theirs) {
        wornNotes[w].push_back(theirs.error());
        continue;
      }
      mine.resize(count, glm::vec3(0.0f));
      for(const auto& [vertex, delta] : **theirs)
        if(vertex < count)
          mine[vertex] += own[k].second * delta;
      ++shapedBy;
    }
    const auto at = [&](size_t v) {
      glm::vec3 p = worn.mesh->positions[v];
      if(!followed.empty())
        p += followed[v];
      if(!mine.empty())
        p += mine[v];
      return p;
    };
    const scene::ModelVertices& was = current.vertices[worn.set];
    if(was.subdivision || was.strands) {
      // its cage, metres, made beside each other: a strand hair's is hundreds of thousands of points
      scene::ModelVertices next = shellOf(was);
      next.vertices.positions.resize(count);
      inChunks(count, [&](size_t from, size_t to) {
        for(size_t v = from; v < to; ++v)
          next.vertices.positions[v] = at(v) * kMetresPerCentimetre;
      });
      fitted[w] = std::move(next);
    } else {
      std::vector<glm::vec3> positions(count);
      for(size_t v = 0; v < count; ++v)
        positions[v] = at(v);
      fitted[w] = remade(was, *worn.mesh, worn.uvs.get(), worn.groups, positions);
    }
    shape->own[w] = std::move(own);
  });
  for(size_t w = 0; w < wornCount; ++w) {
    for(std::string& problem : wornNotes[w])
      if(!problem.empty())
        note(std::move(problem));
    if(fitted[w]) {
      out.model.vertices.replace(m_parts.worn[w].set, std::move(*fitted[w]));
      out.fitted += moving.empty() ? 0 : 1;
    }
  }
  out.shapedBy += shapedBy;
  out.kept += kept;
  out.read = read;
  step(&Reshaped::Steps::fitted);

  // its joints where its formulas move them, an item's own bones (a skirt's) where the body under them
  // went; each bone's node at rest in its parent, every skin bound at its joints' centres
  Skeleton rig = rest;
  moveJoints(rig, channels);
  if(meshCount > 0 && !m_parts.itemBones.empty() && !moving.empty()) {
    const std::vector<SurfacePoint>& under = itemJoints();
    for(size_t k = 0; k < under.size(); ++k)
      rig.bones[m_parts.itemBones[k]].center += moveOf(under[k], shift);
  }
  for(size_t b = 0; b < rig.bones.size() && b + 1 < out.model.nodes.size(); ++b) {
    const Bone&     bone         = rig.bones[b];
    const glm::vec3 parent       = bone.parent ? rig.bones[*bone.parent].center : glm::vec3(0.0f);
    out.model.nodes[b + 1].local = glm::translate(glm::mat4(1.0f), (bone.center - parent) * kMetresPerCentimetre);
  }
  for(scene::Skin& skin : out.model.skins)
    for(size_t j = 0; j < skin.joints.size(); ++j)
      if(skin.joints[j] >= 1 && skin.joints[j] - 1 < rig.bones.size())
        skin.inverseBinds[j] = glm::translate(glm::mat4(1.0f), -rig.bones[skin.joints[j] - 1].center * kMetresPerCentimetre);
  const std::vector<BoneChannels> driven = drivenChannels(rig, channels);
  const std::vector<glm::mat4>    locals = boneLocals(rig, driven, kMetresPerCentimetre);
  out.pose                               = {out.model.nodes.empty() ? glm::mat4(1.0f) : out.model.nodes[0].local};
  out.pose.insert(out.pose.end(), locals.begin(), locals.end());
  shape->bones.reserve(rig.bones.size());
  for(size_t b = 0; b < rig.bones.size(); ++b)
    shape->bones.push_back({.center = rig.bones[b].center, .orientation = rig.bones[b].orientation, .channels = driven[b]});

  // each listed dial as applied
  shape->applied.reserve(m_listedDial.size());
  for(const uint32_t d : m_listedDial)
    shape->applied.push_back(channels.value(channelKey(dial(d).id, kDialValue)));
  out.shape = std::move(shape);
  step(&Reshaped::Steps::posed);
  return out;
}

}  // namespace fv::daz
