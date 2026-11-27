#include "browser/asset_index.h"
#include "browser/lru.h"
#include "browser/search.h"
#include "browser/thumbnails.h"
#include "browser/user_data.h"
#include "core/file_reader.h"
#include "core/file_writer.h"
#include "core/common.h"
#include "render/textures.h"
#include "test.h"

namespace {
Asset asset_of(AssetKind kind, const std::string& name, const std::string& shelf = "") {
    Asset asset;
    asset.kind = kind;
    asset.name = name;
    asset.lowerName = lower_text(name);
    asset.shelf = shelf;
    asset.lowerShelf = lower_text(shelf);
    asset.metaKnown = true;
    return asset;
}
bool matches(const std::string& text, const Asset& asset, const AssetFacts& facts = {}) {
    SearchQuery query = parse_search(text);
    CHECK_EQ(query.error, std::string());
    return search_matches(query, asset, facts);
}
fs::path write_scratch(const std::string& path, const std::string& bytes) {
    fs::path file = test::scratch() / fs::u8path(path);
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
    return file;
}
void build_index(AssetIndex& index, Vfs& vfs) {
    int calls = 0;
    while (!index_step(index, vfs, deadline_in(60000)) && calls < 100)
        calls++;
    CHECK_EQ(index.stage, IX_DONE);
}
// A DXT1 file of size x size pixels with every mip level down to 1 x 1, level n filled with the byte n.
std::vector<uint8_t> dxt1_with_mips(uint32_t size) {
    std::vector<uint8_t> bytes(128, 0);
    memcpy(bytes.data(), "DDS ", 4);
    bytes[4] = 124;  // the header's size
    uint32_t mips = 0;
    for (uint32_t level = size; level; level /= 2)
        mips++;
    uint32_t fields[3] = {size, size, mips};
    memcpy(bytes.data() + 12, fields, 8);
    memcpy(bytes.data() + 28, fields + 2, 4);
    memcpy(bytes.data() + 84, "DXT1", 4);
    for (uint32_t level = 0, side = size; level < mips; level++, side = std::max(1u, side / 2))
        bytes.insert(bytes.end(), (size_t)std::max(1u, side / 4) * std::max(1u, side / 4) * 8, (uint8_t)level);
    return bytes;
}
}  // namespace

TEST(search_words_phrases_patterns) {
    Asset barrel = asset_of(A_MODEL, "props/Barrels/barrel_rusty_01");
    CHECK(matches("barrel", barrel));
    CHECK(matches("BARREL rusty", barrel));
    CHECK(!matches("barrel clean", barrel));
    CHECK(!matches("!rusty", barrel));
    CHECK(matches("barrel !clean", barrel));
    CHECK(matches("\"rels/barrel\"", barrel));
    CHECK(!matches("\"barrel 01\"", barrel));
    CHECK(matches("bar*01", barrel));  // a pattern matches a part of the name
    CHECK(matches("barrel_rust?_01", barrel));
    CHECK(!matches("barrel_rust?_02", barrel));
    CHECK(matches("", barrel));
    CHECK(pattern_matches("a*b?d", "aXXbcd"));
    CHECK(!pattern_matches("a*b?d", "aXXbd"));
    CHECK(pattern_matches("**", ""));
}

TEST(search_filters_or_within_a_key_and_across) {
    Asset barrel = asset_of(A_MODEL, "props/barrels/barrel_01", "Props/barrels");
    Asset rock = asset_of(A_TEXTURE, "rocks/granite");
    CHECK(matches("t:model", barrel));
    CHECK(matches("t:models", barrel));  // the plural and a prefix both name the kind
    CHECK(matches("t:tex", rock));
    CHECK(!matches("t:texture", barrel));
    CHECK(matches("t:texture t:model", barrel));    // one key: any of its values
    CHECK(!matches("t:model k:vehicles", barrel));  // two keys: both
    CHECK(matches("k:barrels", barrel));
    CHECK(matches("k:props", barrel));
    CHECK(matches("in:props", barrel));
    CHECK(matches("in:props/barrels/", barrel));
    CHECK(!matches("in:prop", barrel));  // not a whole folder name
    CHECK(!matches("!t:model", barrel));
    SearchQuery query = parse_search("t:model t:texture k:barrels !k:x tri<5 tri>1");
    CHECK_EQ(query.groups.size(), 5u);  // t (two values), k, !k, and each numeric term
    CHECK_EQ(query.groups[0].size(), 2u);
}

TEST(search_numbers_and_unknown_metadata) {
    Asset crate = asset_of(A_MODEL, "props/crate");
    crate.triangles = 1200;
    crate.extent[0] = 2;
    crate.extent[1] = 3.5f;
    crate.bytes = 4096;
    CHECK(matches("tri<5000", crate));
    CHECK(matches("tri>=1200 tri<=1200", crate));
    CHECK(matches("tri=1200", crate));
    CHECK(matches("tri:1200", crate));
    CHECK(!matches("tri>1200", crate));
    CHECK(matches("size>3 size<4", crate));  // the largest side
    CHECK(matches("kb=4", crate));
    CHECK(!matches("tex>0", crate));  // a texture's number: a model has none
    Asset unread = asset_of(A_MODEL, "props/unread");
    unread.metaKnown = false;
    CHECK(!matches("tri<5000", unread));   // not read yet: no numeric term matches,
    CHECK(!matches("!tri<5000", unread));  // negated or not
    Asset texture = asset_of(A_TEXTURE, "ground/mud");
    texture.width = 2048;
    texture.height = 1024;
    CHECK(matches("tex>=2048", texture));
    CHECK(!matches("tri<10", texture));
}

TEST(search_user_lists_and_uses) {
    Asset barrel = asset_of(A_MODEL, "props/barrel");
    barrel.collision = true;
    BrowserUser user;
    std::string key = asset_key(A_MODEL, "props/barrel");
    user.favorites.insert(key);
    user.collections["Village Set"].insert(key);
    user.tags[key].insert("Rusty");
    AssetFacts facts{3, &user};
    CHECK(matches("fav:yes", barrel, facts));
    CHECK(!matches("fav:no", barrel, facts));
    CHECK(matches("col:\"village set\"", barrel, facts));
    CHECK(!matches("col:village", barrel, facts));
    CHECK(matches("tag:rusty", barrel, facts));
    CHECK(matches("used:yes coll:yes", barrel, facts));
    CHECK(!matches("used:no", barrel, facts));
    CHECK(matches("used:no fav:no", barrel, AssetFacts{}));
}

TEST(search_reports_what_it_does_not_understand) {
    SearchQuery query = parse_search("barrel color:red tri<lots fav:maybe k: wall");
    CHECK(query.error.find("unknown filter color:") != std::string::npos);
    CHECK(query.error.find("tri<lots: not a number") != std::string::npos);
    CHECK(query.error.find("fav: takes yes or no") != std::string::npos);
    CHECK(query.error.find("k: needs a value") != std::string::npos);
    CHECK_EQ(query.groups.size(), 2u);               // the words still count
    CHECK(parse_search("wall_01:x").error.empty());  // letters, then not a comparison: a word
}

TEST(index_lists_archives_and_overlay) {
    Vfs vfs;
    std::string err;
    CHECK(vfs.open(test::fixture("game"), err));
    vfs.overlay = test::scratch() / "overlay";
    write_scratch("overlay/particles/fx/smoke.particle", "p");
    write_scratch("overlay/sounds/single/env/wind.raw_options", "o");
    write_scratch("overlay/sounds/single/env/wind.high.ogg", std::string(100, 'x'));
    write_scratch("overlay/sounds/single/env/lone.ogg", "x");  // audio without options: no asset
    write_scratch("overlay/sounds/composite/env/storm.composite_sound", "c");
    write_scratch("overlay/models/import/box.model/vertices", "v");  // no settings: no asset
    AssetIndex index;
    build_index(index, vfs);
    CHECK_EQ(index.assets[A_MODEL].size(), 1u);
    const Asset* plywood = find_asset(index, A_MODEL, "props/cover/plywood_01");
    CHECK(plywood != nullptr);
    if (plywood) {
        CHECK_EQ(plywood->file, std::string("models/props/cover/plywood_01.model/settings"));
        CHECK_EQ(plywood->group, std::string("Props"));
        CHECK(plywood->metaKnown);
        CHECK_EQ(plywood->triangles, 0);  // the template's surface counts no primitives
        CHECK_NEAR(plywood->extent[1], 1.0, 1e-6);
        CHECK(!plywood->collision);
        CHECK(plywood->textures == std::vector<std::string>{"props/covers/plywood"});  // its material's t_albedo
        CHECK_EQ(plywood->textureStamp, 0u);  // a texture the game lacks adds nothing
        CHECK(!plywood->overlay);
        CHECK(plywood->bytes > 0);
    }
    const Asset* blocks = find_asset(index, A_TEXTURE, "test/two_blocks");
    CHECK(blocks != nullptr);
    if (blocks) {
        CHECK_EQ(blocks->width, 8);
        CHECK_EQ(blocks->height, 4);
        CHECK_EQ(blocks->format, std::string("DXT1"));
    }
    const Asset* smoke = find_asset(index, A_PARTICLE, "fx/smoke");
    CHECK(smoke && smoke->overlay);
    CHECK_EQ(index.assets[A_SOUND].size(), 2u);
    const Asset* wind = find_asset(index, A_SOUND, "env/wind");
    CHECK(wind && wind->shelf == "single" && wind->bytes == 101);  // its options and its audio
    const Asset* storm = find_asset(index, A_SOUND, "env/storm");
    CHECK(storm && storm->shelf == "composite");
    CHECK_EQ(index.folders[A_SOUND].count, 2);
    CHECK_EQ(index.folders[A_SOUND].folders.size(), 1u);
    CHECK_EQ(index.folders[A_SOUND].folders[0].path, std::string("env/"));
}

TEST(index_stamps_follow_the_files_and_the_cache_keeps_metadata) {
    Vfs vfs;
    std::string err;
    CHECK(vfs.open(test::fixture("game"), err));
    vfs.overlay = test::scratch() / "overlay";
    AssetIndex first;
    first.cacheFile = test::scratch() / "cache" / "index.tsv";
    build_index(first, vfs);
    CHECK(first.metaRead);
    CHECK(first.cacheWriter != nullptr);
    if (first.cacheWriter)
        first.cacheWriter->wait();  // written on its own thread
    CHECK(fs::exists(first.cacheFile));
    uint64_t stamp = first.assets[A_TEXTURE][0].stamp;
    // A second build takes the metadata from the cache file: nothing is read from the game files.
    AssetIndex second;
    second.cacheFile = first.cacheFile;
    build_index(second, vfs);
    CHECK(!second.metaRead);
    CHECK_EQ(second.assets[A_TEXTURE][0].width, 8);
    CHECK_EQ(second.assets[A_TEXTURE][0].stamp, stamp);
    CHECK(!second.assets[A_MODEL][0].textures.empty());  // a model's textures kept too
    CHECK(second.assets[A_MODEL][0].textures == first.assets[A_MODEL][0].textures);
    // A texture in the overlay: a new stamp, its metadata read again (the cache's is for the old stamp).
    std::vector<uint8_t> dds = dxt1_with_mips(16);
    write_scratch("overlay/textures/test/two_blocks.dds", std::string(dds.begin(), dds.end()));
    index_restart(second);
    build_index(second, vfs);
    CHECK(second.metaRead);
    CHECK(second.assets[A_TEXTURE][0].stamp != stamp);
    CHECK_EQ(second.assets[A_TEXTURE][0].width, 16);
    CHECK(second.assets[A_TEXTURE][0].overlay);
}

TEST(index_steps_stop_at_their_deadline_and_restart_with_the_archives) {
    Vfs vfs;
    std::string err;
    CHECK(vfs.open(test::fixture("game"), err));
    AssetIndex index;
    CHECK(!index_step(index, vfs, deadline_in(0)));  // a deadline already past: a slice, not the whole index
    CHECK(index.stage != IX_DONE);
    build_index(index, vfs);
    CHECK(index.slices >= 2);
    CHECK(index.vfsGeneration == vfs.generation);
    CHECK(vfs.open(test::fixture("game"), err));  // the archives again: the index starts over
    CHECK(!index_step(index, vfs, deadline_in(0)));
    CHECK_EQ(index.slices, 1);
}

TEST(index_counts_uses_in_a_project) {
    Vfs vfs;
    std::string err;
    CHECK(vfs.open(test::fixture("game"), err));
    AssetIndex index;
    build_index(index, vfs);
    bc::Node root;
    root.type = bc::TABLE;
    for (const char* text : {"props/cover/plywood_01", "props/cover/plywood_01", "test/two_blocks", "nothing"}) {
        bc::Node value;
        value.type = bc::STRING;
        value.set_text(text);
        bc::Node object;
        object.type = bc::TABLE;
        object.kids.push_back(value);
        root.kids.push_back(object);
    }
    std::vector<int> uses[A_KIND_COUNT];
    count_uses(root, index, uses);
    CHECK_EQ(uses[A_MODEL].size(), 1u);
    CHECK_EQ(uses[A_MODEL][0], 2);
    CHECK_EQ(uses[A_TEXTURE][0], 1);
}

TEST(user_lists_round_trip_and_recent_order) {
    BrowserUser user;
    for (int number = 0; number < 40; number++)
        note_recent(user, asset_key(A_MODEL, "m" + std::to_string(number)));
    note_recent(user, asset_key(A_MODEL, "m35"));  // again: to the front, once
    CHECK_EQ(user.recent.size(), kMaxRecent);
    CHECK_EQ(user.recent[0], std::string("model:m35"));
    CHECK_EQ(user.recent[1], std::string("model:m39"));
    toggle_favorite(user, "model:a");
    toggle_favorite(user, "model:b");
    toggle_favorite(user, "model:a");                // twice: out again
    user.collections["Set\tone"].insert("model:b");  // a tab in a name becomes a space
    user.collections["Empty"];
    user.tags["model:b"].insert("old");
    user.searches.push_back({"Big", "tri>10000 !k:terrain"});
    fs::path file = test::scratch() / "browser.tsv";
    std::ofstream(file, std::ios::binary) << user_text(user);
    BrowserUser loaded;
    CHECK(load_user(loaded, file));
    CHECK(loaded.favorites == std::set<std::string>{"model:b"});
    CHECK(loaded.recent == user.recent);
    CHECK_EQ(loaded.collections.size(), 2u);
    CHECK(loaded.collections["Set one"] == std::set<std::string>{"model:b"});
    CHECK(loaded.collections["Empty"].empty());
    CHECK(loaded.tags["model:b"] == std::set<std::string>{"old"});
    CHECK_EQ(loaded.searches.size(), 1u);
    CHECK_EQ(loaded.searches[0].query, std::string("tri>10000 !k:terrain"));
    CHECK(!load_user(loaded, test::scratch() / "missing.tsv"));
    CHECK(loaded.favorites.empty());
}

TEST(lru_cache_drops_the_least_recently_used_but_not_this_frame) {
    LruCache<int> cache(2);
    std::vector<int> evicted;
    CHECK(cache.put("a", 1, 1, evicted));
    CHECK(cache.put("b", 2, 2, evicted));
    CHECK(cache.find("a", 3) != nullptr);  // a used again: b is now the oldest
    CHECK(cache.put("c", 3, 4, evicted));
    CHECK(evicted == std::vector<int>{2});
    CHECK(cache.find("b", 4) == nullptr);
    CHECK(cache.find("a", 5) != nullptr);
    CHECK(cache.find("c", 5) != nullptr);
    CHECK(!cache.put("d", 4, 5, evicted));  // both used in frame 5: nothing to drop, d refused
    CHECK_EQ(cache.size(), 2u);
    CHECK(cache.put("c", 30, 5, evicted));  // a key again: its old value goes out
    CHECK(evicted == (std::vector<int>{2, 3}));
    CHECK_EQ(*cache.find("c", 6), 30);
    std::vector<int> left = cache.clear();
    CHECK_EQ(left.size(), 2u);
    CHECK_EQ(cache.size(), 0u);
}

TEST(thumbnail_keys_follow_name_and_stamp) {
    Asset crate = asset_of(A_MODEL, "props/crate");
    crate.stamp = 0x1234;
    std::string file = thumb_file_name(crate);
    CHECK_EQ(thumb_key(crate), std::string("model:props/crate@1234.0"));
    CHECK_EQ(file.size(), 20u);  // 16 hex digits and .dds
    CHECK_EQ(file.substr(16), std::string(".dds"));
    CHECK_EQ(thumb_file_name(crate), file);
    crate.stamp = 0x1235;
    CHECK(thumb_file_name(crate) != file);
    file = thumb_file_name(crate);
    crate.textureStamp = 7;
    CHECK(thumb_file_name(crate) != file);
    Asset texture = asset_of(A_TEXTURE, "props/crate");
    texture.stamp = 0x1234;
    CHECK(thumb_key(texture) != thumb_key(asset_of(A_MODEL, "props/crate")));
}

TEST(small_dds_reads_only_the_small_mips) {
    Vfs vfs;
    vfs.mem["textures/big.dds"] = dxt1_with_mips(64);  // 64, 32, 16, 8, 4, 2, 1
    std::vector<uint8_t> bytes;
    CHECK(read_small_dds(vfs, "textures/big.dds", 16, bytes));
    CHECK_EQ(rd32(bytes, 12), 16u);
    CHECK_EQ(rd32(bytes, 16), 16u);
    CHECK_EQ(rd32(bytes, 28), 5u);
    CHECK_EQ(bytes.size(), 128u + 128 + 32 + 8 + 8 + 8);  // 16: 16 blocks, 8: 4, 4 / 2 / 1: one block each
    CHECK_EQ(bytes[128], 2);                              // the first level kept is level 2
    CHECK(read_small_dds(vfs, "textures/big.dds", 4096, bytes));
    CHECK(bytes == vfs.mem["textures/big.dds"]);  // small enough already: the whole file
    CHECK(!read_small_dds(vfs, "textures/missing.dds", 16, bytes));
    std::vector<uint8_t> part;
    CHECK(vfs.read_range("textures/big.dds", 4, 4, part));
    CHECK_EQ(rd32(part, 0), 124u);
    CHECK(vfs.read_range("textures/big.dds", 1u << 30, 10, part));
    CHECK(part.empty());
}

TEST(vfs_read_range_from_archives_and_overlay) {
    Vfs vfs;
    std::string err;
    CHECK(vfs.open(test::fixture("game"), err));
    std::vector<uint8_t> part;
    CHECK(vfs.read_range("test/override.txt", 1, 2, part));
    CHECK_EQ(std::string(part.begin(), part.end()), std::string("ew"));
    CHECK(vfs.read_range("test/override.txt", 2, UINT64_MAX, part));
    CHECK_EQ(std::string(part.begin(), part.end()), std::string("w\n"));
    vfs.overlay = test::scratch();
    write_scratch("test/override.txt", "overlay\n");
    CHECK(vfs.read_range("test/override.txt", 0, 4, part));
    CHECK_EQ(std::string(part.begin(), part.end()), std::string("over"));
    CHECK(!vfs.read_range("test/missing.txt", 0, 4, part));
}

TEST(file_writer_writes_in_order_in_the_background) {
    fs::path folder = test::scratch() / "written" / "deeper";
    {
        FileWriter writer;
        writer.wait();  // nothing queued: returns at once
        writer.write(folder / "a.bin", {1, 2, 3});
        writer.write(folder / "a.bin", {4});  // the later write wins
        writer.write(folder / "b.bin", {5, 6});
        writer.wait();
        CHECK(test::read_file(folder / "a.bin") == std::vector<uint8_t>{4});
        writer.write(folder / "c.bin", {7});
    }  // destroyed: the queued file is still written
    CHECK(test::read_file(folder / "b.bin") == (std::vector<uint8_t>{5, 6}));
    CHECK(test::read_file(folder / "c.bin") == std::vector<uint8_t>{7});
}

TEST(file_reader_reads_in_order_in_the_background) {
    fs::path folder = test::scratch() / "to_read";
    fs::path present = write_scratch("to_read/present.bin", "abc");
    FileReader reader;
    CHECK(reader.take().empty());
    reader.read(present);
    reader.read(folder / "missing.bin");
    reader.wait();
    std::vector<FileRead> reads = reader.take();
    CHECK_EQ(reads.size(), 2u);
    if (reads.size() == 2) {
        CHECK(reads[0].path == present && reads[0].found);
        CHECK_EQ(std::string(reads[0].bytes.begin(), reads[0].bytes.end()), std::string("abc"));
        CHECK(!reads[1].found && reads[1].bytes.empty());
    }
    CHECK(reader.take().empty());
    reader.read(present);
    reader.wait();
    reader.cancel();  // a finished read not taken is forgotten
    CHECK(reader.take().empty());
}
