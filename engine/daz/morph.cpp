#include "engine/daz/morph.hpp"

#include "engine/core/parallel.hpp"
#include "engine/daz/disk_cache.hpp"
#include "engine/daz/rig.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <set>
#include <unordered_map>

namespace fv::daz {

namespace {
// what a morph file's name ends with
constexpr std::string_view kMorphExtension = ".dsf";
// what remember() keeps a folder's index under
constexpr std::string_view kIndexKey = "morphs:";
// a delta's row: its vertex, then its move along x, y and z
constexpr size_t kDeltaRow = 4;
// a morph's deltas, which the index doesn't read: nearly all of a strand hair's 40 MB morph file, whose
// Morphs folder of 56 such is 1.6 GB of JSON
constexpr std::string_view kDeltas = "deltas";
// A folder's index kept on disk (AssetStore::cacheFolder): the kind its file is named by, and the
// version of what skim() takes from a file. Bump it whenever skim, or the formulas it reads
// (readFormula, drivesEndPoint), would take something else from the same file.
constexpr std::string_view kIndexCache        = "morphs";
constexpr uint32_t         kIndexCacheVersion = 2;
// a channel's range where it gives none: a dial from nothing to all of it
constexpr double kDefaultMin = 0.0, kDefaultMax = 1.0;
// a cached dial's yes-or-no facts, a bit each of a byte: its channel shown, its file's formulas
constexpr uint8_t kVisibleBit = 1, kFormulasBit = 2;
// a channel's type that only stands for another dial's (Genesis 9's alias_head_ files name the head's
// dials by those dials' own ids)
constexpr std::string_view kAliasType = "alias";
// The most a cached file's skim holds, past which the cache is taken as damaged
constexpr uint64_t kMostCachedFiles = 1 << 20, kMostCachedDials = 1 << 16, kMostCachedSteps = 1 << 16;

std::string lowered(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return out;
}

// What one file brings to the index
struct Skimmed {
  std::vector<MorphDial> dials;
  std::vector<Formula>   formulas;
  size_t                 unread = 0;
};

Skimmed skim(const DsonFile& file) {
  Skimmed              out;
  simdjson::dom::array modifiers;
  if(const auto held = member(file.root(), "modifier_library"); !held || held->get_array().get(modifiers) != simdjson::SUCCESS)
    return out;
  for(const Element modifier : modifiers) {
    if(const auto channel = member(modifier, "channel")) {
      MorphDial dial{.id = std::string(textOf(modifier, "id")), .name = std::string(textOf(modifier, "name")), .file = file.name()};
      // a yes or no channel's value is 1 or 0
      bool on = false;
      if(const auto held = member(*channel, "current_value") ? member(*channel, "current_value") : member(*channel, "value");
         held && held->get_bool().get(on) == simdjson::SUCCESS)
        dial.value = on ? 1.0f : 0.0f;
      else
        dial.value = float(numberOf(*channel, "current_value", numberOf(*channel, "value")));
      bool clamped = false;
      if(const auto held = member(*channel, "clamped"); held && held->get_bool().get(clamped) == simdjson::SUCCESS && clamped)
        dial.limits = std::pair(float(numberOf(*channel, "min")), float(numberOf(*channel, "max", 1.0)));
      if(const auto morph = member(modifier, "morph")) {
        dial.vertexCount = uint32_t(std::max(numberOf(*morph, "vertex_count"), 0.0));
        if(const auto hd = parseRef(textOf(*morph, "hd_url"), file.name()))
          dial.hdFile = hd->file;
      }
      dial.label  = std::string(textOf(*channel, "label"));
      dial.group  = std::string(textOf(modifier, "group"));
      dial.region = std::string(textOf(modifier, "region"));
      dial.type   = std::string(textOf(*channel, "type"));
      if(const auto presentation = member(modifier, "presentation"))
        dial.presentation = std::string(textOf(*presentation, "type"));
      bool visible = true;
      if(const auto held = member(*channel, "visible"); held && held->get_bool().get(visible) == simdjson::SUCCESS)
        dial.visible = visible;
      dial.min      = float(numberOf(*channel, "min", kDefaultMin));
      dial.max      = float(numberOf(*channel, "max", kDefaultMax));
      dial.formulas = member(modifier, "formulas").has_value();
      if(!dial.id.empty())
        out.dials.push_back(std::move(dial));
    }
    simdjson::dom::array formulas;
    if(const auto held = member(modifier, "formulas"); held && held->get_array().get(formulas) == simdjson::SUCCESS)
      for(const Element entry : formulas) {
        if(drivesEndPoint(outputProperty(entry)))
          continue;
        if(auto formula = readFormula(entry))
          out.formulas.push_back(std::move(*formula));
        else
          ++out.unread;
      }
  }
  return out;
}

// A file's skim as kept on disk, and the file's stamp it was made from
struct CachedSkim {
  FileStamp stamp;
  Skimmed   skimmed;
};

void putSkim(CacheWriter& out, const Skimmed& skimmed) {
  out.put(uint64_t(skimmed.dials.size()));
  for(const MorphDial& dial : skimmed.dials) {
    out.put(dial.id);
    out.put(dial.name);
    out.put(dial.value);
    out.put(uint8_t(dial.limits ? 1 : 0));
    out.put(dial.limits.value_or(std::pair(0.0f, 0.0f)));
    out.put(dial.vertexCount);
    out.put(dial.hdFile);
    for(const std::string* text : {&dial.label, &dial.group, &dial.region, &dial.presentation, &dial.type})
      out.put(*text);
    out.put(uint8_t((dial.visible ? kVisibleBit : 0) | (dial.formulas ? kFormulasBit : 0)));
    out.put(std::pair(dial.min, dial.max));
  }
  out.put(uint64_t(skimmed.formulas.size()));
  for(const Formula& formula : skimmed.formulas) {
    out.put(formula.output);
    out.put(uint8_t(formula.multiplies ? 1 : 0));
    out.putAll(std::span<const Formula::Step>(formula.steps));
  }
  out.put(uint64_t(skimmed.unread));
}

bool getSkim(CacheReader& in, const std::string& file, Skimmed& skimmed) {
  uint64_t dials = 0, formulas = 0, unread = 0;
  if(!in.get(dials) || dials > kMostCachedDials)
    return false;
  skimmed.dials.resize(dials);
  for(MorphDial& dial : skimmed.dials) {
    uint8_t                 limited = 0, flags = 0;
    std::pair<float, float> limits, range;
    if(!in.get(dial.id) || !in.get(dial.name) || !in.get(dial.value) || !in.get(limited) || !in.get(limits)
       || !in.get(dial.vertexCount) || !in.get(dial.hdFile))
      return false;
    for(std::string* text : {&dial.label, &dial.group, &dial.region, &dial.presentation, &dial.type})
      if(!in.get(*text))
        return false;
    if(!in.get(flags) || !in.get(range))
      return false;
    dial.file     = file;
    dial.visible  = (flags & kVisibleBit) != 0;
    dial.formulas = (flags & kFormulasBit) != 0;
    dial.min      = range.first;
    dial.max      = range.second;
    if(limited)
      dial.limits = limits;
  }
  if(!in.get(formulas) || formulas > kMostCachedDials)
    return false;
  skimmed.formulas.resize(formulas);
  for(Formula& formula : skimmed.formulas) {
    uint8_t multiplies = 0;
    if(!in.get(formula.output) || !in.get(multiplies) || !in.getAll(formula.steps, kMostCachedSteps))
      return false;
    formula.multiplies = multiplies != 0;
  }
  if(!in.get(unread))
    return false;
  skimmed.unread = size_t(unread);
  return true;
}

// A folder's cached skims, by file; none for a cache that is missing, another version's or damaged
std::unordered_map<std::string, CachedSkim> readIndexCache(const std::filesystem::path& cache, std::string_view key) {
  std::unordered_map<std::string, CachedSkim> out;
  const auto                                  bytes = readCache(cache);
  if(!bytes)
    return out;
  CacheReader in(*bytes, kIndexCacheVersion, key);
  uint64_t    files = 0;
  if(!in.get(files) || files > kMostCachedFiles)
    return {};
  for(uint64_t f = 0; f < files; ++f) {
    std::string file;
    CachedSkim  cached;
    if(!in.get(file) || !in.get(cached.stamp) || !getSkim(in, file, cached.skimmed))
      return {};
    out.emplace(std::move(file), std::move(cached));
  }
  return in.done() ? std::move(out) : std::unordered_map<std::string, CachedSkim>();
}

std::shared_ptr<const MorphIndex> buildIndex(AssetStore& store, const std::string& folder) {
  // every .dsf below the folder, the first library folder's where two have it, in path order, and
  // each one's stamp as its folder's listing has it
  std::set<std::string>                                         seen;
  std::vector<std::pair<std::string, std::optional<FileStamp>>> listed;
  for(const std::filesystem::path& root : store.library().roots()) {
    const std::filesystem::path base = root / std::filesystem::path(std::u8string(folder.begin(), folder.end()));
    std::error_code             unreadable;  // a folder that can't be read is passed over
    for(auto entry = std::filesystem::recursive_directory_iterator(base, unreadable);
        !unreadable && entry != std::filesystem::recursive_directory_iterator(); entry.increment(unreadable)) {
      if(!entry->is_regular_file(unreadable) || lowered(entry->path().extension().string()) != kMorphExtension)
        continue;
      const std::u8string relative = entry->path().lexically_relative(root).generic_u8string();
      std::string         path(relative.begin(), relative.end());
      if(seen.insert(lowered(path)).second)
        listed.emplace_back(std::move(path), stampOf(*entry));
    }
  }
  std::ranges::sort(listed, {}, [](const auto& file) -> const std::string& { return file.first; });
  std::vector<std::string> files;
  for(const auto& [file, stamp] : listed)
    files.push_back(file);

  // each file's skim: the cache's, where it has one for the file as it is, else the file read anew
  std::string key = std::string(kIndexKey) + lowered(folder);
  for(const std::filesystem::path& root : store.library().roots())
    key += "|" + root.generic_string();
  const std::filesystem::path cache =
      store.cacheFolder().empty() ? std::filesystem::path() : cacheFile(store.cacheFolder(), kIndexCache, key);
  auto cached = cache.empty() ? std::unordered_map<std::string, CachedSkim>() : readIndexCache(cache, key);
  std::vector<Skimmed> skimmed(files.size());
  std::vector<uint8_t> failed(files.size()), fresh(files.size());  // not vector<bool>: its bits share bytes the threads would race on
  core::parallelFor(files.size(), core::backgroundThreads(), [&](size_t i) {
    if(const auto found = cached.find(files[i]);
       found != cached.end() && listed[i].second && found->second.stamp == *listed[i].second) {
      skimmed[i] = std::move(found->second.skimmed);
      return;
    }
    const auto parsed = store.read(files[i], kDeltas);
    if(parsed)
      skimmed[i] = skim(**parsed);
    failed[i] = parsed ? 0 : 1;
    fresh[i]  = 1;
  });
  // the cache written again when a file it keeps (read, with a stamp) was read anew, or one it held is
  // gone. One that fails isn't kept, so it is tried again each run (it may have failed only then), but
  // doesn't write the cache again.
  const auto keeps = [&](size_t i) { return !failed[i] && listed[i].second; };
  size_t     kept  = 0;
  bool       anew  = false;
  for(size_t i = 0; i < files.size(); ++i)
    if(keeps(i)) {
      ++kept;
      anew = anew || fresh[i];
    }
  if(!cache.empty() && (anew || cached.size() != kept)) {
    CacheWriter out(kIndexCacheVersion, key);
    out.put(uint64_t(kept));
    for(size_t i = 0; i < files.size(); ++i)
      if(keeps(i)) {
        out.put(files[i]);
        out.put(*listed[i].second);
        putSkim(out, skimmed[i]);
      }
    writeCache(cache, out.bytes());
  }

  auto out   = std::make_shared<MorphIndex>();
  out->files = files.size();
  for(size_t i = 0; i < files.size(); ++i) {
    out->unread += skimmed[i].unread + (failed[i] ? 1 : 0);
    for(MorphDial& dial : skimmed[i].dials) {
      const auto [at, added] = out->byId.try_emplace(dial.id, uint32_t(out->dials.size()));
      if(!added) {
        // the first of an id wins, but over an alias of it the dial it stands for
        if(MorphDial& had = out->dials[at->second]; had.type == kAliasType && dial.type != kAliasType)
          had = std::move(dial);
        continue;
      }
      out->byName.try_emplace(lowered(dial.name), at->second);
      out->dials.push_back(std::move(dial));
    }
    std::ranges::move(skimmed[i].formulas, std::back_inserter(out->formulas));
  }
  // a file's stem names its first dial where no dial has that name
  for(uint32_t d = 0; d < out->dials.size(); ++d) {
    const std::filesystem::path file(std::u8string(out->dials[d].file.begin(), out->dials[d].file.end()));
    const std::u8string         stem = file.stem().u8string();
    out->byName.try_emplace(lowered(std::string(stem.begin(), stem.end())), d);
  }
  return out;
}
}  // namespace

const MorphDial* MorphIndex::find(std::string_view key) const {
  if(const auto found = byId.find(std::string(key)); found != byId.end())
    return &dials[found->second];
  if(const auto found = byName.find(lowered(key)); found != byName.end())
    return &dials[found->second];
  return nullptr;
}

std::shared_ptr<const MorphIndex> indexMorphs(AssetStore& store, const std::string& folder) {
  return store.remember<MorphIndex>(std::string(kIndexKey) + lowered(folder), [&] { return buildIndex(store, folder); });
}

std::expected<std::vector<std::pair<uint32_t, glm::vec3>>, std::string> readDeltas(AssetStore& store, const MorphDial& dial) {
  const auto file = store.file(dial.file);
  if(!file)
    return std::unexpected(file.error());
  const auto modifier = (*file)->entry(dial.id, "modifier_library");
  const auto morph    = modifier ? member(*modifier, "morph") : std::nullopt;
  const auto deltas   = morph ? member(*morph, "deltas") : std::nullopt;
  const auto values   = deltas ? member(*deltas, "values") : std::nullopt;
  if(!values)
    return std::unexpected(std::format("{} has no deltas for {}", dial.file, dial.id));
  std::vector<std::pair<uint32_t, glm::vec3>> out;
  const bool                                  table = eachRow(*values, [&](std::span<const double> row) {
    if(row.size() >= kDeltaRow && row[0] >= 0.0 && row[0] < double(dial.vertexCount))
      out.emplace_back(uint32_t(row[0]), glm::vec3(float(row[1]), float(row[2]), float(row[3])));
  });
  if(!table)
    return std::unexpected(std::format("{}'s deltas for {} aren't a table of numbers", dial.file, dial.id));
  return out;
}

}  // namespace fv::daz
