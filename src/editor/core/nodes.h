#pragma once
#include "core/common.h"

void euler_of(FXMMATRIX rotation, float angles[3]);
void euler_upright(FXMMATRIX rotation, float angles[3]);
float getf(const bc::Node* object, const char* key, float def);
std::string gets(const bc::Node* object, const char* key);
bc::Node new_text_field(const char* name, const std::string& text);
bc::Node new_vector_field(const char* name, float x, float y, float z);
bc::Node new_bool_field(const char* name, bool value);
bc::Node new_int_field(const char* name, uint32_t value);

// A new object's placeholder guid_path (fresh_guid gives it a real one).
static const char* const kNewGuidPath = "<vostok_editor>-<0>-<00000000-0000-0000-0000-000000000000>";
bool getv(const bc::Node* object, const char* key, float* out, int count = 3);
XMMATRIX rotation_of(const float angles[3]);
void setv(bc::Node* object, const char* key, const float* values, int count = 3);
void gamma3(float* colour);
XMMATRIX world_of(const bc::Node* object);
