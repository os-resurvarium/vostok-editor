// Steps the game's particle effects (binary config: LOD 0 > emitters > actions) as the 0.69 client does.
// shortcut: these are not played: lights, random direction, distance fade, initial colour, orbits, screen
// alignment, target colour, billboards aligned to their path or an axis (drawn facing the
// camera), random sub-images; emitters loop forever (EmitterLoops, IsEternal, LifetimeCycle and WorldSpace are not
// read); animated domains (a character's bones) start particles on a stand-in standing figure, not a real skeleton;
// upgrade when an effect needs them (Fx::unplayed names them per effect).
#include "game/particles.h"
#include "core/nodes.h"
#include "render/materials.h"

// The smallest key distance and the smallest number the game's curve and turbulence code treat as not zero.
static const float kKeyEpsilon = 1e-5f;
static const float kTinyEpsilon = 1e-7f;

// The key whose random numbers a time uses (the seed is advanced this many times): 0 before the first key, the
// last key after it, else the key ending the segment the time lies in.
int FxCurve::segment(float time) const {
    int count = (int)keys.size();
    if (count == 0 || keys[0].time >= time)
        return 0;
    if (time >= keys[count - 1].time)
        return count - 1;
    for (int key = 1; key < count; key++)
        if (keys[key - 1].time <= time && time <= keys[key].time)
            return key;
    return 0;
}

// weightFirst / weightSecond pick each end key's value in its range (0: low, 1: high). Hermite between keys unless
// both are straight keys, as the game evaluates its curves.
float FxCurve::at(float time, float weightFirst, float weightSecond, float fallback) const {
    if (keys.empty())
        return fallback;
    const FxKey& first = keys.front();
    const FxKey& last = keys.back();
    if (keys.size() == 1 || time <= first.time)
        return (1 - weightFirst) * first.low + weightFirst * first.high;
    if (last.time <= time)
        return (1 - weightSecond) * last.low + weightSecond * last.high;
    for (size_t index = 1; index < keys.size(); index++) {
        const FxKey& from = keys[index - 1];
        const FxKey& to = keys[index];
        float width = to.time - from.time;
        if (time < from.time || to.time < time || fabsf(width) <= kKeyEpsilon)
            continue;
        float start = (1 - weightFirst) * from.low + weightFirst * from.high;
        float end = (1 - weightSecond) * to.low + weightSecond * to.high;
        float along = (time - from.time) / width;
        if (!from.smooth && !to.smooth)
            return (1 - along) * start + along * end;
        // The game uses the slopes as they are (per unit of time, not scaled by the segment's width).
        float squared = along * along;
        float cubed = squared * along;
        return (cubed - 2 * squared + along) * from.slopeRight + (2 * cubed - 3 * squared + 1) * start +
               (3 * squared - 2 * cubed) * end + (cubed - squared) * to.slopeLeft;
    }
    return fallback;
}

// seed: the particle's, its random numbers per key; random: the run's generator (the game uses one global generator
// for Random input).
float FxValue::get(float time, uint32_t seed, FxRandom& random, float fallback) const {
    if (input == FX_RANDOM) {
        float pick = random.next();
        float earliest = std::min(upper.timeMin, lower.timeMin);
        float latest = std::max(upper.timeMax, lower.timeMax);
        float at = latest * pick + earliest * (1 - pick);
        float blend = random.next();
        return upper.at(at, 0, 0, fallback) * (1 - blend) + blend * lower.at(at, 0, 0, fallback);
    }
    FxRandom keyRandom{seed};
    for (int step = upper.segment(time); step > 0; step--)
        keyRandom.advance();
    float weightFirst = (float)(keyRandom.advance() >> 12) * (1.f / 1048576);
    float weightSecond = (float)(keyRandom.advance() >> 12) * (1.f / 1048576);
    return upper.at(time, weightFirst, weightSecond, fallback);
}

// Keys: position (x, y), left_tangent and right_tangent (points), delta (the range around y), key_type (3:
// straight).
FxCurve fx_read_curve(const bc::Node* curveNode) {
    FxCurve curve;
    if (!curveNode)
        return curve;
    for (const bc::Node& keyNode : curveNode->kids) {
        float position[2] = {0, 0};
        if (!getv(&keyNode, "position", position, 2))
            continue;
        float left[2] = {position[0], position[1]}, right[2] = {position[0], position[1]};
        getv(&keyNode, "left_tangent", left, 2);
        getv(&keyNode, "right_tangent", right, 2);
        float delta = getf(&keyNode, "delta", 0);
        FxKey key;
        key.time = position[0];
        key.high = position[1] + delta;
        key.low = position[1] - delta;
        key.slopeLeft = (position[1] - left[1]) / std::max(position[0] - left[0], kKeyEpsilon);
        key.slopeRight = (right[1] - position[1]) / std::max(right[0] - position[0], kKeyEpsilon);
        key.smooth = getf(&keyNode, "key_type", 1) != 3;
        curve.keys.push_back(key);
    }
    std::sort(curve.keys.begin(), curve.keys.end(),
              [](const FxKey& left, const FxKey& right) { return left.time < right.time; });
    if (!curve.keys.empty()) {
        curve.timeMin = curve.keys.front().time;
        curve.timeMax = curve.keys.back().time;
    }
    return curve;
}

// {Input: Age | Random, <source>: {data: {curve0, curve1}}}; the game does not read is_range.
FxValue fx_read_value(const bc::Node* property, const char* source) {
    FxValue value;
    const bc::Node* data = property ? property->get(std::string(source) + ".data") : nullptr;
    if (!data)
        return value;
    value.upper = fx_read_curve(data->child("curve0"));
    value.lower = data->child("curve1") ? fx_read_curve(data->child("curve1")) : value.upper;
    value.input = gets(property, "Input") == "Random" ? FX_RANDOM : FX_AGE;
    value.set = !value.upper.keys.empty();
    return value;
}

// DomainType names the shape.
static FxDomain read_domain(const bc::Node* props) {
    FxDomain domain;
    if (!props)
        return domain;
    float values[3];
    if (getv(props, "Translate", values))
        domain.offset = {values[0], values[1], values[2]};
    if (getv(props, "Scale", values))
        domain.scale = {values[0], values[1], values[2]};
    const bc::Node* domainType = props->child("DomainType");
    std::string selected = gets(domainType, "selected_value");
    const bc::Node* shape = domainType ? domainType->child(selected) : nullptr;
    if (selected == "Sphere" || selected == "Blob" || selected == "Disc") {
        domain.shape = selected == "Sphere" ? FX_SPHERE : selected == "Blob" ? FX_BLOB : FX_DISC;
        domain.inner = getf(shape, "RadiusInner", 0);
        domain.outer = getf(shape, "RadiusOuter", 1);
    } else if (selected == "Box" || selected == "Rectangle") {
        domain.shape = FX_BOX;
        domain.width = getf(shape, "Width", 1);
        domain.height = selected == "Box" ? getf(shape, "Height", 1) : 0;
        domain.depth = getf(shape, selected == "Box" ? "Depth" : "Height", 1);
    } else if (selected == "Cylinder" || selected == "Cone") {
        domain.shape = FX_CYLINDER;
        domain.inner = getf(shape, "RadiusInner", 0);
        domain.outer = getf(shape, selected == "Cone" ? "Radius" : "RadiusOuter", 1);
        domain.height = getf(shape, "Height", 1);
    } else if (selected == "Line") {
        domain.shape = FX_LINE;
        domain.height = getf(shape, "Length", 1);
    }
    return domain;
}

// The bones an animated domain can name (its config keys) on the stand-in figure: a person 1.8 m tall standing at
// the origin, facing -z (the game uses the character's own animated skeleton).
struct StandInBone {
    const char* name;
    XMFLOAT3 at;
};
static const StandInBone kBones[] = {
    {"Head", {0, 1.68f, 0}},           {"Face", {0, 1.64f, -0.1f}},      {"Neck", {0, 1.52f, 0}},
    {"FrontChest", {0, 1.3f, -0.12f}}, {"BackChest", {0, 1.3f, 0.12f}},  {"FrontSpin", {0, 1.05f, -0.1f}},
    {"BackSpin", {0, 1.05f, 0.1f}},    {"LeftArm", {-0.22f, 1.35f, 0}},  {"LeftForeArm", {-0.26f, 1.08f, 0}},
    {"LeftHand", {-0.28f, 0.84f, 0}},  {"RightArm", {0.22f, 1.35f, 0}},  {"RightForeArm", {0.26f, 1.08f, 0}},
    {"RightHand", {0.28f, 0.84f, 0}},  {"LeftUpLeg", {-0.1f, 0.85f, 0}}, {"LeftLeg", {-0.12f, 0.47f, 0}},
    {"LeftFoot", {-0.12f, 0.06f, 0}},  {"RightUpLeg", {0.1f, 0.85f, 0}}, {"RightLeg", {0.12f, 0.47f, 0}},
    {"RightFoot", {0.12f, 0.06f, 0}},
};
static const int kBoneCount = (int)(sizeof kBones / sizeof kBones[0]);

static FxDomain read_bones(const bc::Node* props) {
    FxDomain domain;
    domain.shape = FX_BONES;
    for (int bone = 0; bone < kBoneCount; bone++)
        if (getf(props, kBones[bone].name, 0) > 0)
            domain.bones |= 1u << bone;
    return domain;
}

static void read_colours(const bc::Node* props, FxEmitter& emitter) {
    emitter.colourScale = getf(props, "ColorScale", 1);
    for (int row = 0; row < 2; row++) {
        const bc::Node* rowNode = props->get("ColorLifeMatrix.source.data.row" + std::to_string(row));
        if (!rowNode)
            continue;
        for (const bc::Node& key : rowNode->kids) {
            float colour[4] = {1, 1, 1, 1};
            float position[2] = {0, 0};
            getv(&key, "color", colour, 4);
            getv(&key, "position", position, 2);
            emitter.colours[row].push_back({position[0], {colour[0], colour[1], colour[2], colour[3]}});
        }
        std::sort(emitter.colours[row].begin(), emitter.colours[row].end(),
                  [](const FxColourKey& left, const FxColourKey& right) { return left.time < right.time; });
    }
}

static FxTurbulence read_turbulence(const bc::Node* props) {
    FxTurbulence turbulence;
    turbulence.magnitude = getf(props, "Magnitude", 0);
    turbulence.minMagnitude = getf(props, "MinMagnitude", 0);
    turbulence.attenuation = getf(props, "Attenuation", 0);
    turbulence.frequency = getf(props, "Frequency", 0);
    turbulence.octaves = (int)getf(props, "Octaves", 0);
    turbulence.ratio[0] = getf(props, "RatioX", 0);
    turbulence.ratio[1] = getf(props, "RatioY", 0);
    turbulence.ratio[2] = getf(props, "RatioZ", 0);
    turbulence.smooth = gets(props, "Noise") == "Smooth Perlin";
    turbulence.domain = read_domain(props);
    return turbulence;
}

static void read_axes(const bc::Node* property, FxValue axes[3]) {
    for (int axis = 0; axis < 3; axis++)
        axes[axis] = fx_read_value(property, ("source" + std::to_string(axis)).c_str());
}

// A readable name of an action type ("particle_action_random_direction_type" -> "random direction").
static std::string action_name(const std::string& type) {
    std::string name = type;
    if (name.rfind("particle_action_", 0) == 0)
        name = name.substr(16);
    if (name.size() > 5 && name.compare(name.size() - 5, 5, "_type") == 0)
        name.resize(name.size() - 5);
    std::replace(name.begin(), name.end(), '_', ' ');
    return name;
}

static void read_billboard(const bc::Node* props, FxEmitter& emitter, Fx& fx) {
    emitter.billboard = true;
    bool subImages = getf(props, "UseSubUV", 0) > 0;
    if (subImages) {
        emitter.subU = std::max(emitter.subU, (int)getf(props, "SubImgHorizontal", 1));
        emitter.subV = std::max(emitter.subV, (int)getf(props, "SubImgVertical", 1));
        if (gets(props, "Method").rfind("Random", 0) == 0)
            fx.unplayed["random sub-images"]++;
    }
    std::string alignment = gets(props, "ScreenAlignment");
    if (alignment == "ToPath" || alignment == "ToAxis")
        fx.unplayed[alignment == "ToPath" ? "billboard along its path" : "billboard along an axis"]++;
}

// False when the type is not a start action.
static bool read_start_action(const std::string& type, const bc::Node* props, FxEmitter& emitter) {
    if (type == "particle_action_initial_domain_type")
        emitter.domain = read_domain(props);
    else if (type == "particle_action_initial_size_type") {
        emitter.size[0] = fx_read_value(props->child("InitSize"), "source0");
        emitter.size[1] = fx_read_value(props->child("InitSize"), "source1");
        emitter.square = getf(props, "IsSquare", 1) > 0;
    } else if (type == "particle_action_initial_velocity_type")
        read_axes(props->child("InitVelocity"), emitter.velocity);
    else if (type == "particle_action_random_velocity_type") {
        emitter.randomVelocity = true;
        emitter.randomVelocityDomain = read_domain(props);
        emitter.randomVelocityScale = getf(props, "VelocityMultiplier", 1);
    } else if (type == "particle_action_initial_rotation_type")
        emitter.rotation = fx_read_value(props->child("InitRotation"), "source0");
    else if (type == "particle_action_initial_rotation_rate_type")
        emitter.rotationRate = fx_read_value(props->child("InitRotRate"), "source0");
    else
        return false;
    return true;
}

// False when the type is not an over-life action.
static bool read_life_action(const std::string& type, const bc::Node* props, FxEmitter& emitter) {
    if (type == "particle_action_size_over_lifetime_type") {
        emitter.sizeOverLife[0] = fx_read_value(props->child("SizeLife"), "source0");
        emitter.sizeOverLife[1] = fx_read_value(props->child("SizeLife"), "source1");
    } else if (type == "particle_action_color_over_lifetime_type")
        read_colours(props, emitter);
    else if (type == "particle_action_gravity_type")
        emitter.gravity = getf(props, "Force", 9.8f);
    else if (type == "particle_action_acceleration_type")
        read_axes(props->child("Acceleration"), emitter.acceleration);
    else if (type == "particle_action_velocity_over_lifetime_type")
        read_axes(props->child("VelocityLife"), emitter.velocityOverLife);
    else if (type == "particle_action_turbulence_type")
        emitter.turbulence.push_back(read_turbulence(props));
    else if (type == "particle_action_kill_volume_type")
        emitter.killVolumes.push_back({read_domain(props), getf(props, "KillInside", 1) > 0});
    else
        return false;
    return true;
}

static void read_emitter(const bc::Node& node, Fx& fx) {
    const bc::Node* props = node.child("properties");
    if (!props || getf(props, "Enabled", 1) <= 0)
        return;
    FxEmitter emitter;
    emitter.name = gets(props, "Name");
    emitter.material = gets(props, "Material");
    emitter.rate = fx_read_value(props->child("Rate"));
    emitter.life = fx_read_value(props->child("LifeTime"));
    emitter.delay = getf(props, "Delay", 0);
    emitter.duration = getf(props, "Duration", 0);
    emitter.maxParticles = std::clamp((int)getf(props, "MaxParticles", 200), 1, 400);
    if (const bc::Node* burstList = props->child("BurstList"))
        for (const bc::Node& burst : burstList->kids)
            emitter.bursts.push_back({getf(&burst, "Time", 0), getf(&burst, "Count", 1)});
    if (const bc::Node* children = node.child("children"))
        for (const bc::Node& action : children->kids) {
            const bc::Node* actionProps = action.child("properties");
            std::string type = gets(&action, "particle_entity_type");
            if (!actionProps || getf(actionProps, "Enabled", 1) <= 0)
                continue;
            if (type == "particle_action_billboard_type")
                read_billboard(actionProps, emitter, fx);
            else if (type == "particle_action_initial_animated_domain_type") {
                emitter.domain = read_bones(actionProps);
                fx.unplayed["bone domain (on a stand-in figure)"]++;
            } else if (type == "particle_action_trail_type")
                emitter.trail = true;
            else if (!read_start_action(type, actionProps, emitter) && !read_life_action(type, actionProps, emitter))
                fx.unplayed[type == "particle_action_distance_attenuation_type" ? "distance fade"
                                                                                : action_name(type)]++;
        }
    fx.emitters.push_back(std::move(emitter));
}

static void walk(const bc::Node& node, Fx& fx) {
    if (gets(&node, "particle_entity_type") == "particle_entity_emitter_type") {
        read_emitter(node, fx);
        return;
    }
    if (const bc::Node* children = node.child("children"))
        for (const bc::Node& child : children->kids)
            walk(child, fx);
}

// Reads the most detailed LOD.
void fx_read(const bc::Node& root, Fx& fx) {
    fx.found = true;
    if (const bc::Node* lod = root.child("LOD 0"))
        walk(*lod, fx);
}

// From the material's forward-stage effect (0.69 names, then 0.47's). A material without one draws into the
// g-buffer (lit, alpha tested: leaves, debris): its albedo and the albedo's alpha, blended.
// shortcut: lit materials are drawn unlit; upgrade with the preview's lighting.
void fx_read_material(const bc::Node& material, FxEmitter& emitter) {
    const bc::Node* effect = material.get("material.forward.effect");
    const bc::Node* opaque = material.get("material.g_stage.effect");
    if (!effect && opaque && pnum(opaque, "use_t_albedo", 1) > 0) {
        emitter.emissionTexture = pstr(opaque, "t_albedo");
        emitter.maskTexture = emitter.emissionTexture;
        emitter.maskChannel = 3;
        emitter.additive = false;
        return;
    }
    if (!effect)
        return;
    emitter.emissionTexture = pnum(effect, "use_t_emission", 0) > 0 ? pstr(effect, "t_emission") : "";
    emitter.maskTexture = pnum(effect, "use_t_transparency", 0) > 0 ? pstr(effect, "t_transparency") : "";
    if (emitter.emissionTexture.empty() && pnum(effect, "use_temissive", 0) > 0)
        emitter.emissionTexture = pstr(effect, "texture_emissive");
    if (emitter.maskTexture.empty() && pnum(effect, "use_ttransparency", 0) > 0)
        emitter.maskTexture = pstr(effect, "texture_transparency");
    // A lit forward material (dust, smoke lit by the sun) colours by its albedo: drawn unlit, like the g-buffer ones.
    if (emitter.emissionTexture.empty() && pnum(effect, "use_t_albedo", 0) > 0)
        emitter.emissionTexture = pstr(effect, "t_albedo");
    // The opacity is the transparency texture's alpha, or its green with use_t_transparency_g (the forward shader
    // reads .w or .y of t_transparency, never .x); without one a constant.
    emitter.maskChannel = pnum(effect, "use_t_transparency_g", 0) > 0 ? 1 : 3;
    // blend_mode 1 alpha blending, 2 additive (source alpha, one); the particle materials use only these two.
    emitter.additive = pnum(effect, "blend_mode", 2) >= 2;
    float multiplier = pnum(effect, "constant_emissive_multiplier", 1);
    if (multiplier > 0)
        emitter.gain = multiplier;
    emitter.subU = std::max({1, emitter.subU,
                             (int)pnum(effect, "uv_sequence_color_array_width",
                                       pnum(effect, "constant_sequence_array_width_emissive", 1))});
    emitter.subV = std::max({1, emitter.subV,
                             (int)pnum(effect, "uv_sequence_color_array_height",
                                       pnum(effect, "constant_sequence_array_height_emissive", 1))});
}

bool fx_load_file(const Vfs& vfs, const std::string& name, Fx& fx) {
    std::vector<uint8_t> fileBytes;
    if (name.empty() || !vfs.read("particles/" + name + ".particle", fileBytes))
        return false;
    try {
        fx_read(bc::load(fileBytes), fx);
    } catch (...) {
        return false;
    }
    for (FxEmitter& emitter : fx.emitters) {
        if (emitter.material.empty() || !vfs.read("material_instances/" + emitter.material + ".material", fileBytes))
            continue;
        try {
            fx_read_material(bc::load(fileBytes), emitter);
        } catch (...) {
        }
    }
    return true;
}

// The origin when no bone is named.
static XMFLOAT3 bone_point(FxRandom& random, uint32_t bones) {
    int named[32];
    int count = 0;
    for (int bone = 0; bone < kBoneCount; bone++)
        if (bones & (1u << bone))
            named[count++] = bone;
    if (count == 0)
        return {0, 0, 0};
    int pick = std::min((int)(random.next() * count), count - 1);
    return kBones[named[pick]].at;
}
// Not confirmed against the game's own point generation.
static XMFLOAT3 domain_point(FxRandom& random, const FxDomain& domain) {
    XMFLOAT3 point{0, 0, 0};
    float angle = random.next() * XM_2PI;
    if (domain.shape == FX_SPHERE || domain.shape == FX_BLOB) {
        // A random direction and a radius between inner and outer, spread evenly over the volume.
        float height = random.next() * 2 - 1;
        float ringRadius = sqrtf(1 - height * height);
        float radius = domain.inner + (domain.outer - domain.inner) * cbrtf(random.next());
        point = {ringRadius * cosf(angle) * radius, height * radius, ringRadius * sinf(angle) * radius};
    } else if (domain.shape == FX_BOX) {
        float alongX = random.next() - 0.5f;
        float alongY = random.next() - 0.5f;
        float alongZ = random.next() - 0.5f;
        point = {alongX * domain.width, alongY * domain.height, alongZ * domain.depth};
    } else if (domain.shape == FX_DISC || domain.shape == FX_CYLINDER) {
        // A radius spread evenly over the area; a cylinder also a random height.
        float radius = domain.inner + (domain.outer - domain.inner) * sqrtf(random.next());
        float height = domain.shape == FX_CYLINDER ? random.next() * domain.height : 0;
        point = {cosf(angle) * radius, height, sinf(angle) * radius};
    } else if (domain.shape == FX_LINE)
        point = {0, random.next() * domain.height, 0};
    else if (domain.shape == FX_BONES)
        point = bone_point(random, domain.bones);
    return {point.x * domain.scale.x + domain.offset.x, point.y * domain.scale.y + domain.offset.y,
            point.z * domain.scale.z + domain.offset.z};
}

// Not confirmed against the game: the domain's rotation is not applied, its scale divides.
static bool domain_inside(const FxDomain& domain, XMFLOAT3 point) {
    XMFLOAT3 local{(point.x - domain.offset.x) / domain.scale.x, (point.y - domain.offset.y) / domain.scale.y,
                   (point.z - domain.offset.z) / domain.scale.z};
    float flat = sqrtf(local.x * local.x + local.z * local.z);
    float full = sqrtf(local.x * local.x + local.y * local.y + local.z * local.z);
    switch (domain.shape) {
        case FX_SPHERE:
        case FX_BLOB:
            return domain.inner <= full && full <= domain.outer;
        case FX_BOX:
            return fabsf(local.x) <= domain.width / 2 && fabsf(local.y) <= domain.height / 2 &&
                   fabsf(local.z) <= domain.depth / 2;
        case FX_DISC:
            return domain.inner <= flat && flat <= domain.outer;
        case FX_CYLINDER:
            return domain.inner <= flat && flat <= domain.outer && 0 <= local.y && local.y <= domain.height;
        default:
            return false;
    }
}

// Seconds since its delay, back to 0 at the end of each cycle when it has a duration. The lifetime and the rate
// are read by it (not confirmed against the game for the rate; the shipped rate curves span the duration).
static float emitter_seconds(const FxEmitter& emitter, float runTime) {
    float time = std::max(runTime - emitter.delay, 0.f);
    return emitter.duration > 0.001f ? fmodf(time, emitter.duration) : time;
}
// As the game's start values read it: a fraction of the duration when that is over 0.001.
static float emitter_time(const FxEmitter& emitter, float runTime) {
    float seconds = emitter_seconds(emitter, runTime);
    return emitter.duration > 0.001f ? seconds / emitter.duration : seconds;
}
// The 0.001 threshold is the game's.
static float life_fraction(const FxParticle& particle) {
    return particle.life > 0.001f ? particle.age / particle.life : particle.age;
}

// The lifetime by the emitter's seconds, the rest by its time fraction (not confirmed against the game for rotation
// and rotation rate).
static FxParticle spawn(FxRun& run, const FxEmitter& emitter) {
    FxRandom& random = run.random;
    float time = emitter_time(emitter, run.time);
    FxParticle particle;
    particle.seed = random.advance();
    particle.colourBlend = random.next();
    particle.position = domain_point(random, emitter.domain);
    particle.life =
        std::clamp(emitter.life.get(emitter_seconds(emitter, run.time), particle.seed, random, 1), 0.05f, 30.f);
    particle.startWidth = emitter.size[0].set ? emitter.size[0].get(time, particle.seed, random, 0) : 0.3f;
    particle.startHeight = (emitter.square || !emitter.size[1].set)
                               ? particle.startWidth
                               : emitter.size[1].get(time, particle.seed, random, 0);
    float* velocity = &particle.startVelocity.x;
    for (int axis = 0; axis < 3; axis++)
        velocity[axis] = emitter.velocity[axis].get(time, particle.seed, random, 0);
    if (emitter.randomVelocity) {
        XMFLOAT3 extra = domain_point(random, emitter.randomVelocityDomain);
        particle.startVelocity.x += extra.x * emitter.randomVelocityScale;
        particle.startVelocity.y += extra.y * emitter.randomVelocityScale;
        particle.startVelocity.z += extra.z * emitter.randomVelocityScale;
    }
    particle.rotation = emitter.rotation.get(time, particle.seed, random, 0) * XM_2PI;
    particle.rotationRate = emitter.rotationRate.get(time, particle.seed, random, 0) * XM_2PI;
    particle.velocity = particle.startVelocity;
    particle.width = particle.startWidth;
    particle.height = particle.startHeight;
    return particle;
}

// 256 numbers in -1..1 from the game's generator started at 100. The game fills it on a session's first turbulence
// from a generator other particle code shares, so its numbers there depend on what played before.
static constexpr std::array<float, 256> make_noise_table() {
    std::array<float, 256> table{};
    uint32_t state = 100;
    for (size_t index = 0; index < table.size(); index++) {
        state = state * 0x8088405u + 1;
        float top = (float)(state >> 24);
        table[index] = (top + top) * 0.00390625f - 1;
    }
    return table;
}
static constexpr std::array<float, 256> kNoiseTable = make_noise_table();

// Gradients at the two whole numbers around the position, from a hash of the number and the seed, blended straight.
float fx_noise(float position, int seed) {
    int cell = (int)floorf(position);
    // Wrapping integer arithmetic as the game's; a negative hash reads outside the game's table, here it wraps.
    auto gradient = [&](int at) {
        int hash = (int)((uint32_t)at * 0x907u + (uint32_t)seed * 0x751u);
        hash = (hash >> 8) ^ hash;
        int index = ((hash % 256) + 256) % 256;
        return kNoiseTable[index] * 2.12f;
    };
    float fraction = position - (float)cell;
    float first = fraction * gradient(cell);
    float second = (position - (float)(cell + 1)) * gradient(cell + 1);
    return (second - first) * fraction + first;
}

// Smooth Perlin sums the octaves, Perlin divides each by its frequency; every octave multiplies the frequency by
// 2.375 and the position by the new frequency.
float fx_octaves(float position, float frequency, int octaves, int seed, bool smooth) {
    float at = position * frequency;
    float sum = 0;
    for (int octave = 0; octave < octaves; octave++) {
        float value = fx_noise(at, octave + seed);
        if (!smooth)
            value /= frequency;
        frequency *= 2.375f;
        sum += value;
        at *= frequency;
    }
    return sum;
}

// Only in a sphere or box domain with a size, weaker toward its edge, fading over the particle's life.
static void turbulence_push(const FxTurbulence& turbulence, FxParticle& particle, float dt) {
    const FxDomain& domain = turbulence.domain;
    float strength = 1;
    float reach = 0;
    if (domain.shape == FX_SPHERE)
        reach = fabsf(domain.outer) >= kTinyEpsilon ? domain.outer : 0;
    else if (domain.shape == FX_BOX && fabsf(domain.width) >= kTinyEpsilon && fabsf(domain.height) >= kTinyEpsilon &&
             fabsf(domain.depth) >= kTinyEpsilon)
        reach = sqrtf(domain.width * domain.width + domain.height * domain.height + domain.depth * domain.depth);
    else if (domain.shape != FX_BOX)
        return;
    if (reach != 0) {
        if (!domain_inside(domain, particle.position))
            return;
        XMFLOAT3 from{particle.position.x - domain.offset.x, particle.position.y - domain.offset.y,
                      particle.position.z - domain.offset.z};
        strength = 1 - sqrtf(from.x * from.x + from.y * from.y + from.z * from.z) / reach;
        if (strength < kTinyEpsilon)
            return;
    }
    static const int kAxisSeeds[3] = {0, 3, 5};
    float push[3];
    for (int axis = 0; axis < 3; axis++) {
        float noise = fx_octaves(particle.age, turbulence.frequency, turbulence.octaves,
                                 (int)particle.seed + kAxisSeeds[axis], turbulence.smooth);
        push[axis] =
            fabsf(turbulence.ratio[axis]) >= kTinyEpsilon ? sinf((noise + noise) * 3.14f) * turbulence.ratio[axis] : 0;
    }
    float fade = fabsf(particle.life) >= kTinyEpsilon ? 1 - life_fraction(particle) * turbulence.attenuation : 1;
    float length = sqrtf(push[0] * push[0] + push[1] * push[1] + push[2] * push[2]);
    if (length <= 0)
        return;
    float magnitude =
        ((turbulence.magnitude - turbulence.minMagnitude) * strength + turbulence.minMagnitude) * fade / length;
    particle.position.x += push[0] * magnitude * dt;
    particle.position.y += push[1] * magnitude * dt;
    particle.position.z += push[2] * magnitude * dt;
}

// As the game: size and velocity start from the particle's start values every step, then each action changes them;
// acceleration adds without a time factor (an offset, not an integration), and a kill volume ends the life as the
// game does (age 1000 s of 100 s).
static void life_actions(FxRun& run, const FxEmitter& emitter, FxParticle& particle, float dt) {
    float fraction = life_fraction(particle);
    float widthScale = emitter.sizeOverLife[0].get(fraction, particle.seed, run.random, 1);
    float heightScale =
        emitter.square ? widthScale : emitter.sizeOverLife[1].get(fraction, particle.seed, run.random, widthScale);
    particle.width = particle.startWidth * widthScale;
    particle.height = particle.startHeight * heightScale;
    particle.velocity = particle.startVelocity;
    float* velocity = &particle.velocity.x;
    for (int axis = 0; axis < 3; axis++) {
        velocity[axis] += emitter.acceleration[axis].get(fraction, particle.seed, run.random, 0);
        velocity[axis] *= emitter.velocityOverLife[axis].get(fraction, particle.seed, run.random, 1);
    }
    particle.fallSpeed += emitter.gravity * dt;
    for (const FxTurbulence& turbulence : emitter.turbulence)
        turbulence_push(turbulence, particle, dt);
    for (const FxKillVolume& volume : emitter.killVolumes)
        if (domain_inside(volume.domain, particle.position) == volume.killInside) {
            particle.age = 1000;
            particle.life = 100;
        }
}

// False when it died: older than its lifetime, but never in its first two steps.
static bool move_particle(FxRun& run, const FxEmitter& emitter, FxParticle& particle, float dt) {
    life_actions(run, emitter, particle, dt);
    particle.position.x += particle.velocity.x * dt;
    particle.position.y += (particle.velocity.y - particle.fallSpeed) * dt;
    particle.position.z += particle.velocity.z * dt;
    particle.rotation += particle.rotationRate * dt;
    particle.age += dt;
    particle.steps++;
    return particle.steps < 3 || particle.life <= 0.001f || particle.age <= particle.life;
}

// At most 64 per step by the rate; bursts once per cycle (every max(duration, 2.5 s), so a one-shot effect repeats
// in the preview).
static void emit(FxRun& run, size_t emitterIndex, float dt) {
    const FxEmitter& emitter = run.fx->emitters[emitterIndex];
    std::vector<FxParticle>& particles = run.particles[emitterIndex];
    float sinceDelay = run.time - emitter.delay;
    if (sinceDelay < 0)
        return;
    float rate = std::max(emitter.rate.get(emitter_seconds(emitter, run.time), 0, run.random, 0), 0.f);
    run.owed[emitterIndex] += rate * dt;
    for (int spawned = 0; run.owed[emitterIndex] >= 1 && spawned < 64; spawned++) {
        run.owed[emitterIndex] -= 1;
        if ((int)particles.size() < emitter.maxParticles)
            particles.push_back(spawn(run, emitter));
    }
    if (emitter.bursts.empty())
        return;
    float period = std::max(emitter.duration, 2.5f);
    int cycle = (int)(sinceDelay / period);
    if (cycle == run.cycle[emitterIndex])
        return;
    run.cycle[emitterIndex] = cycle;
    for (const XMFLOAT2& burst : emitter.bursts)
        for (int count = 0; count < (int)burst.y && count < 64; count++)
            if ((int)particles.size() < emitter.maxParticles)
                particles.push_back(spawn(run, emitter));
}

void fx_start(FxRun& run, const Fx* fx, uint32_t seed) {
    run = FxRun{};
    run.fx = fx;
    run.seed = seed;
    run.random.state = seed;
    size_t emitters = fx ? fx->emitters.size() : 0;
    run.particles.resize(emitters);
    run.owed.assign(emitters, 0);
    run.cycle.assign(emitters, -1);
}

// A dead particle is replaced by the last one.
void fx_step(FxRun& run, float dt) {
    if (!run.fx)
        return;
    run.time += dt;
    for (size_t emitterIndex = 0; emitterIndex < run.particles.size(); emitterIndex++) {
        const FxEmitter& emitter = run.fx->emitters[emitterIndex];
        std::vector<FxParticle>& particles = run.particles[emitterIndex];
        for (size_t index = 0; index < particles.size();) {
            if (move_particle(run, emitter, particles[index], dt))
                index++;
            else {
                particles[index] = particles.back();
                particles.pop_back();
            }
        }
        emit(run, emitterIndex, dt);
    }
}

// Replays from the seed in kFxStep steps, so a scrub lands on the same particles as playing there.
void fx_seek(FxRun& run, float time) {
    fx_start(run, run.fx, run.seed);
    int steps = (int)(time / kFxStep + 0.5f);
    for (int step = 0; step < steps; step++)
        fx_step(run, kFxStep);
}

int fx_count(const FxRun& run) {
    int count = 0;
    for (const std::vector<FxParticle>& particles : run.particles)
        count += (int)particles.size();
    return count;
}

// The live particles' centres widened by their size; false when none is alive.
bool fx_bounds(const FxRun& run, XMFLOAT3& low, XMFLOAT3& high) {
    bool any = false;
    for (const std::vector<FxParticle>& particles : run.particles)
        for (const FxParticle& particle : particles) {
            float half = std::max(particle.width, particle.height) / 2;
            XMFLOAT3 from{particle.position.x - half, particle.position.y - half, particle.position.z - half};
            XMFLOAT3 to{particle.position.x + half, particle.position.y + half, particle.position.z + half};
            low = any ? XMFLOAT3{std::min(low.x, from.x), std::min(low.y, from.y), std::min(low.z, from.z)} : from;
            high = any ? XMFLOAT3{std::max(high.x, to.x), std::max(high.y, to.y), std::max(high.z, to.z)} : to;
            any = true;
        }
    return any;
}

static float curve_top(const FxCurve& curve) {
    float top = 0;
    for (const FxKey& key : curve.keys)
        top = std::max(top, key.high);
    return top;
}
// Its longest emitter (delay, duration and the particles' longest life), from 1 to 10 s.
float fx_length(const Fx& fx) {
    float length = 1;
    for (const FxEmitter& emitter : fx.emitters) {
        float life = std::max(curve_top(emitter.life.upper), curve_top(emitter.life.lower));
        length = std::max(length, emitter.delay + std::max(emitter.duration, life));
    }
    return std::min(length, 10.f);
}

// Straight between keys; not confirmed against the game's colour evaluation.
static XMFLOAT4 row_colour(const std::vector<FxColourKey>& keys, float ageFraction) {
    if (keys.empty())
        return {1, 1, 1, 1};
    if (ageFraction <= keys.front().time)
        return keys.front().colour;
    for (size_t index = 1; index < keys.size(); index++) {
        if (ageFraction > keys[index].time)
            continue;
        float blend = (ageFraction - keys[index - 1].time) / std::max(keys[index].time - keys[index - 1].time, 1e-6f);
        const XMFLOAT4& from = keys[index - 1].colour;
        const XMFLOAT4& to = keys[index].colour;
        return {from.x + (to.x - from.x) * blend, from.y + (to.y - from.y) * blend, from.z + (to.z - from.z) * blend,
                from.w + (to.w - from.w) * blend};
    }
    return keys.back().colour;
}
// blend mixes the emitter's two colour rows.
XMFLOAT4 fx_colour(const FxEmitter& emitter, float ageFraction, float blend) {
    XMFLOAT4 low = row_colour(emitter.colours[0], ageFraction);
    XMFLOAT4 high = emitter.colours[1].empty() ? low : row_colour(emitter.colours[1], ageFraction);
    float scale = emitter.colourScale;
    return {(low.x + (high.x - low.x) * blend) * scale, (low.y + (high.y - low.y) * blend) * scale,
            (low.z + (high.z - low.z) * blend) * scale, low.w + (high.w - low.w) * blend};
}

void fx_peak_start(FxPeakSearch& search, const Fx* fx, uint32_t seed) {
    search = FxPeakSearch{};
    fx_start(search.run, fx, seed);
}
// Keeps a copy of the step with the most particles (the first, when several have as many); true when the search
// is over.
bool fx_peak_step(FxPeakSearch& search, int steps) {
    for (int step = 0; step < steps && !search.done; step++) {
        fx_step(search.run, kFxStep);
        int count = fx_count(search.run);
        if (count > search.bestCount) {
            search.best = search.run;
            search.bestCount = count;
            search.bestTime = search.run.time;
        }
        search.done = search.run.time >= kFxPeakSeconds - kFxStep / 2;
    }
    return search.done;
}
