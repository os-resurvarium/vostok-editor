#pragma once
#include "core/common.h"
#include "game/imported_model.h"

struct ImpOptions;
struct ImpScene;
struct SceneDoc;

// number holds 1 / 0 for a BOOL; members keep the file's order.
struct JVal {
    enum {
        NUL,
        NUM,
        STR,
        ARR,
        OBJ,
        BOOL
    } type = NUL;
    double number = 0;
    std::string text;
    std::vector<JVal> items;
    std::vector<std::pair<std::string, JVal>> members;
    const JVal& operator[](const char* key) const {
        static JVal none;
        for (auto& entry : members)
            if (entry.first == key)
                return entry.second;
        return none;
    }
    const JVal& operator[](size_t index) const {
        static JVal none;
        return index < items.size() ? items[index] : none;
    }
    const JVal& operator[](int index) const {
        return (*this)[(size_t)(index < 0 ? items.size() : index)];
    }
    bool has(const char* key) const {
        for (auto& entry : members)
            if (entry.first == key)
                return true;
        return false;
    }
    int as_int(int def = -1) const {
        return type == NUM ? (int)number : def;
    }
    double as_double(double def = 0) const {
        return type == NUM ? number : def;
    }
};

bool file_bytes(const fs::path& path, std::vector<uint8_t>& bytes);
std::string imp_run(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& name,
                    const ImpOptions& opt, bool& ok);
bool json_parse(const char*& cursor, const char* end, JVal& value, int depth = 0);
void fbx_read(const fs::path& file, ImpScene& sc, SceneDoc* scene);
void gltf_read(const fs::path& file, ImpScene& sc, SceneDoc* scene);
void imp_fbx(const fs::path& file, ImpScene& sc);
void imp_gltf(const fs::path& file, ImpScene& sc);
void imp_obj(const fs::path& file, ImpScene& scene);
void imp_to_engine(ImpScene& scene);
