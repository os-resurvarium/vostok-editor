// Materials read from the game's .material files.
#include "render/materials.h"
#include "render/renderer.h"
#include "render/textures.h"

// table -> name -> value; null when missing.
static const bc::Node* param(const bc::Node* table, const char* name) {
    const bc::Node* entry = table ? table->child(name) : nullptr;
    return entry ? entry->child("value") : nullptr;
}
std::string pstr(const bc::Node* table, const char* name) {
    auto value = param(table, name);
    return value ? value->text() : "";
}
// Bools as 0 / 1; def when missing or of another kind.
float pnum(const bc::Node* table, const char* name, float def) {
    auto value = param(table, name);
    if (!value)
        return def;
    return value->kind() == bc::BOOL                                  ? (value->val ? 1.f : 0.f)
           : (value->kind() == bc::FLOAT || value->kind() == bc::INT) ? value->as_float()
                                                                      : def;
}

// The textures a material file names: the text of every parameter called t_* or *texture* (t_albedo, t_normal,
// texture_vertex_blended_diffuse, normal_waves_texture, ...), each once, in the file's order. A texture its switches
// leave unused is listed too.
std::vector<std::string> material_textures(const bc::Node& root) {
    std::vector<std::string> textures;
    std::vector<const bc::Node*> pending{&root};
    while (!pending.empty()) {
        const bc::Node* node = pending.back();
        pending.pop_back();
        for (auto kid = node->kids.rbegin(); kid != node->kids.rend(); ++kid)
            pending.push_back(&*kid);  // reversed: the stack takes them in the file's order
        const bc::Node* value = node->child("value");
        bool named = node->name.rfind("t_", 0) == 0 || node->name.find("texture") != std::string::npos;
        std::string text = named && value ? value->text() : "";
        if (!text.empty() && std::find(textures.begin(), textures.end(), text) == textures.end())
            textures.push_back(text);
    }
    return textures;
}

// The stages a material file can have, in the order the game's renderer looks for them (the first one found decides
// how a surface is drawn), and the word for each: "decal" only for the decals stage (decals_default), the one a decal
// object can project (an albedo decal draws on meshes only).
static const char* const kStages[] = {"g_stage", "albedo_decals", "decals", "forward_water", "forward"};
static const char* const kStageWords[] = {"opaque", "albedo decal", "decal", "water", "transparent"};

// The first stage node a material file has (null: none) and its index in kStages.
static const bc::Node* first_stage(const bc::Node& root, int& stageIndex) {
    for (stageIndex = 0; stageIndex < (int)(sizeof kStages / sizeof kStages[0]); stageIndex++)
        if (const bc::Node* stageNode = root.get(std::string("material.") + kStages[stageIndex]))
            return stageNode;
    return nullptr;
}
// How the game draws a material, as a word: opaque, decal, water, transparent, or "not drawn" (no stage the editor
// draws: distortion and the like).
std::string material_stage_word(const bc::Node& root) {
    int stageIndex = 0;
    return first_stage(root, stageIndex) ? kStageWords[stageIndex] : "not drawn";
}

// The albedo (colour) texture a material draws with: its first stage's t_albedo (0.47: texture_diffuse; terrain and
// layered terrain: its first layer's); empty when it has none.
std::string material_albedo(const bc::Node& root) {
    int stageIndex = 0;
    const bc::Node* stageNode = first_stage(root, stageIndex);
    const bc::Node* effect = stageNode ? stageNode->child("effect") : nullptr;
    for (const char* name : {"t_albedo", "texture_diffuse", "texture_diffuse_0", "layer_0_texture_albedo"})
        if (std::string albedo = pstr(effect, name); !albedo.empty())
            return albedo;
    return "";
}

// A g_stage material's smoothness and metalness, as the game reads them: use_t_smoothness: t_smoothness
// scaled into min_smoothness..max_smoothness (0..1 unless both are given), else the constant smoothness (0.25);
// use_t_metalness: t_metalness, else the constant metalness (0). The g_stage shaders read both textures' green.
static void read_surface(Vfs& vfs, Renderer& renderer, const bc::Node* effect, Material& out) {
    if (pnum(effect, "use_t_smoothness", 0) > 0) {
        bool range = effect->child("min_smoothness") && effect->child("max_smoothness");
        float low = range ? pnum(effect, "min_smoothness", 0) : 0, high = range ? pnum(effect, "max_smoothness", 1) : 1;
        out.smoothness = texture(vfs, renderer, pstr(effect, "t_smoothness"), false);
        out.surface.x = low;
        out.surface.y = high - low;
    } else
        out.surface.x = pnum(effect, "smoothness", 0.25f);
    if (pnum(effect, "use_t_metalness", 0) > 0) {
        out.metalness = texture(vfs, renderer, pstr(effect, "t_metalness"), false);
        out.surface.w = 1;
    } else
        out.surface.z = pnum(effect, "metalness", 0);
}

// A g_stage_terrain material as the game's g_stage_terrain_effect reads it: the mask (texture_mask), four layers
// (texture_diffuse_N tiled constant_tile_N times, texture_normal_N when use_t_normal) and with use_tdetail the base
// albedo (texture_detail_0, tiled constant_detail_tile_0 times). Its shader leaves smoothness and metalness at 0.
static void read_terrain(Vfs& vfs, Renderer& renderer, const bc::Node* effect, Material& out) {
    out.terrain = true;
    out.mask = texture(vfs, renderer, pstr(effect, "texture_mask"), false);
    bool normals = pnum(effect, "use_t_normal", 0) > 0;
    for (int layerIndex = 0; layerIndex < 4; layerIndex++) {
        std::string number = std::to_string(layerIndex);
        out.layer[layerIndex] = texture(vfs, renderer, pstr(effect, ("texture_diffuse_" + number).c_str()), true);
        out.layerTile[layerIndex] = pnum(effect, ("constant_tile_" + number).c_str(), 1);
        if (normals)
            out.layerNormal[layerIndex] =
                texture(vfs, renderer, pstr(effect, ("texture_normal_" + number).c_str()), false);
    }
    if (pnum(effect, "use_tdetail", 0) > 0) {
        out.layer[4] = texture(vfs, renderer, pstr(effect, "texture_detail_0"), true);
        out.layerTile[4] = pnum(effect, "constant_detail_tile_0", 1);
    }
    out.surface = {0, 0, 0, 0};
}

// Cached; read from material_instances/<name>.material.
Material* material(Vfs& vfs, Renderer& renderer, const std::string& name) {
    auto it = renderer.materials.find(name);
    if (it != renderer.materials.end())
        return it->second.get();
    auto newMaterial = std::make_unique<Material>();
    std::vector<uint8_t> bytes;
    if (vfs.read("material_instances/" + name + ".material", bytes)) {
        try {
            bc::Node root = bc::load(bytes);
            // The first stage the material has decides its pass.
            int stageIndex = 0;
            const bc::Node* stageNode = first_stage(root, stageIndex);
            std::string stage = stageNode ? kStages[stageIndex] : "";
            newMaterial->projected = stage == "decals";
            newMaterial->pass = !stageNode                                  ? 3
                                : stage == "g_stage"                        ? 0
                                : stage.find("decals") != std::string::npos ? 1
                                                                            : 2;
            const bc::Node* effect = stageNode ? stageNode->child("effect") : nullptr;
            // 0.69 names first, then the 0.47 ones (texture_diffuse / use_tdiffuse, texture_normal / use_nmap,
            // constant_diffuse)
            if (pnum(effect, "use_t_albedo", 1) > 0)
                newMaterial->albedo = texture(vfs, renderer, pstr(effect, "t_albedo"), true);
            if (!newMaterial->albedo && pnum(effect, "use_tdiffuse", 1) > 0)
                newMaterial->albedo = texture(vfs, renderer, pstr(effect, "texture_diffuse"), true);
            if ((pnum(stageNode, "with_static_vertex_color_meshes", 0) > 0 ||
                 pnum(effect, "use_vertex_blended_diffuse", 0) > 0) &&
                !pstr(effect, "texture_vertex_blended_diffuse").empty()) {
                newMaterial->blend = texture(vfs, renderer, pstr(effect, "texture_vertex_blended_diffuse"), true);
                newMaterial->vblend = newMaterial->blend != nullptr;
            }
            // Layered terrain: a mask and up to five tiled albedo layers.
            if (effect && effect->child("texture_layer_mask")) {
                newMaterial->layered = true;
                newMaterial->mask = texture(vfs, renderer, pstr(effect, "texture_layer_mask"), false);
                auto factor = [&](const std::string& key) {
                    float value = pnum(effect, key.c_str(), 1);
                    return pnum(effect, ("invert_" + key).c_str(), 0) > 0 && value != 0 ? 1 / value : value;
                };
                newMaterial->maskTile = factor("layer_mask_tile_factor");
                for (int layerIndex = 0; layerIndex < 5; layerIndex++) {
                    std::string prefix = "layer_" + std::to_string(layerIndex) + "_";
                    if (pnum(effect, (prefix + "use_albedo_texture").c_str(), 1) > 0)
                        newMaterial->layer[layerIndex] =
                            texture(vfs, renderer, pstr(effect, (prefix + "texture_albedo").c_str()), true);
                    newMaterial->layerTile[layerIndex] = factor(prefix + "tile_factor");
                    if (auto color = param(effect, (prefix + "albedo_color").c_str());
                        color && color->vec() && color->float_count() >= 3)
                        newMaterial->layerColor[layerIndex] = {color->floats()[0], color->floats()[1],
                                                               color->floats()[2], 1};
                }
            }
            const bc::Node* effectId = effect ? effect->child("effect_id") : nullptr;
            if (effectId && effectId->text() == "g_stage_terrain")
                read_terrain(vfs, renderer, effect, *newMaterial);
            if (pnum(effect, "use_t_normal", 0) > 0)
                newMaterial->normal = texture(vfs, renderer, pstr(effect, "t_normal"), false);
            if (!newMaterial->normal && pnum(effect, "use_nmap", 0) > 0)
                newMaterial->normal = texture(vfs, renderer, pstr(effect, "texture_normal"), false);
            if (pnum(effect, "use_alpha_test", 0) > 0)
                newMaterial->alphaRef = pnum(effect, "alpha_ref", 0.5f);
            if (stage == "g_stage" && !newMaterial->terrain)
                read_surface(vfs, renderer, effect, *newMaterial);
            if (pnum(effect, "use_t_translucency", 0) > 0)
                newMaterial->trans = texture(vfs, renderer, pstr(effect, "t_translucency"), false);
            newMaterial->twoSided = pnum(stageNode, "two_sided", 0) > 0 || pnum(effect, "two_sided", 0) > 0;
            newMaterial->castShadow = pnum(stageNode, "is_cast_shadow", 1) > 0;
            for (const char* colorKey : {"albedo_color", "constant_diffuse"})
                if (auto color = param(effect, colorKey); color && color->vec() && color->float_count() >= 3) {
                    newMaterial->color = {color->floats()[0], color->floats()[1], color->floats()[2], 1};
                    break;
                }
            if (stage == "forward_water") {
                newMaterial->color = {0.03f, 0.06f, 0.07f, 0.8f};
                newMaterial->normal = nullptr;
                newMaterial->water = true;
            } else if (stage == "forward")
                newMaterial->color.w = newMaterial->albedo
                                           ? 1.f
                                           : 0.3f;  // shortcut: glass as 30% grey, emissive/anomaly look not reproduced
            if (newMaterial->pass == 1) {
                newMaterial->alphaRef = -1;
                newMaterial->multiply = pnum(effect, "blend_mode", 0) == 3;
                newMaterial->decalAlpha = pnum(effect, "albedo_alpha", 1);
                newMaterial->decalClip = pnum(effect, "alpha_clip_reference", 0);
                newMaterial->decalOpaque = pnum(effect, "consider_albedo_opaque", 0) > 0;
                if (auto scale = param(effect, "normal_multiplier"); scale && scale->vec() && scale->float_count() >= 3)
                    newMaterial->decalNormalScale = {scale->floats()[0], scale->floats()[1], scale->floats()[2]};
            }
        } catch (...) {
        }
    }
    return (renderer.materials[name] = std::move(newMaterial)).get();
}
