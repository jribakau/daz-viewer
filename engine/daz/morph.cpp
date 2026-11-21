#include "engine/daz/morph.hpp"

#include "engine/core/parallel.hpp"
#include "engine/daz/rig.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <set>

namespace fv::daz {

namespace {
// what a morph file's name ends with
constexpr std::string_view kMorphExtension = ".dsf";
// what remember() keeps a folder's index under
constexpr std::string_view kIndexKey = "morphs:";
// a delta's row: its vertex, then its move along x, y and z
constexpr size_t kDeltaRow = 4;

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
      dial.value   = float(numberOf(*channel, "current_value", numberOf(*channel, "value")));
      bool clamped = false;
      if(const auto held = member(*channel, "clamped"); held && held->get_bool().get(clamped) == simdjson::SUCCESS && clamped)
        dial.limits = std::pair(float(numberOf(*channel, "min")), float(numberOf(*channel, "max", 1.0)));
      if(const auto morph = member(modifier, "morph"))
        dial.vertexCount = uint32_t(std::max(numberOf(*morph, "vertex_count"), 0.0));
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

std::shared_ptr<const MorphIndex> buildIndex(AssetStore& store, const std::string& folder) {
  // every .dsf below the folder, the first library folder's where two have it, in path order
  std::set<std::string>    seen;
  std::vector<std::string> files;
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
        files.push_back(std::move(path));
    }
  }
  std::ranges::sort(files);

  std::vector<Skimmed> skimmed(files.size());
  std::vector<uint8_t> failed(files.size());  // not vector<bool>: its bits share bytes the threads would race on
  core::parallelFor(files.size(), core::backgroundThreads(), [&](size_t i) {
    const auto parsed = store.read(files[i]);
    if(parsed)
      skimmed[i] = skim(**parsed);
    failed[i] = parsed ? 0 : 1;
  });

  auto out   = std::make_shared<MorphIndex>();
  out->files = files.size();
  for(size_t i = 0; i < files.size(); ++i) {
    out->unread += skimmed[i].unread + (failed[i] ? 1 : 0);
    for(MorphDial& dial : skimmed[i].dials) {
      const auto at = uint32_t(out->dials.size());
      if(!out->byId.try_emplace(dial.id, at).second)
        continue;  // the first of an id wins
      out->byName.try_emplace(lowered(dial.name), at);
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
