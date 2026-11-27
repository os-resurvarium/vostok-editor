#pragma once
#include "core/common.h"
#include "render/models.h"

struct Sel;

// kind: "collision" or "walker_collision".
struct CollisionCopy {
    std::string kind;
    bc::Node node;
};
struct ReplaceCount {
    int replaced = 0, skipped = 0;
};

void drop_to_ground(Editor& editor, Renderer& renderer);
std::vector<int> paired_collision(Editor& editor, int visual);
std::vector<int> paired_collision(const Project& project, int visual);
std::map<int, std::vector<int>> paired_collisions(const Project& project, const std::vector<int>& visuals);
std::vector<CollisionCopy> collision_copies(const Project& project, const std::string& name, CollisionKinds kinds,
                                            const float position[3], const float rotation[3], const float scale[3]);
int add_collision_copies(Project& project, const std::string& name, CollisionKinds kinds, const float position[3],
                         const float rotation[3], const float scale[3]);
ReplaceCount replace_in_project(Project& project, const std::vector<Sel>& objects, const std::string& name,
                                CollisionKinds kinds, bool withCollision);
ReplaceCount replace_models(Editor& editor, Renderer& renderer, const std::vector<Sel>& objects,
                            const std::string& name);
std::string object_model(const bc::Node* object);
int place_model(Editor& editor, Renderer& renderer, const std::string& name, const float position[3],
                bool with_collision, const float* rot = nullptr, const float* scl = nullptr, bool undo = true,
                bool rebuildNow = true);
void set_transform(Project& project, Vfs& vfs, Renderer& renderer, const Sel& selection, const float position[3],
                   const float rotation[3], const float scale[3], const std::vector<int>& pairs);
std::string base_model(const std::string& collision_name);
void fresh_guid(bc::Node& object);
