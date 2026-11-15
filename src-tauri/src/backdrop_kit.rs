//! The backdrop's plants: the kit folder the renderer plants a meadow or a forest from (its
//! fv_host_backdrop.cpp).
//!
//! The plants, the rocks and the ground textures are Poly Haven's (polyhaven.com, CC0), downloaded once when the
//! user asks, since nothing of them ships with the app. What a file needs before the renderer can
//! take it is done here:
//!
//! - Poly Haven's glTF leaves a leaf card's alpha map out (its base colour is a JPEG); the map comes
//!   as a file of its own and is merged into the base colour, and the material made alpha-tested.
//! - A tree's file holds every variant, the heaviest of millions of triangles. Only the variants
//!   light enough for a backdrop are kept, and only their bytes of the buffer are fetched.
//! - The leaves are matte cards that pass no light on, and the grass's map is olive. A real leaf
//!   passes on about as much as it reflects, which is half of why a meadow is as bright as it is:
//!   the leaf materials get that, and a colour (`Leaf`).
//!
//! - A planet (the renderer's fv_world.hpp) colours its own ground and takes only the grain of a
//!   ground map: each map's mean colour is worked out and listed, for the renderer to divide by.
//!
//! `kit.json` is written last, so a folder with one is whole.

use serde::Serialize;
use serde_json::{json, Map, Value};
use std::collections::BTreeSet;
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

/// What the kit holds: raised when the lists below change, so an older kit is downloaded again
/// (what it already has is kept: only the files that are new are fetched).
const RECIPE: u64 = 11;
/// The renderer's kit.json version.
const VERSION: u64 = 1;

const API: &str = "https://api.polyhaven.com/files/";
/// Where Poly Haven's files are: a link to anywhere else in its file list is refused.
const FILES: &str = "https://dl.polyhaven.org/";
/// Poly Haven's API terms ask for a user agent that names the app, and a credit where its content is
/// offered (the World tab's line about the plants).
const AGENT: &str = concat!("FigureViewer/", env!("CARGO_PKG_VERSION"));

struct Plant {
    role: &'static str,
    asset: &'static str,
    /// Triangles: a variant of the file with more is left out (0: all are kept).
    heaviest: u64,
    /// And one with fewer (0: none is).
    lightest: u64,
    /// What its leaves (its alpha-tested materials) are made, when anything.
    leaf: Option<Leaf>,
    /// Fetched only for Mature woods (`download`'s `mature`): heavy, and of no use without it.
    mature: bool,
}

/// A plant's leaves: what they reflect, as a multiple of their colour map (linear), and whether
/// they pass as much on to the far side.
///
/// Measured against an 18% grey ball in the same sun (linear stills, 2026-11-11): the meadow's
/// grass as Poly Haven has it reflected 3.4%, 2.4 stops under the ball, with as much red as green,
/// where a real meadow is about a stop under. Its map is a real leaf's brightness (9%), so the
/// colour alone could not make that up without blades lighter than any leaf: 2.8 times it gave
/// 6.3%. With these it is 7.4% seen steeply and 8.6% along the ground, at the same cost a frame.
/// The firs were where real conifers are (under 5%) and only lose some red.
#[derive(Clone, Copy)]
struct Leaf {
    colour: [f64; 3],
    through: bool,
}

const GRASS: Option<Leaf> = Some(Leaf { colour: [1.35, 2.0, 2.1], through: true });
const FERN: Option<Leaf> = Some(Leaf { colour: [1.2, 1.5, 1.7], through: true });
const BUSH: Option<Leaf> = Some(Leaf { colour: [0.8, 1.3, 1.0], through: true });
const NEEDLES: Option<Leaf> = Some(Leaf { colour: [0.8, 1.12, 1.0], through: false });
/// A leafy tree's leaves: their map is already what the bushes' come to (a linear luminance of 0.12
/// under the leaves' mask, measured 2026-11-15, against the bush's 0.11 times `BUSH`), and only the
/// light they pass on is added. The dry land's plants are left as Poly Haven has them: thick, waxy
/// leaves that pass little on, their maps already as pale as such leaves are (0.07 to 0.26).
const LEAVES: Option<Leaf> = Some(Leaf { colour: [1.0, 1.0, 1.0], through: true });

/// 1K maps: a model's textures are held uncompressed, and a backdrop is seen from metres away.
const PLANT_MAPS: &str = "1k";
const PLANTS: &[Plant] = &[
    Plant { role: "grass", asset: "grass_medium_01", heaviest: 0, lightest: 0, leaf: GRASS, mature: false },
    Plant { role: "flower", asset: "dandelion_01", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "flower", asset: "celandine_01", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "sapling", asset: "fir_sapling", heaviest: 0, lightest: 0, leaf: NEEDLES, mature: false },
    // three young firs of 6 to 9 m with their foliage to the ground, 0.4 to 0.7M triangles each: what
    // a meadow's edge is made of
    Plant { role: "tree", asset: "fir_sapling_medium", heaviest: 1_000_000, lightest: 0, leaf: NEEDLES, mature: false },
    // Mature woods' grown fir: fir_tree_01's 14 m tree of 2.3M triangles. Its 4.2M variant would
    // double the memory for one more shape, and its light one is a bare pole.
    Plant { role: "grown", asset: "fir_tree_01", heaviest: 3_000_000, lightest: 1_000_000, leaf: NEEDLES, mature: true },
    // a forest's floor, and a meadow's bushes and rocks: light models all, some thousands of
    // triangles a variant
    Plant { role: "fern", asset: "fern_02", heaviest: 0, lightest: 0, leaf: FERN, mature: false },
    Plant { role: "shrub", asset: "shrub_02", heaviest: 0, lightest: 0, leaf: BUSH, mature: false },
    Plant { role: "rock", asset: "rock_moss_set_01", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "rock", asset: "rock_moss_set_02", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "stump", asset: "tree_stump_01", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "stump", asset: "tree_stump_02", heaviest: 0, lightest: 0, leaf: None, mature: false },
    // a fallen trunk, and dry branches: three of those to the one trunk
    Plant { role: "log", asset: "dead_tree_trunk", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "log", asset: "dry_branches_medium_01", heaviest: 0, lightest: 0, leaf: None, mature: false },
    // A planet's own (the renderer's fv_world.cpp biomes), each where its climate is.
    // A grassland's leafy trees, and a few in a wood: coastal trees of 5 and 3.4 m (1.6M and 1.1M
    // triangles), grown to 4 to 12 m.
    Plant { role: "broadleaf", asset: "island_tree_01", heaviest: 0, lightest: 0, leaf: LEAVES, mature: false },
    Plant { role: "broadleaf", asset: "island_tree_02", heaviest: 0, lightest: 0, leaf: LEAVES, mature: false },
    // Pines in the woods, alone on the steppe, stunted at the tundra's edge: the 7 m one of three
    // (1.5M triangles; the 9 and 11.5 m ones are 1.9M and 2.7M).
    Plant { role: "pine", asset: "pine_sapling_medium", heaviest: 1_600_000, lightest: 0, leaf: NEEDLES, mature: false },
    // The dry land's trees: two quiver trees, a dead one standing, and the two lighter of a thorn
    // tree's three shapes (2 to 2.6 m).
    Plant { role: "drytree", asset: "quiver_tree_01", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "drytree", asset: "quiver_tree_02", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "drytree", asset: "dead_quiver_trunk", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "drytree", asset: "searsia_burchellii", heaviest: 250_000, lightest: 0, leaf: None, mature: false },
    // Its bushes and succulents, 0.2 to 2.3 m: a few hundred thousand triangles between them.
    Plant { role: "drybush", asset: "searsia_lucida", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "drybush", asset: "othonna_cerarioides", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "drybush", asset: "wild_rooibos_bush", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "drybush", asset: "cheiridopsis_succulent", heaviest: 0, lightest: 0, leaf: None, mature: false },
    // Bare boulders, 1 to 3 m, of the desert, the steppe and the tundra (the mossy rocks are a wet
    // land's).
    Plant { role: "boulder", asset: "namaqualand_boulder_02", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "boulder", asset: "namaqualand_boulder_03", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "boulder", asset: "namaqualand_boulder_04", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "boulder", asset: "namaqualand_boulder_05", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "boulder", asset: "namaqualand_boulder_06", heaviest: 0, lightest: 0, leaf: None, mature: false },
    Plant { role: "boulder", asset: "boulder_01", heaviest: 0, lightest: 0, leaf: None, mature: false },
];

struct Ground {
    kind: &'static str,
    asset: &'static str,
    /// Metres one repeat of the texture covers.
    tile: f64,
    /// What the texture's colour is multiplied by (linear), and that in the ground's drier drifts.
    /// Poly Haven's grass grounds are soil with some grass on it, brown from afar; these bring the
    /// ground beyond the planted grass to that grass's own colour as it renders (blades shade one
    /// another, so standing grass is darker than a flat ground of its colour), and follow `GRASS`.
    /// Matched as seen from above, where the ground shows between the blades: where the grass
    /// thins, from tile to tile and level to level, it must not turn paler (recipe 5: the meadow's
    /// ground was twice as red as its grass, and the grass's levels showed as rings and squares;
    /// recipe 6: seen straight down from 120 m the thick grass was still 10% darker and greener than
    /// the sparse, now within 6%. The middle level shades itself most, so no one ground colour
    /// evens all three).
    tint: [f64; 3],
    tint_dry: [f64; 3],
    /// And where the far ground is a wood no tree stands for (the renderer's fv::backdrop::woods):
    /// a fir wood from afar, darker than its crowns by the shade between them.
    tint_woods: [f64; 3],
    /// What the land reflects seen from afar (linear, as measured against a grey ball): the colour
    /// of the planet past the land's end under the physical sky.
    albedo: [f64; 3],
}

/// A ground only a planet has (the renderer's fv_world.hpp): its maps and how far a repeat reaches.
/// Its colour is the planet's own: the renderer divides the map by its mean (`mean_colour`).
struct Layer {
    kind: &'static str,
    asset: &'static str,
    tile: f64,
}

/// A cliff's face and a mountain's bare heights (a rock face 2.7 m across, laid half as large again:
/// a cliff is seen from further off than a wall), a beach and the sea's floor; and (recipe 10) snow,
/// the dry lands' stony earth and a track's, the tundra's soil and stones, and a river's pebbles,
/// each laid at its own size; and (recipe 11) a road's old asphalt and a bridge's weathered concrete,
/// which the renderer draws with their maps' own colours (its fv_world_roads.hpp).
const LAYERS: &[Layer] = &[
    Layer { kind: "rock", asset: "rock_face_03", tile: 4.0 },
    Layer { kind: "sand", asset: "sand_03", tile: 2.0 },
    Layer { kind: "snow", asset: "snow_02", tile: 2.0 },
    Layer { kind: "dry", asset: "dry_ground_rocks", tile: 4.0 },
    Layer { kind: "stony", asset: "rocks_ground_02", tile: 2.0 },
    Layer { kind: "pebbles", asset: "ganges_river_pebbles", tile: 2.2 },
    Layer { kind: "asphalt", asset: "asphalt_02", tile: 3.0 },
    Layer { kind: "concrete", asset: "concrete_wall_006", tile: 3.0 },
];

const GROUND_MAPS: &str = "2k";
const GROUNDS: &[Ground] = &[
    Ground { kind: "meadow", asset: "grass_ground", tile: 2.5, tint: [0.17, 0.565, 0.158], tint_dry: [0.23, 0.52, 0.165], tint_woods: [0.16, 0.36, 0.17], albedo: [0.03, 0.058, 0.013] },
    // fallen needles, much darker and less orange than photographed in the open sun (as rendered
    // there they read as sand, then as red earth, then from the air as pink: an albedo of about
    // 0.06, olive-brown); the second tint is moss, in drifts
    Ground { kind: "forest", asset: "forrest_ground_03", tile: 2.0, tint: [0.16, 0.22, 0.235], tint_dry: [0.13, 0.27, 0.17], tint_woods: [0.1, 0.23, 0.17], albedo: [0.04, 0.052, 0.022] },
];

#[derive(Clone, Serialize)]
pub struct Status {
    pub ready: bool,
    /// The folder holds a kit, of another recipe than this build's: a download brings it up to
    /// date, fetching only what it lacks.
    pub stale: bool,
    /// It holds Mature woods' grown firs too.
    pub mature: bool,
    pub dir: String,
}

#[derive(Clone, Serialize)]
pub struct Progress {
    pub done: u64,
    pub total: u64,
    pub step: String,
}

fn read_kit(dir: &Path) -> Option<Value> {
    serde_json::from_slice(&fs::read(dir.join("kit.json")).ok()?).ok()
}

/// The recipe of the kit in `dir`, when it holds one.
fn recipe(dir: &Path) -> Option<u64> {
    read_kit(dir)?["recipe"].as_u64()
}

/// Whether the kit in `dir` lists Mature woods' plants.
fn has_mature(dir: &Path) -> bool {
    let mature: BTreeSet<&str> = PLANTS.iter().filter(|p| p.mature).map(|p| p.role).collect();
    read_kit(dir).is_some_and(|kit| list(&kit, "plants").iter().any(|p| p["role"].as_str().is_some_and(|r| mature.contains(r))))
}

/// Whether `dir` holds the kit this build asks for (the app asks `status`).
#[cfg(test)]
fn ready(dir: &Path) -> bool {
    recipe(dir) == Some(RECIPE)
}

pub fn status(dir: &Path) -> Status {
    let has = recipe(dir);
    Status { ready: has == Some(RECIPE), stale: has.is_some_and(|r| r != RECIPE), mature: has_mature(dir), dir: dir.to_string_lossy().into_owned() }
}

// ------------------------------------------------------------ glTF

fn index(v: &Value) -> Option<usize> {
    v.as_u64().map(|n| n as usize)
}

fn list<'a>(gltf: &'a Value, key: &str) -> &'a [Value] {
    gltf[key].as_array().map(Vec::as_slice).unwrap_or(&[])
}

/// The entries of `gltf[key]`, none when there is no such list (and none is made).
fn list_mut<'a>(gltf: &'a mut Value, key: &str) -> impl Iterator<Item = &'a mut Value> {
    gltf.get_mut(key).and_then(Value::as_array_mut).into_iter().flatten()
}

/// Calls `f` on every `key` entry that holds a number, however deep in `v`.
fn each_index(v: &mut Value, key: &str, f: &mut dyn FnMut(&mut Value)) {
    match v {
        Value::Object(map) => {
            for (k, child) in map.iter_mut() {
                if k == key && child.is_u64() {
                    f(child);
                } else {
                    each_index(child, key, f);
                }
            }
        }
        Value::Array(items) => items.iter_mut().for_each(|child| each_index(child, key, f)),
        _ => {}
    }
}

fn triangles(gltf: &Value, mesh: &Value) -> u64 {
    list(mesh, "primitives")
        .iter()
        .map(|p| {
            let accessor = p.get("indices").or_else(|| p.get("attributes").and_then(|a| a.get("POSITION")));
            accessor.and_then(index).and_then(|i| gltf["accessors"].get(i)).and_then(|a| a["count"].as_u64()).unwrap_or(0) / 3
        })
        .sum()
}

/// Drops the entries of `gltf[key]` not in `keep`; answers where each old index went.
fn compact(gltf: &mut Value, key: &str, keep: &BTreeSet<usize>) -> Vec<Option<usize>> {
    let Some(items) = gltf.get_mut(key).and_then(Value::as_array_mut) else { return Vec::new() };
    let mut map = vec![None; items.len()];
    let mut next = 0;
    let mut at = 0;
    items.retain(|_| {
        let kept = keep.contains(&at);
        if kept {
            map[at] = Some(next);
            next += 1;
        }
        at += 1;
        kept
    });
    map
}

fn remap(v: &mut Value, map: &[Option<usize>]) {
    if let Some(to) = index(v).and_then(|i| map.get(i).copied().flatten()) {
        *v = json!(to);
    }
}

/// Leaves out the meshes of more than `heaviest` triangles (0: no limit) or fewer than `lightest`
/// (never all of them: with none between, the lightest stays) with the nodes, accessors, views,
/// materials, textures and images only they use, and answers the bytes of the file's one buffer
/// that are still read, the views moved to start at them.
///
/// None when nothing is left out, or when the file is laid out in a way this doesn't follow (skins,
/// sparse or compressed accessors, several buffers): the whole of it is fetched then.
fn trim(gltf: &mut Value, heaviest: u64, lightest: u64) -> Option<(u64, u64)> {
    if (heaviest == 0 && lightest == 0) || list(gltf, "buffers").len() != 1 || !list(gltf, "skins").is_empty() || !list(gltf, "animations").is_empty() {
        return None;
    }
    let compressed = list(gltf, "extensionsUsed").iter().any(|e| e.as_str().is_some_and(|e| e.contains("draco") || e.contains("meshopt")));
    if compressed || list(gltf, "accessors").iter().any(|a| a.get("sparse").is_some()) || list(gltf, "images").iter().any(|i| i.get("bufferView").is_some()) {
        return None;
    }
    let weights: Vec<u64> = list(gltf, "meshes").iter().map(|m| triangles(gltf, m)).collect();
    let least = weights.iter().enumerate().min_by_key(|(_, w)| **w)?.0;
    let cap = if heaviest == 0 { u64::MAX } else { heaviest };
    let mut meshes: BTreeSet<usize> = weights.iter().enumerate().filter(|(_, w)| **w <= cap && **w >= lightest).map(|(i, _)| i).collect();
    if meshes.is_empty() {
        meshes.insert(least);
    }
    if meshes.len() == weights.len() {
        return None;
    }

    // what the kept meshes use
    let nodes: BTreeSet<usize> = list(gltf, "nodes")
        .iter()
        .enumerate()
        .filter(|(_, n)| n.get("mesh").and_then(index).map_or(true, |m| meshes.contains(&m)))
        .map(|(i, _)| i)
        .collect();
    let mut accessors = BTreeSet::new();
    let mut materials = BTreeSet::new();
    for &m in &meshes {
        for p in list(&gltf["meshes"][m], "primitives") {
            accessors.extend(p.get("indices").and_then(index));
            materials.extend(p.get("material").and_then(index));
            let attributes = p.get("attributes").into_iter().chain(list(p, "targets"));
            for set in attributes {
                accessors.extend(set.as_object().into_iter().flat_map(Map::values).filter_map(index));
            }
        }
    }
    let views: BTreeSet<usize> = accessors.iter().filter_map(|&a| gltf["accessors"][a].get("bufferView").and_then(index)).collect();
    let mut textures = BTreeSet::new();
    for &m in &materials {
        if let Some(material) = list_mut(gltf, "materials").nth(m) {
            each_index(material, "index", &mut |v| textures.extend(index(v)));
        }
    }
    let mut images = BTreeSet::new();
    for &t in &textures {
        if let Some(texture) = list_mut(gltf, "textures").nth(t) {
            each_index(texture, "source", &mut |v| images.extend(index(v)));
        }
    }
    let span = views.iter().fold(None, |span: Option<(u64, u64)>, &v| {
        let view = &gltf["bufferViews"][v];
        let from = view["byteOffset"].as_u64().unwrap_or(0);
        let to = from + view["byteLength"].as_u64().unwrap_or(0);
        Some(span.map_or((from, to), |(a, b)| (a.min(from), b.max(to))))
    })?;

    // the lists without the rest, and every index into them moved
    let node_map = compact(gltf, "nodes", &nodes);
    let mesh_map = compact(gltf, "meshes", &meshes);
    let accessor_map = compact(gltf, "accessors", &accessors);
    let view_map = compact(gltf, "bufferViews", &views);
    let material_map = compact(gltf, "materials", &materials);
    let texture_map = compact(gltf, "textures", &textures);
    let image_map = compact(gltf, "images", &images);
    let kept_nodes = |v: &mut Value| {
        if let Some(items) = v.as_array_mut() {
            *items = items.iter().filter_map(|n| index(n).and_then(|i| node_map.get(i).copied().flatten())).map(|i| json!(i)).collect();
        }
    };
    for scene in list_mut(gltf, "scenes") {
        if let Some(nodes) = scene.get_mut("nodes") {
            kept_nodes(nodes);
        }
    }
    for node in list_mut(gltf, "nodes") {
        if let Some(mesh) = node.get_mut("mesh") {
            remap(mesh, &mesh_map);
        }
        if let Some(children) = node.get_mut("children") {
            kept_nodes(children);
        }
    }
    for mesh in list_mut(gltf, "meshes") {
        for p in list_mut(mesh, "primitives") {
            if let Some(v) = p.get_mut("indices") {
                remap(v, &accessor_map);
            }
            if let Some(v) = p.get_mut("material") {
                remap(v, &material_map);
            }
            let sets = p.as_object_mut().into_iter().flat_map(|p| p.iter_mut()).filter(|(k, _)| *k == "attributes" || *k == "targets");
            for (_, set) in sets {
                match set {
                    Value::Object(attributes) => attributes.values_mut().for_each(|v| remap(v, &accessor_map)),
                    Value::Array(targets) => targets.iter_mut().filter_map(Value::as_object_mut).flat_map(Map::values_mut).for_each(|v| remap(v, &accessor_map)),
                    _ => {}
                }
            }
        }
    }
    for accessor in list_mut(gltf, "accessors") {
        if let Some(v) = accessor.get_mut("bufferView") {
            remap(v, &view_map);
        }
    }
    for view in list_mut(gltf, "bufferViews") {
        view["byteOffset"] = json!(view["byteOffset"].as_u64().unwrap_or(0) - span.0);
    }
    for material in list_mut(gltf, "materials") {
        each_index(material, "index", &mut |v| remap(v, &texture_map));
    }
    for texture in list_mut(gltf, "textures") {
        each_index(texture, "source", &mut |v| remap(v, &image_map));
    }
    gltf["buffers"][0]["byteLength"] = json!(span.1 - span.0);
    Some(span)
}

/// The name, in Poly Haven's file list, of the alpha map that goes with a base colour image:
/// "fir_sapling_twigs_diff_1k.jpg" has "twigs_alpha", "dandelion_01_diff_1k.jpg" plain "alpha".
/// Lower case; the list's own spelling varies ("Alpha").
fn alpha_map(uri: &str, asset: &str, maps: &str) -> Option<String> {
    let name = uri.rsplit('/').next()?;
    let stem = name.rsplit_once('.')?.0;
    let part = stem.strip_prefix(asset)?.strip_prefix('_')?.strip_suffix(maps)?.strip_suffix('_')?.strip_suffix("diff")?;
    Some(format!("{part}alpha"))
}

/// Points image `image` at `uri`, an image with the alpha in it, and makes the materials whose base
/// colour it is alpha-tested.
fn mask(gltf: &mut Value, image: usize, uri: &str) {
    if let Some(entry) = list_mut(gltf, "images").nth(image).and_then(Value::as_object_mut) {
        entry.insert("uri".into(), json!(uri));
        entry.remove("mimeType");
    }
    let textures: BTreeSet<usize> = list(gltf, "textures").iter().enumerate().filter(|(_, t)| t.get("source").and_then(index) == Some(image)).map(|(i, _)| i).collect();
    for material in list_mut(gltf, "materials") {
        let base = material.get("pbrMetallicRoughness").and_then(|p| p.get("baseColorTexture")).and_then(|t| t.get("index")).and_then(index);
        if base.is_some_and(|t| textures.contains(&t)) {
            material["alphaMode"] = json!("MASK");
            material["alphaCutoff"] = json!(0.5);
        }
    }
}

/// Makes a blended material with nothing to blend solid: Poly Haven marks some leaves BLEND whose
/// base colour is a JPEG with no alpha map to go with it (a quiver tree's), and the renderer traces a
/// blended surface as one light may pass, at a cost on every ray that meets it. One whose alpha map
/// was found is alpha-tested by then (`mask`), and one whose colour's alpha says so is left.
fn solid(gltf: &mut Value) {
    for material in list_mut(gltf, "materials") {
        let alpha = material["pbrMetallicRoughness"]["baseColorFactor"].get(3).and_then(Value::as_f64).unwrap_or(1.0);
        if material["alphaMode"] == "BLEND" && alpha >= 1.0 {
            material["alphaMode"] = json!("OPAQUE");
        }
    }
}

/// Makes the alpha-tested materials leaves: their colour multiplied, and with `through` as much
/// light passed on as reflected (KHR_materials_diffuse_transmission at a half, both halves twice
/// the colour, the passed light the colour map's too).
fn leaves(gltf: &mut Value, leaf: Leaf) {
    let gain = if leaf.through { 2.0 } else { 1.0 };
    let mut any = false;
    for material in list_mut(gltf, "materials") {
        if material["alphaMode"] != "MASK" {
            continue;
        }
        let was: Vec<f64> = material["pbrMetallicRoughness"]["baseColorFactor"].as_array().map(|f| f.iter().filter_map(Value::as_f64).collect()).unwrap_or_default();
        let at = |i: usize| was.get(i).copied().unwrap_or(1.0);
        let colour: Vec<f64> = (0..3).map(|i| at(i) * leaf.colour[i] * gain).collect();
        material["pbrMetallicRoughness"]["baseColorFactor"] = json!([colour[0], colour[1], colour[2], at(3)]);
        if leaf.through {
            let mut passed = json!({ "diffuseTransmissionFactor": 0.5, "diffuseTransmissionColorFactor": colour });
            if let Some(map) = material["pbrMetallicRoughness"].get("baseColorTexture").cloned() {
                passed["diffuseTransmissionColorTexture"] = map;
            }
            material["extensions"]["KHR_materials_diffuse_transmission"] = passed;
            any = true;
        }
    }
    if any {
        let name = json!("KHR_materials_diffuse_transmission");
        match gltf.get_mut("extensionsUsed").and_then(Value::as_array_mut) {
            Some(used) if !used.contains(&name) => used.push(name),
            Some(_) => {}
            None => gltf["extensionsUsed"] = json!([name]),
        }
    }
}

/// A path out of Poly Haven's file list, as one under the kit: no way up or out of it.
fn safe_rel(rel: &str) -> Option<PathBuf> {
    let mut path = PathBuf::new();
    for part in rel.split('/') {
        if part.is_empty() || part == "." || part == ".." || part.contains(['\\', ':']) {
            return None;
        }
        path.push(part);
    }
    Some(path)
}

fn merge_alpha(diffuse: &Path, alpha: &Path, out: &Path) -> Result<(), String> {
    let open = |path: &Path| image::open(path).map_err(|e| format!("{}: {e}", path.display()));
    let colour = open(diffuse)?.to_rgb8();
    let mut cover = open(alpha)?.to_luma8();
    let (w, h) = colour.dimensions();
    if cover.dimensions() != (w, h) {
        cover = image::imageops::resize(&cover, w, h, image::imageops::FilterType::Triangle);
    }
    let merged = image::RgbaImage::from_fn(w, h, |x, y| {
        let c = colour.get_pixel(x, y).0;
        image::Rgba([c[0], c[1], c[2], cover.get_pixel(x, y).0[0]])
    });
    merged.save(out).map_err(|e| format!("{}: {e}", out.display()))
}

/// What a colour map reflects on average, linear: a planet's ground is its own colour times the map
/// over this, so the map gives the ground its grain and not its colour.
fn mean_colour(path: &Path) -> Result<[f64; 3], String> {
    let image = image::open(path).map_err(|e| format!("{}: {e}", path.display()))?.to_rgb8();
    let linear: Vec<f64> = (0..256).map(|v| {
        let c = v as f64 / 255.0;
        if c <= 0.04045 { c / 12.92 } else { ((c + 0.055) / 1.055).powf(2.4) }
    }).collect();
    let mut sum = [0.0f64; 3];
    for pixel in image.pixels() {
        for (s, c) in sum.iter_mut().zip(pixel.0) {
            *s += linear[c as usize];
        }
    }
    let count = (image.width() as f64 * image.height() as f64).max(1.0);
    Ok(sum.map(|s| s / count))
}

// ------------------------------------------------------------ the download

struct Fetch {
    url: String,
    to: PathBuf,
    /// The bytes of the file to ask for, when not all of it.
    range: Option<(u64, u64)>,
    bytes: u64,
}

struct Model {
    file: PathBuf,
    gltf: Value,
    /// (base colour, alpha map, merged) of each image that takes its alpha map in.
    masks: Vec<(PathBuf, PathBuf, PathBuf)>,
}

fn agent() -> Result<ureq::Agent, String> {
    let tls = native_tls::TlsConnector::new().map_err(|e| format!("No secure connection: {e}"))?;
    Ok(ureq::AgentBuilder::new()
        .tls_connector(Arc::new(tls))
        .timeout_connect(Duration::from_secs(15))
        .timeout_read(Duration::from_secs(60))
        .user_agent(AGENT)
        .build())
}

fn said(e: ureq::Error) -> String {
    match e {
        ureq::Error::Status(code, _) => format!("Poly Haven answered {code}"),
        ureq::Error::Transport(t) => format!("No connection to Poly Haven ({t})"),
    }
}

fn read_json(agent: &ureq::Agent, url: &str) -> Result<Value, String> {
    let response = agent.get(url).call().map_err(said)?;
    serde_json::from_reader(response.into_reader().take(64 << 20)).map_err(|e| format!("{url}: {e}"))
}

/// A file of Poly Haven's list: its link and size. A link elsewhere is refused.
fn entry(v: &Value, what: &str) -> Result<(String, u64), String> {
    let url = v["url"].as_str().filter(|u| u.starts_with(FILES)).ok_or_else(|| format!("Poly Haven lists no {what}"))?;
    Ok((url.to_string(), v["size"].as_u64().unwrap_or(0)))
}

/// A map of an asset's list (`key` compared without case), as `format` at `maps`.
fn map_entry<'a>(files: &'a Value, key: &str, maps: &str, format: &str) -> Option<&'a Value> {
    let (_, map) = files.as_object()?.iter().find(|(k, _)| k.eq_ignore_ascii_case(key))?;
    map.get(maps)?.get(format)
}

fn name_of(url: &str) -> Result<PathBuf, String> {
    url.rsplit('/').next().and_then(safe_rel).ok_or_else(|| format!("{url}: not a file"))
}

/// One plant: its glTF read and made ready, and the files it needs added to `fetches`.
fn plan_plant(agent: &ureq::Agent, dir: &Path, plant: &Plant, fetches: &mut Vec<Fetch>) -> Result<Model, String> {
    let files = read_json(agent, &format!("{API}{}", plant.asset))?;
    let listed = &files["gltf"][PLANT_MAPS]["gltf"];
    let (url, _) = entry(listed, &format!("glTF of {}", plant.asset))?;
    let folder = dir.join(plant.asset);
    let mut gltf = read_json(agent, &url)?;
    let range = trim(&mut gltf, plant.heaviest, plant.lightest);

    let buffers: BTreeSet<String> = list(&gltf, "buffers").iter().filter_map(|b| b["uri"].as_str().map(str::to_string)).collect();
    let images: Vec<Option<String>> = list(&gltf, "images").iter().map(|i| i["uri"].as_str().map(str::to_string)).collect();
    let includes = listed["include"].as_object().ok_or_else(|| format!("{}: its glTF lists no files", plant.asset))?;
    for (rel, file) in includes {
        let is_buffer = buffers.contains(rel);
        if !is_buffer && !images.iter().flatten().any(|uri| uri == rel) {
            continue; // only a variant that was left out used it
        }
        let (url, bytes) = entry(file, rel)?;
        let to = folder.join(safe_rel(rel).ok_or_else(|| format!("{}: a file named {rel}", plant.asset))?);
        match range.filter(|_| is_buffer) {
            Some((from, end)) => fetches.push(Fetch { url, to, range: Some((from, end)), bytes: end - from }),
            None => fetches.push(Fetch { url, to, range: None, bytes }),
        }
    }

    let mut masks = Vec::new();
    for (image, uri) in images.iter().enumerate() {
        let Some(uri) = uri else { continue };
        let Some(listed) = alpha_map(uri, plant.asset, PLANT_MAPS).and_then(|key| map_entry(&files, &key, PLANT_MAPS, "png")) else { continue };
        let (Some(rel), Ok((url, bytes))) = (safe_rel(uri), entry(listed, "alpha map")) else { continue };
        let alpha = folder.join("textures").join(name_of(&url)?);
        fetches.push(Fetch { url, to: alpha.clone(), range: None, bytes });
        let merged = rel.with_extension("rgba.png");
        mask(&mut gltf, image, &merged.to_string_lossy().replace('\\', "/"));
        masks.push((folder.join(&rel), alpha, folder.join(merged)));
    }
    solid(&mut gltf);
    if let Some(leaf) = plant.leaf {
        leaves(&mut gltf, leaf);
    }
    Ok(Model { file: folder.join(name_of(&url)?), gltf, masks })
}

fn fetch(agent: &ureq::Agent, f: &Fetch, cancel: &AtomicBool, on_bytes: &mut dyn FnMut(u64)) -> Result<(), String> {
    // there from a download that was stopped or failed further on
    if f.bytes > 0 && fs::metadata(&f.to).is_ok_and(|m| m.len() == f.bytes) {
        on_bytes(f.bytes);
        return Ok(());
    }
    let name = f.to.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    if let Some(parent) = f.to.parent() {
        fs::create_dir_all(parent).map_err(|e| format!("{}: {e}", parent.display()))?;
    }
    let mut request = agent.get(&f.url);
    if let Some((from, end)) = f.range {
        request = request.set("Range", &format!("bytes={from}-{}", end - 1));
    }
    let response = request.call().map_err(said)?;
    if f.range.is_some() && response.status() != 206 {
        return Err(format!("{name}: Poly Haven sent the whole file where a part was asked for"));
    }
    let part = f.to.with_file_name(format!("{name}.part"));
    let mut out = fs::File::create(&part).map_err(|e| format!("{}: {e}", part.display()))?;
    let mut reader = response.into_reader();
    let mut buffer = vec![0u8; 1 << 16];
    let mut written = 0u64;
    loop {
        if cancel.load(Ordering::Relaxed) {
            drop(out);
            let _ = fs::remove_file(&part);
            return Err("Cancelled".into());
        }
        let n = reader.read(&mut buffer).map_err(|e| format!("{name}: {e}"))?;
        if n == 0 {
            break;
        }
        out.write_all(&buffer[..n]).map_err(|e| format!("{name}: {e}"))?;
        written += n as u64;
        on_bytes(n as u64);
    }
    drop(out);
    if f.bytes > 0 && written != f.bytes {
        let _ = fs::remove_file(&part);
        return Err(format!("{name}: {written} bytes came of {}", f.bytes));
    }
    fs::rename(&part, &f.to).map_err(|e| format!("{}: {e}", f.to.display()))
}

/// How a kit image is sampled, from the material slots that name it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Sampled {
    /// Colour (a base colour, the light a leaf passes on): sRGB.
    Colour,
    /// A tangent-space normal map: BC5, its blue rebuilt where it is sampled.
    Normal,
    /// Numbers (occlusion, roughness, metalness, how much passes): linear.
    Data,
}

/// Each image's use, by the material slots that name it through a texture (`*Texture`, at any
/// depth, extensions too): a normal map only when that is all it is, colour over data.
fn image_uses(gltf: &Value) -> Vec<Option<Sampled>> {
    let mut uses = vec![None; list(gltf, "images").len()];
    fn walk(v: &Value, gltf: &Value, uses: &mut Vec<Option<Sampled>>) {
        let Some(map) = v.as_object() else { return };
        for (key, slot) in map {
            if key.ends_with("Texture") {
                let image = index(&slot["index"]).and_then(|t| list(gltf, "textures").get(t)).and_then(|t| index(&t["source"]));
                if let Some(use_) = image.and_then(|i| uses.get_mut(i)) {
                    let this = if key == "normalTexture" {
                        Sampled::Normal
                    } else if key.contains("Color") || key.starts_with("emissive") {
                        Sampled::Colour
                    } else {
                        Sampled::Data
                    };
                    *use_ = Some(match (*use_, this) {
                        (None, t) => t,
                        (Some(a), b) if a == b => a,
                        (Some(Sampled::Colour), _) | (_, Sampled::Colour) => Sampled::Colour,
                        _ => Sampled::Data,
                    });
                }
            }
            walk(slot, gltf, uses);
        }
    }
    for material in list(gltf, "materials") {
        walk(material, gltf, &mut uses);
    }
    uses
}

/// `src` compressed for the GPU beside it, `<src>.ktx2` (the texture cache's cook: BC7, a normal map
/// BC5, with its mips): JPEG and PNG load as 4 bytes a texel, this as 1. Kept while newer than its
/// source, so an update cooks only what changed.
fn compress(src: &Path, use_: Sampled) -> Result<PathBuf, String> {
    let mut out = src.as_os_str().to_owned();
    out.push(".ktx2");
    let out = PathBuf::from(out);
    let modified = |p: &Path| fs::metadata(p).and_then(|m| m.modified()).ok();
    if let (Some(cooked), Some(source)) = (modified(&out), modified(src)) {
        if cooked >= source {
            return Ok(out);
        }
    }
    let opts = crate::texcache::CookOptions { srgb: use_ == Sampled::Colour, normal: use_ == Sampled::Normal, ..Default::default() };
    let bytes = crate::texcache::cook(src, &opts).map_err(|e| format!("{}: {e}", src.display()))?;
    let mut part = out.as_os_str().to_owned();
    part.push(".part");
    let part = PathBuf::from(part);
    fs::write(&part, bytes).map_err(|e| format!("{}: {e}", part.display()))?;
    fs::rename(&part, &out).map_err(|e| format!("{}: {e}", out.display()))?;
    Ok(out)
}

fn rel_of(dir: &Path, path: &Path) -> String {
    path.strip_prefix(dir).unwrap_or(path).to_string_lossy().replace('\\', "/")
}

/// Fills `dir` with the kit, Mature woods' plants too with `mature` or when it held them already.
/// What a stopped download left is kept and not fetched again.
pub fn download(dir: &Path, mature: bool, cancel: &AtomicBool, progress: &mut dyn FnMut(Progress)) -> Result<(), String> {
    let mature = mature || has_mature(dir);
    let agent = agent()?;
    fs::create_dir_all(dir).map_err(|e| format!("{}: {e}", dir.display()))?;
    // a kit of another recipe is not whole until this one is written; it stays listed as it was
    // meanwhile, so a download that stops leaves a kit that still plants and still says it is stale

    progress(Progress { done: 0, total: 0, step: "Asking Poly Haven".into() });
    let mut fetches = Vec::new();
    let mut models = Vec::new();
    for plant in PLANTS.iter().filter(|p| mature || !p.mature) {
        if cancel.load(Ordering::Relaxed) {
            return Err("Cancelled".into());
        }
        models.push((plant, plan_plant(&agent, dir, plant, &mut fetches)?));
    }
    let mut grounds = Map::new();
    let ground_maps = |asset: &str, tile: f64, fetches: &mut Vec<Fetch>| -> Result<Map<String, Value>, String> {
        let files = read_json(&agent, &format!("{API}{asset}"))?;
        let mut maps = Map::new();
        for (key, name) in [("Diffuse", "diffuse"), ("nor_gl", "normal"), ("arm", "arm")] {
            let listed = map_entry(&files, key, GROUND_MAPS, "jpg").ok_or_else(|| format!("{asset}: no {name} map"))?;
            let (url, bytes) = entry(listed, name)?;
            let to = dir.join(asset).join(name_of(&url)?);
            maps.insert(name.into(), json!(rel_of(dir, &to)));
            fetches.push(Fetch { url, to, range: None, bytes });
        }
        maps.insert("tile".into(), json!(tile));
        Ok(maps)
    };
    for layer in LAYERS {
        if cancel.load(Ordering::Relaxed) {
            return Err("Cancelled".into());
        }
        let maps = ground_maps(layer.asset, layer.tile, &mut fetches)?;
        grounds.insert(layer.kind.into(), Value::Object(maps));
    }
    for ground in GROUNDS {
        let mut maps = ground_maps(ground.asset, ground.tile, &mut fetches)?;
        maps.insert("tint".into(), json!(ground.tint));
        maps.insert("tintDry".into(), json!(ground.tint_dry));
        maps.insert("tintWoods".into(), json!(ground.tint_woods));
        maps.insert("albedo".into(), json!(ground.albedo));
        grounds.insert(ground.kind.into(), Value::Object(maps));
    }

    let total: u64 = fetches.iter().map(|f| f.bytes).sum();
    let mut done = 0u64;
    let mut told = Instant::now();
    for f in &fetches {
        let step = f.to.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
        fetch(&agent, f, cancel, &mut |n| {
            done += n;
            if told.elapsed() >= Duration::from_millis(150) {
                told = Instant::now();
                progress(Progress { done, total, step: step.clone() });
            }
        })?;
    }

    progress(Progress { done: total, total, step: "Preparing the plants".into() });
    for (_, model) in &models {
        for (diffuse, alpha, merged) in &model.masks {
            merge_alpha(diffuse, alpha, merged)?;
        }
    }
    // every image compressed, and named by the compressed file: the plants' by their glTFs, the
    // grounds' by the kit
    let mut cooks: Vec<(PathBuf, Sampled)> = Vec::new();
    for (_, model) in &models {
        let folder = model.file.parent().unwrap_or(dir);
        for (image, use_) in list(&model.gltf, "images").iter().zip(image_uses(&model.gltf)) {
            if let (Some(uri), Some(use_)) = (image["uri"].as_str(), use_) {
                cooks.push((folder.join(safe_rel(uri).ok_or_else(|| format!("an image named {uri}"))?), use_));
            }
        }
    }
    for maps in grounds.values_mut() {
        for (key, use_) in [("diffuse", Sampled::Colour), ("normal", Sampled::Normal), ("arm", Sampled::Data)] {
            if let Some(rel) = maps[key].as_str() {
                cooks.push((dir.join(rel), use_));
            }
        }
        if let Some(rel) = maps["diffuse"].as_str().map(str::to_string) {
            maps["mean"] = json!(mean_colour(&dir.join(rel))?);
        }
    }
    for (n, (src, use_)) in cooks.iter().enumerate() {
        if cancel.load(Ordering::Relaxed) {
            return Err("Cancelled".into());
        }
        progress(Progress { done: 0, total: 0, step: format!("Compressing the textures ({} of {})", n + 1, cooks.len()) });
        compress(src, *use_)?;
    }
    for (_, model) in models.iter_mut() {
        let uses = image_uses(&model.gltf);
        for (image, use_) in list_mut(&mut model.gltf, "images").zip(uses) {
            if let (Some(uri), Some(_)) = (image["uri"].as_str().map(str::to_string), use_) {
                image["uri"] = json!(format!("{uri}.ktx2"));
                image["mimeType"] = json!("image/ktx2");
            }
        }
    }
    for maps in grounds.values_mut() {
        for key in ["diffuse", "normal", "arm"] {
            if let Some(rel) = maps[key].as_str().map(str::to_string) {
                maps[key] = json!(format!("{rel}.ktx2"));
            }
        }
    }
    let mut plants = Vec::new();
    for (plant, model) in &models {
        let text = serde_json::to_vec(&model.gltf).map_err(|e| e.to_string())?;
        fs::write(&model.file, text).map_err(|e| format!("{}: {e}", model.file.display()))?;
        plants.push(json!({ "role": plant.role, "file": rel_of(dir, &model.file) }));
    }
    let kit = json!({
        "version": VERSION,
        "recipe": RECIPE,
        "source": "Poly Haven (polyhaven.com), CC0",
        "plants": plants,
        "ground": grounds,
    });
    fs::write(dir.join("kit.json"), serde_json::to_vec_pretty(&kit).map_err(|e| e.to_string())?).map_err(|e| format!("kit.json: {e}"))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Three meshes of 1, 4 and 2 triangles, one view an accessor, each with a material of its own
    /// texture and image; the third shares the first's material.
    fn three() -> Value {
        let mut accessors = Vec::new();
        let mut views = Vec::new();
        let mut meshes = Vec::new();
        let mut offset = 0;
        for (i, triangles) in [1u64, 4, 2].into_iter().enumerate() {
            let first = accessors.len();
            for (count, bytes) in [(triangles * 3, triangles * 36), (triangles * 3, triangles * 6)] {
                accessors.push(json!({ "bufferView": views.len(), "count": count }));
                views.push(json!({ "buffer": 0, "byteOffset": offset, "byteLength": bytes }));
                offset += bytes;
            }
            meshes.push(json!({ "primitives": [{ "attributes": { "POSITION": first }, "indices": first + 1, "material": if i == 2 { 0 } else { i } }] }));
        }
        json!({
            "scenes": [{ "nodes": [0, 1, 2] }],
            "nodes": [{ "mesh": 0, "name": "a" }, { "mesh": 1, "name": "b" }, { "mesh": 2, "name": "c" }],
            "meshes": meshes,
            "accessors": accessors,
            "bufferViews": views,
            "buffers": [{ "uri": "plant.bin", "byteLength": offset }],
            "materials": [
                { "name": "leaf", "alphaMode": "BLEND", "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } },
                { "name": "bark", "pbrMetallicRoughness": { "baseColorTexture": { "index": 1 } }, "normalTexture": { "index": 2 } },
            ],
            "textures": [{ "source": 0 }, { "source": 1 }, { "source": 2 }],
            "images": [{ "uri": "textures/plant_leaf_diff_1k.jpg", "mimeType": "image/jpeg" }, { "uri": "textures/plant_bark_diff_1k.jpg" }, { "uri": "textures/plant_bark_nor_gl_1k.jpg" }],
        })
    }

    #[test]
    fn a_heavy_variant_is_left_out_with_all_only_it_uses() {
        let mut gltf = three();
        // the second mesh (4 triangles) goes, with its material, two textures and two images
        let span = trim(&mut gltf, 2, 0).expect("something is left out");
        assert_eq!(gltf["meshes"].as_array().unwrap().len(), 2);
        assert_eq!(gltf["scenes"][0]["nodes"], json!([0, 1]));
        assert_eq!(gltf["nodes"][1]["name"], "c");
        assert_eq!(gltf["nodes"][1]["mesh"], 1);
        assert_eq!(gltf["materials"].as_array().unwrap().len(), 1);
        assert_eq!(gltf["images"], json!([{ "uri": "textures/plant_leaf_diff_1k.jpg", "mimeType": "image/jpeg" }]));
        // the third mesh's accessors are now the third and fourth, and its views too
        assert_eq!(gltf["meshes"][1]["primitives"][0], json!({ "attributes": { "POSITION": 2 }, "indices": 3, "material": 0 }));
        assert_eq!(gltf["accessors"][2]["bufferView"], 2);
        // the bytes from the first mesh's start to the third's end; the views start at them
        assert_eq!(span, (0, 42 + 168 + 84));
        assert_eq!(gltf["bufferViews"][2]["byteOffset"], 42 + 168);
        assert_eq!(gltf["buffers"][0]["byteLength"], 42 + 168 + 84);
    }

    #[test]
    fn the_lightest_variant_stays_under_any_limit() {
        let mut gltf = three();
        // 100, 4 and 2 triangles under a limit of 1: a file is never left with nothing
        gltf["accessors"][1]["count"] = json!(300);
        let span = trim(&mut gltf, 1, 0).expect("something is left out");
        assert_eq!(gltf["meshes"].as_array().unwrap().len(), 1);
        assert_eq!(gltf["nodes"], json!([{ "mesh": 0, "name": "c" }]));
        assert_eq!(span, (42 + 168, 42 + 168 + 84));
    }

    #[test]
    fn a_variant_too_light_is_left_out_too() {
        // 1, 4 and 2 triangles: between 2 and 4 the last two stay (a grown fir without its bare pole)
        let mut gltf = three();
        trim(&mut gltf, 4, 2).expect("something is left out");
        assert_eq!(gltf["meshes"].as_array().unwrap().len(), 2);
        assert_eq!(gltf["scenes"][0]["nodes"], json!([0, 1]));
        assert_eq!(gltf["nodes"][0]["name"], "b");
        // no limit above: only the floor
        let mut gltf = three();
        trim(&mut gltf, 0, 3).expect("something is left out");
        assert_eq!(gltf["meshes"].as_array().unwrap().len(), 1);
        // none between: the lightest stays, as under a limit above alone
        let mut gltf = three();
        trim(&mut gltf, 0, 50).expect("something is left out");
        assert_eq!(gltf["nodes"], json!([{ "mesh": 0, "name": "a" }]));
    }

    #[test]
    fn mature_woods_plants_are_fetched_only_for_them() {
        let mature: Vec<&Plant> = PLANTS.iter().filter(|p| p.mature).collect();
        assert_eq!(mature.len(), 1);
        assert_eq!(mature[0].role, "grown");
        assert!(mature[0].lightest > 0, "fir_tree_01's light variant is a bare pole");
        assert!(PLANTS.iter().filter(|p| !p.mature).all(|p| p.role != "grown"));
        // a kit that holds them says so, and keeps them when brought up to date
        let dir = std::env::temp_dir().join(format!("fv-backdrop-kit-mature-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("kit.json"), json!({ "recipe": RECIPE, "plants": [{ "role": "tree", "file": "a" }] }).to_string()).unwrap();
        assert!(!status(&dir).mature);
        fs::write(dir.join("kit.json"), json!({ "recipe": RECIPE, "plants": [{ "role": "grown", "file": "b" }] }).to_string()).unwrap();
        assert!(status(&dir).mature);
        assert!(has_mature(&dir));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn views_are_rebased_onto_the_bytes_kept() {
        let mut gltf = three();
        // the first two meshes are heavy now: only the last, at the buffer's end, stays
        gltf["accessors"][0]["count"] = json!(300);
        gltf["accessors"][1]["count"] = json!(300);
        let span = trim(&mut gltf, 2, 0).unwrap();
        assert_eq!(span, (42 + 168, 42 + 168 + 84));
        assert_eq!(gltf["bufferViews"][0]["byteOffset"], 0);
        assert_eq!(gltf["bufferViews"][1]["byteOffset"], 72);
        assert_eq!(gltf["buffers"][0]["byteLength"], 84);
        assert_eq!(gltf["scenes"][0]["nodes"], json!([0]));
    }

    #[test]
    fn a_file_with_nothing_too_heavy_is_fetched_whole() {
        let mut gltf = three();
        let before = gltf.clone();
        assert_eq!(trim(&mut gltf, 0, 0), None);
        assert_eq!(trim(&mut gltf, 100, 0), None);
        assert_eq!(gltf, before);
        gltf["skins"] = json!([{}]);
        assert_eq!(trim(&mut gltf, 2, 0), None, "a layout this doesn't follow is left alone");
    }

    #[test]
    fn an_alpha_map_is_named_after_its_base_colour() {
        assert_eq!(alpha_map("textures/dandelion_01_diff_1k.jpg", "dandelion_01", "1k").as_deref(), Some("alpha"));
        assert_eq!(alpha_map("textures/fir_sapling_twigs_diff_1k.jpg", "fir_sapling", "1k").as_deref(), Some("twigs_alpha"));
        assert_eq!(alpha_map("textures/fir_sapling_twigs_nor_gl_1k.jpg", "fir_sapling", "1k"), None);
        assert_eq!(alpha_map("textures/other_diff_1k.jpg", "fir_sapling", "1k"), None);
        let files = json!({ "Alpha": { "1k": { "png": { "url": "x" } } }, "twigs_alpha": { "1k": { "png": { "url": "y" } } } });
        assert_eq!(map_entry(&files, "alpha", "1k", "png").unwrap()["url"], "x");
        assert_eq!(map_entry(&files, "twigs_alpha", "1k", "png").unwrap()["url"], "y");
        assert!(map_entry(&files, "bark_alpha", "1k", "png").is_none());
    }

    #[test]
    fn a_masked_image_makes_its_materials_alpha_tested() {
        let mut gltf = three();
        mask(&mut gltf, 0, "textures/plant_leaf_diff_1k.rgba.png");
        assert_eq!(gltf["images"][0], json!({ "uri": "textures/plant_leaf_diff_1k.rgba.png" }));
        assert_eq!(gltf["materials"][0]["alphaMode"], "MASK");
        assert_eq!(gltf["materials"][0]["alphaCutoff"], 0.5);
        assert!(gltf["materials"][1].get("alphaMode").is_none());
    }

    #[test]
    fn a_blend_with_nothing_to_blend_is_made_solid() {
        let mut gltf = json!({
            "materials": [
                { "alphaMode": "BLEND" },
                { "alphaMode": "BLEND", "pbrMetallicRoughness": { "baseColorFactor": [1.0, 1.0, 1.0, 0.4] } },
                { "alphaMode": "MASK", "alphaCutoff": 0.5 },
                {}
            ]
        });
        solid(&mut gltf);
        assert_eq!(gltf["materials"][0]["alphaMode"], "OPAQUE");
        assert_eq!(gltf["materials"][1]["alphaMode"], "BLEND", "its colour says it is see-through");
        assert_eq!(gltf["materials"][2]["alphaMode"], "MASK");
        assert!(gltf["materials"][3].get("alphaMode").is_none());
    }

    #[test]
    fn leaves_pass_light_on_and_take_their_colour() {
        let mut gltf = three();
        mask(&mut gltf, 0, "textures/plant_leaf_diff_1k.rgba.png");
        let bark = gltf["materials"][1].clone();
        leaves(&mut gltf, Leaf { colour: [1.5, 2.0, 0.5], through: true });
        let leaf = &gltf["materials"][0];
        // reflected and passed on alike: a half each of twice the colour
        assert_eq!(leaf["pbrMetallicRoughness"]["baseColorFactor"], json!([3.0, 4.0, 1.0, 1.0]));
        let passed = &leaf["extensions"]["KHR_materials_diffuse_transmission"];
        assert_eq!(passed["diffuseTransmissionFactor"], 0.5);
        assert_eq!(passed["diffuseTransmissionColorFactor"], json!([3.0, 4.0, 1.0]));
        assert_eq!(passed["diffuseTransmissionColorTexture"], json!({ "index": 0 }));
        assert_eq!(gltf["extensionsUsed"], json!(["KHR_materials_diffuse_transmission"]));
        assert_eq!(gltf["materials"][1], bark, "what is not alpha-tested is no leaf");

        // a colour alone: over the factor the file has, and no extension
        let mut gltf = three();
        gltf["materials"][0]["alphaMode"] = json!("MASK");
        gltf["materials"][0]["pbrMetallicRoughness"]["baseColorFactor"] = json!([0.5, 0.5, 0.5, 0.8]);
        leaves(&mut gltf, Leaf { colour: [0.8, 1.2, 1.0], through: false });
        assert_eq!(gltf["materials"][0]["pbrMetallicRoughness"]["baseColorFactor"], json!([0.4, 0.6, 0.5, 0.8]));
        assert!(gltf["materials"][0].get("extensions").is_none());
        assert!(gltf.get("extensionsUsed").is_none());
    }

    #[test]
    fn a_listed_path_stays_under_the_kit() {
        assert_eq!(safe_rel("textures/a.jpg"), Some(PathBuf::from("textures").join("a.jpg")));
        for bad in ["../a.jpg", "textures/../../a", "/etc/passwd", "C:/a", "a\\..\\b", ""] {
            assert_eq!(safe_rel(bad), None, "{bad}");
        }
        assert!(entry(&json!({ "url": "https://example.com/a.jpg", "size": 1 }), "file").is_err());
        assert!(entry(&json!({ "url": "https://dl.polyhaven.org/file/a.jpg", "size": 1 }), "file").is_ok());
    }

    #[test]
    fn a_kit_is_ready_once_its_list_is_written() {
        let dir = std::env::temp_dir().join(format!("fv-backdrop-kit-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        assert!(!ready(&dir));
        assert!(!status(&dir).stale, "an empty folder has nothing to bring up to date");
        fs::write(dir.join("kit.json"), json!({ "version": VERSION, "recipe": RECIPE + 1, "plants": [] }).to_string()).unwrap();
        assert!(!ready(&dir), "another recipe's kit is downloaded again");
        assert!(status(&dir).stale, "and says it only needs bringing up to date");
        fs::write(dir.join("kit.json"), json!({ "version": VERSION, "recipe": RECIPE, "plants": [] }).to_string()).unwrap();
        assert!(ready(&dir));
        assert!(!status(&dir).stale);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_ground_maps_mean_is_linear() {
        let dir = std::env::temp_dir().join(format!("fv-backdrop-kit-mean-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("ground.png");
        // half black, half sRGB 188 (a linear 0.5) in red; green all sRGB 255; blue none
        image::RgbImage::from_fn(8, 8, |x, _| image::Rgb([if x < 4 { 0 } else { 188 }, 255, 0])).save(&src).unwrap();
        let mean = mean_colour(&src).unwrap();
        assert!((mean[0] - 0.25).abs() < 0.005, "{mean:?}");
        assert!((mean[1] - 1.0).abs() < 1e-9 && mean[2] == 0.0, "{mean:?}");
        assert!(mean_colour(&dir.join("none.png")).is_err());
        fs::remove_dir_all(&dir).unwrap();
        // a planet's own grounds are no backdrop's kind
        assert!(LAYERS.iter().all(|l| GROUNDS.iter().all(|g| g.kind != l.kind)));
    }

    /// The real download, into FV_BACKDROP_KIT_DIR (with FV_BACKDROP_MATURE set, Mature woods' too):
    /// `cargo test backdrop_kit -- --ignored`.
    #[test]
    #[ignore]
    fn the_kit_downloads() {
        let dir = PathBuf::from(std::env::var("FV_BACKDROP_KIT_DIR").expect("FV_BACKDROP_KIT_DIR"));
        let mature = std::env::var("FV_BACKDROP_MATURE").is_ok();
        let mut last = 0;
        download(&dir, mature, &AtomicBool::new(false), &mut |p| {
            if p.total > 0 && p.done * 10 / p.total != last {
                last = p.done * 10 / p.total;
                println!("{} of {} MB ({})", p.done >> 20, p.total >> 20, p.step);
            }
        })
        .unwrap();
        assert!(ready(&dir));
    }

    #[test]
    fn images_are_compressed_by_what_their_materials_sample() {
        let mut gltf = three();
        mask(&mut gltf, 0, "textures/plant_leaf_diff_1k.rgba.png");
        // the bark's roughness map, and an image both a normal map and data elsewhere
        gltf["images"].as_array_mut().unwrap().extend([json!({ "uri": "rough.jpg" }), json!({ "uri": "both.jpg" })]);
        gltf["textures"].as_array_mut().unwrap().extend([json!({ "source": 3 }), json!({ "source": 4 })]);
        gltf["materials"][1]["pbrMetallicRoughness"]["metallicRoughnessTexture"] = json!({ "index": 3 });
        gltf["materials"][1]["occlusionTexture"] = json!({ "index": 4 });
        gltf["materials"][0]["normalTexture"] = json!({ "index": 4 });
        leaves(&mut gltf, Leaf { colour: [1.0, 1.0, 1.0], through: true });
        assert_eq!(
            image_uses(&gltf),
            vec![Some(Sampled::Colour), Some(Sampled::Colour), Some(Sampled::Normal), Some(Sampled::Data), Some(Sampled::Data)]
        );
        // an image no material names is not cooked
        gltf["images"].as_array_mut().unwrap().push(json!({ "uri": "loose.jpg" }));
        assert_eq!(image_uses(&gltf)[5], None);
    }

    #[test]
    fn a_compressed_image_is_kept_while_newer_than_its_source() {
        let dir = std::env::temp_dir().join(format!("fv-backdrop-kit-cook-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("leaf.png");
        image::RgbaImage::from_fn(64, 64, |x, y| image::Rgba([x as u8 * 4, y as u8 * 4, 90, if x < 32 { 255 } else { 0 }])).save(&src).unwrap();
        let out = compress(&src, Sampled::Colour).unwrap();
        assert_eq!(out, dir.join("leaf.png.ktx2"));
        let bytes = fs::read(&out).unwrap();
        assert_eq!(&bytes[..5], &[0xAB, 0x4B, 0x54, 0x58, 0x20], "a KTX file");
        let cooked = fs::metadata(&out).unwrap().modified().unwrap();
        std::thread::sleep(Duration::from_millis(20));
        compress(&src, Sampled::Colour).unwrap();
        assert_eq!(fs::metadata(&out).unwrap().modified().unwrap(), cooked, "not cooked again");
        let normal = dir.join("nor.png");
        image::RgbaImage::from_pixel(64, 64, image::Rgba([128, 128, 255, 255])).save(&normal).unwrap();
        assert!(compress(&normal, Sampled::Normal).is_ok());
        fs::remove_dir_all(&dir).unwrap();
    }
}
