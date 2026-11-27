#pragma once
#include "core/common.h"

namespace test {
inline bc::Node field(const std::string& name, uint8_t type) {
    bc::Node made;
    made.name = name;
    made.type = type;
    return made;
}
inline bc::Node vector_field(const std::string& name, std::initializer_list<float> values) {
    bc::Node made = field(name, values.size() == 3 ? bc::F3 : bc::F4);
    made.data.resize(4 * values.size());
    std::copy(values.begin(), values.end(), made.floats());
    return made;
}
inline bc::Node text_field(const std::string& name, const std::string& text) {
    bc::Node made = field(name, bc::STRING);
    made.set_text(text);
    return made;
}
inline bc::Node int_field(const std::string& name, int value) {
    bc::Node made = field(name, bc::INT);
    made.val = (uint32_t)value;
    return made;
}
inline bc::Node array(const std::string& name, std::vector<bc::Node> items) {
    bc::Node made = field(name, bc::ARRAY);
    made.kids = std::move(items);
    return made;
}
inline bc::Node table(const std::string& name, std::vector<bc::Node> kids) {
    bc::Node made = field(name, bc::TABLE);
    made.kids = std::move(kids);
    return made;
}
}  // namespace test
