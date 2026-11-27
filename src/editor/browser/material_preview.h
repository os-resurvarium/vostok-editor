// A sphere, cube or plane drawn with a material through the renderer's own material path, as a one-surface model
// in a ModelPreview (so it draws, lights and orbits like the Models tab's preview).
#pragma once
#include "browser/model_preview.h"

enum MaterialShape {
    MS_SPHERE,
    MS_CUBE,
    MS_PLANE,
    MS_SHAPE_COUNT
};

MeshData shape_mesh(MaterialShape shape);
const char* shape_word(MaterialShape shape);
void frame_shape(Orbit& orbit, const Model& model, MaterialShape shape);
void material_preview_show(Vfs& vfs, Renderer& renderer, ModelPreview& preview, const std::string& material,
                           MaterialShape shape);
