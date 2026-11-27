// Every field keeps its exact type and value, so a prefab saved and read again gives the same config bytes.
#include "project/prefab_format.h"
#include "project/project.h"

// In ListKind order; stable whatever the UI calls the lists.
static const char* const kListWords[L_COUNT] = {"visual", "collision", "client", "respawn", "zone"};
// The type words, by the type's high nibble (bc::BOOL >> 4 = 0 ... bc::F4 >> 4 = 8).
static const char* const kTypeWords[] = {"bool", "int", "float", "table", "array", "string", "f2", "f3", "f4"};
static const int kTypeCount = 9;
// The count field of a number or flag in the game's files; @count is written only when a field differs.
static const uint16_t kScalarCount = 4;

const char* list_word(int list) {
    return list >= 0 && list < L_COUNT ? kListWords[list] : "?";
}

static bool bare_word(const std::string& text) {
    if (text.empty() || text == "end" || text == "object" || text == "-")
        return false;
    return std::all_of(text.begin(), text.end(),
                       [](char letter) { return isalnum((unsigned char)letter) || letter == '_'; });
}
static std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (unsigned char letter : text) {
        if (letter == '"' || letter == '\\') {
            out += '\\';
            out += (char)letter;
        } else if (letter == '\n')
            out += "\\n";
        else if (letter == '\t')
            out += "\\t";
        else if (letter < 0x20) {
            char code[8];
            snprintf(code, sizeof code, "\\x%02x", letter);
            out += code;
        } else
            out += (char)letter;
    }
    return out + "\"";
}
// "-" stands for no name (an array item).
static std::string name_token(const std::string& name) {
    return name.empty() ? "-" : bare_word(name) ? name : quoted(name);
}
// A float with 9 significant digits: read back, it gives the same bits.
static std::string float_text(float number) {
    char text[32];
    snprintf(text, sizeof text, "%.9g", number);
    return text;
}
static std::string value_text(const bc::Node& node) {
    switch (node.kind()) {
        case bc::BOOL:
            return node.val <= 1 ? (node.val ? " true" : " false") : " " + std::to_string(node.val);
        case bc::INT:
            return " " + std::to_string(node.as_int());
        case bc::FLOAT:
            return " " + float_text(node.as_float());
        case bc::STRING:
            return " " + quoted(node.text());
        default:
            break;
    }
    std::string text;
    for (int index = 0; node.vec() && index < node.float_count(); index++)
        text += " " + float_text(node.floats()[index]);
    return text;
}
// Only what differs from the usual, so the field comes back byte for byte.
static std::string attribute_text(const bc::Node& node) {
    std::string text;
    char part[32];
    if (node.type & 0x0F) {
        snprintf(part, sizeof part, " @type=0x%02x", node.type);
        text += part;
    }
    if (node.extra)
        text += " @extra=" + std::to_string(node.extra);
    if (!node.container() && !node.refdata() && node.count != kScalarCount)
        text += " @count=" + std::to_string(node.count);
    if (node.name.empty() && node.hash) {
        snprintf(part, sizeof part, " @hash=0x%08x", node.hash);
        text += part;
    }
    return text;
}
static void write_node(std::string& out, const bc::Node& node, int depth) {
    int typeIndex = node.kind() >> 4;
    out.append((size_t)depth * 2, ' ');
    out += name_token(node.name) + " " + (typeIndex < kTypeCount ? kTypeWords[typeIndex] : "unknown") +
           value_text(node) + attribute_text(node) + "\n";
    if (!node.container())
        return;
    for (const bc::Node& kid : node.kids)
        write_node(out, kid, depth + 1);
    out.append((size_t)depth * 2, ' ');
    out += "end\n";
}

std::string prefab_text(const Prefab& prefab) {
    std::string out = "vprefab " + std::to_string(kPrefabFormat) + "\n";
    out += "revision " + std::to_string(prefab.revision) + "\n";
    out += "author " + quoted(prefab.author) + "\n";
    out += "description " + quoted(prefab.description) + "\n";
    out += "tags";
    for (const std::string& tag : prefab.tags)
        out += " " + quoted(tag);
    out += "\n";
    for (const PrefabObject& object : prefab.objects) {
        out += "object " + name_token(object.key) + " " + list_word(object.list);
        out += std::string(object.collision.collision ? " collision" : "") +
               (object.collision.walker ? " walker_collision" : "") + "\n";
        for (const bc::Node& field : object.node.kids)
            write_node(out, field, 1);
        out += "end\n";
    }
    return out;
}

struct Token {
    std::string text;
    bool quoted = false;
    // A quoted text is never a word of the format.
    bool is(const char* word) const {
        return !quoted && text == word;
    }
};

static bool read_quoted(const std::string& line, size_t& at, std::string& text) {
    for (at++; at < line.size(); at++) {
        char letter = line[at];
        if (letter == '"') {
            at++;
            return true;
        }
        if (letter != '\\') {
            text += letter;
            continue;
        }
        char escaped = ++at < line.size() ? line[at] : 0;
        if (escaped == 'n')
            text += '\n';
        else if (escaped == 't')
            text += '\t';
        else if (escaped == '"' || escaped == '\\')
            text += escaped;
        else if (escaped == 'x' && at + 2 < line.size() && isxdigit((unsigned char)line[at + 1]) &&
                 isxdigit((unsigned char)line[at + 2])) {
            text += (char)std::stoi(line.substr(at + 1, 2), nullptr, 16);
            at += 2;
        } else
            return false;
    }
    return false;
}
static bool split_line(const std::string& line, std::vector<Token>& tokens) {
    tokens.clear();
    for (size_t at = 0; at < line.size();) {
        if (line[at] == ' ' || line[at] == '\t') {
            at++;
            continue;
        }
        Token token;
        if (line[at] == '"') {
            token.quoted = true;
            if (!read_quoted(line, at, token.text))
                return false;
        } else
            while (at < line.size() && line[at] != ' ' && line[at] != '\t')
                token.text += line[at++];
        tokens.push_back(std::move(token));
    }
    return true;
}
static bool read_integer(const Token& token, long long low, long long high, long long& value) {
    char* end = nullptr;
    value = strtoll(token.text.c_str(), &end, 0);
    return !token.quoted && !token.text.empty() && *end == 0 && value >= low && value <= high;
}
static bool read_float(const Token& token, float& value) {
    char* end = nullptr;
    value = strtof(token.text.c_str(), &end);
    return !token.quoted && !token.text.empty() && *end == 0;
}

static bool read_value(const std::vector<Token>& values, bc::Node& node) {
    long long number = 0;
    size_t valueCount = node.vec() ? (size_t)(node.kind() >> 4) - 4 : 1;  // f2 = 0x60 -> 2 ... f4 = 0x80 -> 4
    if (node.container())
        return values.empty();
    if (values.size() != valueCount)
        return false;
    switch (node.kind()) {
        case bc::BOOL:
            if (values[0].is("true") || values[0].is("false")) {
                node.val = values[0].is("true") ? 1 : 0;
                return true;
            }
            if (!read_integer(values[0], 0, UINT32_MAX, number))
                return false;
            node.val = (uint32_t)number;
            return true;
        case bc::INT:
            if (!read_integer(values[0], INT32_MIN, UINT32_MAX, number))
                return false;
            node.val = (uint32_t)number;
            return true;
        case bc::FLOAT: {
            float value = 0;
            if (!read_float(values[0], value))
                return false;
            node.set_float(value);
            return true;
        }
        case bc::STRING:
            node.set_text(values[0].text);
            return values[0].quoted;
        default:
            node.data.resize(4 * valueCount);
            node.count = (uint16_t)node.data.size();
            for (size_t index = 0; index < valueCount; index++)
                if (!read_float(values[index], node.floats()[index]))
                    return false;
            return true;
    }
}
static bool read_attribute(const Token& token, bc::Node& node) {
    size_t equals = token.text.find('=');
    if (token.quoted || equals == std::string::npos)
        return false;
    std::string key = token.text.substr(0, equals);
    Token value{token.text.substr(equals + 1)};
    long long number = 0;
    if (key == "@type" && read_integer(value, 0, 0xFF, number) && (number & 0xF0) == node.kind())
        node.type = (uint8_t)number;
    else if (key == "@extra" && read_integer(value, 0, 0xFF, number))
        node.extra = (uint8_t)number;
    else if (key == "@count" && read_integer(value, 0, 0xFFFF, number))
        node.count = (uint16_t)number;
    else if (key == "@hash" && read_integer(value, 0, UINT32_MAX, number))
        node.hash = (uint32_t)number;
    else
        return false;
    return true;
}
static bool read_field(const std::vector<Token>& tokens, bc::Node& node, std::string& error) {
    if (tokens.size() < 2) {
        error = "a field needs a name and a type";
        return false;
    }
    node.name = tokens[0].is("-") ? "" : tokens[0].text;
    node.hash = node.name.empty() ? 0 : bc::name_hash(node.name);
    const char* const* type = std::find(kTypeWords, kTypeWords + kTypeCount, tokens[1].text);
    if (tokens[1].quoted || type == kTypeWords + kTypeCount) {
        error = "unknown type \"" + tokens[1].text + "\"";
        return false;
    }
    node.type = (uint8_t)((type - kTypeWords) << 4);
    node.count = node.container() || node.refdata() ? 0 : kScalarCount;
    auto attributes = std::find_if(tokens.begin() + 2, tokens.end(),
                                   [](const Token& token) { return !token.quoted && token.text.rfind('@', 0) == 0; });
    if (!read_value({tokens.begin() + 2, attributes}, node)) {
        error = "the value of \"" + node.name + "\" does not fit its type " + tokens[1].text;
        return false;
    }
    for (auto attribute = attributes; attribute != tokens.end(); ++attribute)
        if (!read_attribute(*attribute, node)) {
            error = "unknown attribute \"" + attribute->text + "\"";
            return false;
        }
    return true;
}

// open: the tables and arrays open, innermost last.
struct PrefabReader {
    Prefab& prefab;
    std::vector<bc::Node*> open;
    std::set<std::string> keys;
    std::string error;
};

static bool read_object_line(PrefabReader& reader, const std::vector<Token>& tokens) {
    const char* const* list =
        tokens.size() >= 3 ? std::find(kListWords, kListWords + L_COUNT, tokens[2].text) : kListWords + L_COUNT;
    if (list == kListWords + L_COUNT || tokens[2].quoted) {
        reader.error = "an object needs a key and a list (visual, collision, client, respawn, zone)";
        return false;
    }
    if (!reader.keys.insert(tokens[1].text).second) {
        reader.error = "the key \"" + tokens[1].text + "\" is used twice";
        return false;
    }
    PrefabObject object;
    object.key = tokens[1].text;
    object.list = (int)(list - kListWords);
    object.node.type = bc::TABLE;
    for (size_t at = 3; at < tokens.size(); at++) {
        bool walker = tokens[at].is("walker_collision");
        if (!walker && !tokens[at].is("collision")) {
            reader.error = "unknown collision kind \"" + tokens[at].text + "\"";
            return false;
        }
        (walker ? object.collision.walker : object.collision.collision) = true;
    }
    reader.prefab.objects.push_back(std::move(object));
    reader.open = {&reader.prefab.objects.back().node};
    return true;
}
static bool read_header_line(PrefabReader& reader, const std::vector<Token>& tokens) {
    Prefab& prefab = reader.prefab;
    long long number = 0;
    bool oneText = tokens.size() == 2 && tokens[1].quoted;
    if (tokens[0].is("revision") && tokens.size() == 2 && read_integer(tokens[1], 1, INT32_MAX, number))
        prefab.revision = (int)number;
    else if (tokens[0].is("author") && oneText)
        prefab.author = tokens[1].text;
    else if (tokens[0].is("description") && oneText)
        prefab.description = tokens[1].text;
    else if (tokens[0].is("tags") &&
             std::all_of(tokens.begin() + 1, tokens.end(), [](const Token& token) { return token.quoted; })) {
        prefab.tags.clear();
        for (size_t at = 1; at < tokens.size(); at++)
            prefab.tags.push_back(tokens[at].text);
    } else {
        reader.error = "unknown or malformed line \"" + tokens[0].text + "\"";
        return false;
    }
    return true;
}
static bool read_object_field(PrefabReader& reader, const std::vector<Token>& tokens) {
    if (tokens[0].is("end")) {
        reader.open.back()->count = (uint16_t)reader.open.back()->kids.size();  // as a loaded config has it
        reader.open.pop_back();
        return true;
    }
    bc::Node field;
    if (!read_field(tokens, field, reader.error))
        return false;
    reader.open.back()->kids.push_back(std::move(field));
    if (reader.open.back()->kids.back().container())
        reader.open.push_back(&reader.open.back()->kids.back());
    return true;
}
static bool read_format_line(const std::vector<Token>& tokens, std::string& error) {
    long long format = 0;
    if (tokens.size() != 2 || !tokens[0].is("vprefab") || !read_integer(tokens[1], 1, INT32_MAX, format)) {
        error = "not a .vprefab file (it begins with \"vprefab <format>\")";
        return false;
    }
    if (format > kPrefabFormat) {
        error = "format " + std::to_string(format) + " is newer than this editor's (" + std::to_string(kPrefabFormat) +
                "): update the editor";
        return false;
    }
    return true;
}

bool parse_prefab(const std::string& text, Prefab& prefab, std::string& error) {
    prefab = Prefab{};
    PrefabReader reader{prefab};
    std::istringstream lines(text);
    std::vector<Token> tokens;
    bool formatRead = false;
    int lineNumber = 0;
    for (std::string line; std::getline(lines, line);) {
        lineNumber++;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        bool ok = split_line(line, tokens);
        if (ok && (tokens.empty() || (!tokens[0].quoted && tokens[0].text.rfind('#', 0) == 0)))
            continue;
        if (!ok)
            reader.error = "a quoted text is not closed or has a bad escape";
        else if (!formatRead) {
            ok = read_format_line(tokens, reader.error);
            formatRead = ok;
        } else if (!reader.open.empty())
            ok = read_object_field(reader, tokens);
        else if (tokens[0].is("object"))
            ok = read_object_line(reader, tokens);
        else
            ok = read_header_line(reader, tokens);
        if (!ok || !reader.error.empty()) {
            error = "line " + std::to_string(lineNumber) + ": " + reader.error;
            return false;
        }
    }
    if (!formatRead || !reader.open.empty()) {
        error = formatRead ? "the last object has no \"end\"" : "empty file";
        return false;
    }
    return true;
}
