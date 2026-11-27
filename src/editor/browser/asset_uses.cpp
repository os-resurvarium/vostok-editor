// Linear passes over the index's lists (about 10 000 models: well under a millisecond).
#include "browser/asset_uses.h"
#include "project/project.h"
#include "tools/picking.h"

static bool names_it(const std::vector<std::string>& names, const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

std::vector<std::string> materials_naming(const AssetIndex& index, const std::string& texture) {
    std::vector<std::string> materials;
    for (const Asset& material : index.assets[A_MATERIAL])
        if (material.metaKnown && names_it(material.textures, texture))
            materials.push_back(material.name);
    return materials;
}
// Most detailed LOD only; kind is A_MATERIAL or A_TEXTURE.
std::vector<std::string> models_using(const AssetIndex& index, AssetKind kind, const std::string& name) {
    std::vector<std::string> models;
    for (const Asset& model : index.assets[A_MODEL])
        if (model.metaKnown && names_it(kind == A_MATERIAL ? model.materials : model.textures, name))
            models.push_back(model.name);
    return models;
}
// models must be sorted.
MapUses map_meshes_using(const Project& project, const std::vector<std::string>& models) {
    MapUses uses;
    for (const Inst& inst : project.inst)
        if (inst.list == L_VISUAL && std::binary_search(models.begin(), models.end(), inst.label)) {
            uses.objects.push_back({inst.list, inst.index});
            uses.terrain += is_ground_model(inst.label);
        }
    return uses;
}
