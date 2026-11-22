#pragma once

//-------------------------------------------------------------------------------------------------------
// The kit fetched (the old app's backdrop_kit.rs, which wrote the kit the old renderer and this app read):
// the plants, the rocks and the ground maps are Poly Haven's (polyhaven.com, CC0), fetched once when the
// user asks, since nothing of them ships with the app. What a file needs before the renderer takes it is
// done here, as the old app did it:
//
// - Poly Haven's glTF leaves a leaf card's alpha map out (its base colour is a JPEG); the map comes as a
//   file of its own and is merged into the base colour, and the material made alpha-tested.
// - A tree's file holds every variant, the heaviest of millions of triangles. Only the variants light
//   enough for a backdrop are kept, and only their bytes of the buffer are fetched.
// - The leaves are matte cards that pass no light on, and the grass's map is olive: the leaf materials
//   get the light a real leaf passes on, and a colour (`Leaf`).
// - A planet colours its own ground and takes only the grain of a ground map: each map's mean colour is
//   worked out and listed, for the renderer to divide by.
// - Every image is compressed for the GPU beside it, `<image>.ktx2`, which the glTF and the list then name.
//   (The old app's were BC7, its texture cache's; these are UASTC, Zstandard-packed, which a KTX2 reader
//   transcodes to BC7 as it reads them: as small on the GPU.)
//
// kit.json is written last, so a folder with one is whole; what a stopped fetch left is kept and not
// fetched again. Nothing here runs unless the user asks (the World tab's Download the plants).
//-------------------------------------------------------------------------------------------------------

#include "engine/plants/kit.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace fv::plants {

/// What a fetch is doing: bytes of the total (0 before Poly Haven has said what there is), and the step
struct FetchProgress {
  uint64_t    done  = 0;
  uint64_t    total = 0;
  std::string step;
};

/// How a fetch asks for a file: HTTPS on the system's own stack (httpTransport), or what a test serves
class KitTransport {
public:
  virtual ~KitTransport() = default;
  /// Asks for `url` (its bytes from `range`'s first to before its second, where one is given), each piece
  /// of the answer handed to `piece` as it comes; it stops reading when `piece` answers false
  /// @return the answer's HTTP status (200, 206, 404, ...), or why there was none, for the user
  virtual std::expected<int, std::string> get(const std::string&                                url,
                                              std::optional<std::pair<uint64_t, uint64_t>>      range,
                                              const std::function<bool(std::span<const char>)>& piece) = 0;
};

/// HTTPS through WinHTTP, the system's own stack and its proxy settings, as the app (its user agent names
/// the app alone)
std::unique_ptr<KitTransport> httpTransport();

/// Where Poly Haven's file lists are, and where its files are: a link to anywhere else is refused
inline constexpr char kPolyHavenApi[]   = "https://api.polyhaven.com/files/";
inline constexpr char kPolyHavenFiles[] = "https://dl.polyhaven.org/";
/// What a fetch said when it was stopped
inline constexpr char kCancelled[] = "Cancelled";
/// How often a fetch says how far it is, at most
inline constexpr auto kProgressEvery = std::chrono::milliseconds(150);

/// Fills `dir` with the kit, Mature woods' grown firs too with `mature` or when it held them already, over
/// `transport`; `stop` set from another thread stops it at its next step or block (kCancelled). What it
/// fetched is kept, so a fetch asked again only fetches the rest.
/// @return what the folder holds then, or why it stopped
std::expected<KitStatus, std::string> fetchKit(const std::filesystem::path&              dir,
                                               bool                                      mature,
                                               KitTransport&                             transport,
                                               const std::atomic<bool>&                  stop,
                                               const std::function<void(FetchProgress)>& progress);

/// How far a fetch is, as the World tab says it: "34 of 127 MB", or the step before the size is known (the
/// old app's progressText)
std::string progressText(const FetchProgress& progress);

/// The kit fetch's own steps, for its tests
namespace fetch {
/// Leaves out the meshes of a glTF (`gltf`, its JSON) of more than `heaviest` triangles (0: no limit) or
/// fewer than `lightest` (never all of them: with none between, the lightest stays) with all only they use,
/// and answers the bytes of its one buffer still read, the views moved to start at them. None when nothing
/// is left out, or when the file is laid out in a way this doesn't follow (skins, sparse or compressed
/// accessors, several buffers): the whole of it is fetched then.
std::optional<std::pair<uint64_t, uint64_t>> trim(std::string& gltf, uint64_t heaviest, uint64_t lightest);
/// The name, in Poly Haven's file list, of the alpha map that goes with a base colour image:
/// "fir_sapling_twigs_diff_1k.jpg" has "twigs_alpha", "dandelion_01_diff_1k.jpg" plain "alpha"
std::optional<std::string> alphaMap(const std::string& uri, const std::string& asset, const std::string& maps);
/// A path out of Poly Haven's file list, as one under the kit: no way up or out of it
bool safeRelative(const std::string& rel);
}  // namespace fetch

}  // namespace fv::plants
