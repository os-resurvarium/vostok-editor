#pragma once
#include "core/common.h"

struct Img;
struct ImpOptions;
struct ImpScene;

bool overlay_write(const Settings& settings, const std::string& path, const std::vector<uint8_t>& bytes);
void bc1_block(const uint8_t px[16][4], uint8_t* out);
void bc3_alpha(const uint8_t px[16][4], uint8_t* out);
std::vector<uint8_t> dds_encode(Img image, bool dxt5);
void img_fill_transparent(Img& image);
bool img_load(const ImpScene& scene, const std::string& src, Img& image, int maxSize);
void img_resize(Img& image, int width, int height);
std::string imp_safe(std::string text);
void imp_texture(const Settings& settings, const Vfs& vfs, const std::string& name, const Img& source, int kind);
std::string imp_write(Editor& editor, Renderer& renderer, ImpScene& scene, const std::string& name,
                      const ImpOptions& opt, bool& ok);
float pack_dir(const float* dir);
void set_vec3(bc::Node* table, const char* key, const float* values);
