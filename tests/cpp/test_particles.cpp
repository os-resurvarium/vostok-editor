// Expected numbers are worked out by hand from the game's formulas, as game/particles.cpp implements them.
#include "core/common.h"
#include "game/particles.h"
#include "test.h"

namespace {
// A key at (time, value) with slopes toward its tangent handles; straight: key_type 3.
FxKey key(float time, float value, float slopeLeft = 0, float slopeRight = 0, bool straight = false) {
    FxKey made;
    made.time = time;
    made.high = value;
    made.low = value;
    made.slopeLeft = slopeLeft;
    made.slopeRight = slopeRight;
    made.smooth = !straight;
    return made;
}
FxCurve curve(std::initializer_list<FxKey> keys) {
    FxCurve made;
    made.keys = keys;
    made.timeMin = made.keys.front().time;
    made.timeMax = made.keys.back().time;
    return made;
}
FxValue constant(float value) {
    FxValue made;
    made.upper = curve({key(0, value)});
    made.lower = made.upper;
    made.set = true;
    return made;
}
bc::Node node(const std::string& name, uint8_t type) {
    bc::Node made;
    made.name = name;
    made.type = type;
    return made;
}
bc::Node float2(const std::string& name, float x, float y) {
    bc::Node made = node(name, bc::F2);
    made.data.resize(8);
    made.floats()[0] = x;
    made.floats()[1] = y;
    return made;
}
bc::Node number(const std::string& name, float value) {
    bc::Node made = node(name, bc::FLOAT);
    memcpy(&made.val, &value, 4);
    return made;
}
bc::Node key_node(float x, float y, float leftX, float leftY, float rightX, float rightY, int keyType, float delta) {
    bc::Node made = node("", bc::TABLE);
    made.kids = {float2("position", x, y), float2("left_tangent", leftX, leftY),
                 float2("right_tangent", rightX, rightY), number("delta", delta)};
    bc::Node type = node("key_type", bc::INT);
    type.val = (uint32_t)keyType;
    made.kids.push_back(type);
    return made;
}
FxEmitter emitter(float rate, float life, int maxParticles) {
    FxEmitter made;
    made.billboard = true;
    made.rate = constant(rate);
    made.life = constant(life);
    made.maxParticles = maxParticles;
    return made;
}
size_t run_steps(FxRun& run, int steps, float dt) {
    for (int step = 0; step < steps; step++)
        fx_step(run, dt);
    return run.particles.empty() ? 0 : run.particles[0].size();
}
// The weight the game gives a key's range: the seed advanced, the top 20 bits as a fraction.
float key_weight(uint32_t& state) {
    state = state * 0x8088405u + 1;
    return (float)(state >> 12) / 1048576.f;
}
}  // namespace

TEST(curves_with_straight_keys_interpolate_linearly_and_hold_their_ends) {
    FxCurve ramp = curve({key(0, 0, 0, 0, true), key(1, 10, 0, 0, true), key(3, 10, 0, 0, true)});
    CHECK_EQ(ramp.at(-5, 0, 0, -1), 0.f);
    CHECK_EQ(ramp.at(0.5f, 0, 0, -1), 5.f);
    CHECK_EQ(ramp.at(2, 0, 0, -1), 10.f);
    CHECK_EQ(ramp.at(99, 0, 0, -1), 10.f);
    CHECK_EQ(FxCurve().at(1, 0, 0, 7), 7.f);  // no keys: the fallback
    CHECK_EQ(curve({key(2, 7)}).at(0, 0, 0, -1), 7.f);
    CHECK_EQ(curve({key(1, 1), key(1, 5)}).at(1, 0, 0, -1), 1.f);  // two keys at one time: no division by zero
}

TEST(curves_bend_through_tangent_handles_as_the_game_does) {
    // (h^3 - 2h^2 + h) * slopeRight0 + (2h^3 - 3h^2 + 1) * v0 + (3h^2 - 2h^3) * v1 + (h^3 - h^2) * slopeLeft1
    FxCurve bend = curve({key(0, 0, 0, 2), key(1, 1, 0, 0)});
    CHECK_NEAR(bend.at(0.5f, 0, 0, -1), 0.75f, 1e-6f);     // 0.125 * 2 + 0.5
    CHECK_NEAR(bend.at(0.25f, 0, 0, -1), 0.4375f, 1e-6f);  // 0.140625 * 2 + 0.15625
    // One smooth key is enough for the Hermite form; both straight: a line.
    FxCurve mixed = curve({key(0, 0, 0, 2, true), key(1, 1, 0, 0, false)});
    CHECK_NEAR(mixed.at(0.5f, 0, 0, -1), 0.75f, 1e-6f);
    FxCurve straight = curve({key(0, 0, 0, 2, true), key(1, 1, 0, 0, true)});
    CHECK_NEAR(straight.at(0.5f, 0, 0, -1), 0.5f, 1e-6f);
    // The game does not scale the slopes by the segment's width: over 2 s the bend adds 0.25, not 0.5.
    FxCurve wide = curve({key(0, 0, 0, 2), key(2, 2, 0, 0)});
    CHECK_NEAR(wide.at(1, 0, 0, -1), 1.25f, 1e-6f);
}

TEST(age_values_pick_each_keys_range_by_the_particle_seed) {
    FxValue value;
    FxKey first = key(0, 10, 0, 0, true);
    first.low = 8;
    first.high = 12;
    FxKey second = key(1, 20, 0, 0, true);
    second.low = 19;
    second.high = 21;
    value.upper = curve({first, second});
    value.lower = value.upper;
    value.set = true;
    FxRandom unused;
    // In the segment ending at key 1: the seed advances once, then gives key 0's and key 1's weight.
    uint32_t state = 7;
    state = state * 0x8088405u + 1;
    float weightFirst = key_weight(state);
    float weightSecond = key_weight(state);
    float start = 8 + 4 * weightFirst;
    float end = 19 + 2 * weightSecond;
    CHECK_NEAR(value.get(0.5f, 7, unused, -1), (start + end) / 2, 1e-4f);
    CHECK_EQ(unused.state, 1u);  // Age input takes no number from the run's generator
    CHECK(value.get(0.5f, 8, unused, -1) != value.get(0.5f, 7, unused, -1));
    // After the last key: the seed advances count - 1 times, and the second weight picks the last key's value.
    state = 7;
    state = state * 0x8088405u + 1;
    key_weight(state);
    float last = 19 + 2 * key_weight(state);
    CHECK_NEAR(value.get(5, 7, unused, -1), last, 1e-4f);
}

TEST(random_values_take_a_random_time_and_blend_curve0_and_curve1) {
    FxValue value;
    value.upper = curve({key(0, 0, 0, 0, true), key(2, 10, 0, 0, true)});
    value.lower = curve({key(0, 100, 0, 0, true), key(2, 100, 0, 0, true)});
    value.input = FX_RANDOM;
    value.set = true;
    FxRandom random{42};
    FxRandom expected{42};
    float pick = expected.next();
    float blend = expected.next();
    float time = 2 * pick;
    float wanted = (5 * time) * (1 - blend) + 100 * blend;
    CHECK_NEAR(value.get(0.3f, 9, random, -1), wanted, 1e-3f);
    CHECK_EQ(random.state, expected.state);
}

TEST(values_read_from_an_effect_config_as_the_game_reads_them) {
    // {Input: "Age", source: {data: {curve0: [...], is_range: true}}}: keys out of order, tangents, a delta, a
    // straight key; no curve1: curve0 serves for both; is_range is not read.
    bc::Node curve0 = node("curve0", bc::ARRAY);
    curve0.kids = {key_node(1, 4, 0.5f, 3, 1.5f, 4, 3, 0), key_node(0, 2, -0.5f, 2, 0.25f, 3, 1, 0.5f)};
    bc::Node isRange = node("is_range", bc::BOOL);
    isRange.val = 1;
    bc::Node data = node("data", bc::TABLE);
    data.kids = {curve0, isRange};
    bc::Node source = node("source", bc::TABLE);
    source.kids.push_back(data);
    bc::Node input = node("Input", bc::STRING);
    input.set_text("Age");
    bc::Node property = node("Rate", bc::TABLE);
    property.kids = {input, source};

    FxValue value = fx_read_value(&property);
    CHECK(value.set);
    CHECK(value.input == FX_AGE);
    CHECK_EQ(value.upper.keys.size(), 2u);
    const FxKey& first = value.upper.keys[0];
    CHECK_EQ(first.time, 0.f);  // sorted by time
    CHECK_EQ(first.high, 2.5f);
    CHECK_EQ(first.low, 1.5f);
    CHECK_NEAR(first.slopeRight, 4.f, 1e-6f);  // (3 - 2) / 0.25
    CHECK(first.smooth);
    const FxKey& second = value.upper.keys[1];
    CHECK_NEAR(second.slopeLeft, 2.f, 1e-6f);  // (4 - 3) / 0.5
    CHECK(!second.smooth);
    CHECK_EQ(value.lower.keys.size(), 2u);
    CHECK_EQ(value.upper.timeMax, 1.f);
    CHECK(!fx_read_value(&property, "source1").set);
    CHECK(!fx_read_value(nullptr).set);
}

TEST(turbulence_noise_follows_the_games_table_and_hash) {
    // The table: the generator from 100, (top byte * 2) / 256 - 1; gradients times 2.12.
    float table[256];
    uint32_t state = 100;
    for (float& entry : table) {
        state = state * 0x8088405u + 1;
        float top = (float)(state >> 24);
        entry = (top + top) * 0.00390625f - 1;
    }
    auto gradient = [&](int at, int seed) {
        int hash = (int)((uint32_t)at * 0x907u + (uint32_t)seed * 0x751u);
        hash = (hash >> 8) ^ hash;
        return table[((hash % 256) + 256) % 256] * 2.12f;
    };
    CHECK_EQ(fx_noise(0, 3), 0.f);  // on a whole number the noise is 0
    float first = 0.25f * gradient(2, 3);
    float second = -0.75f * gradient(3, 3);
    CHECK_NEAR(fx_noise(2.25f, 3), (second - first) * 0.25f + first, 1e-6f);
    // Octaves: Smooth Perlin sums them, Perlin divides each by its frequency (2.375 times the last).
    float smooth = fx_noise(1.5f * 0.5f, 4) + fx_noise(1.5f * 0.5f * (0.5f * 2.375f), 5);
    CHECK_NEAR(fx_octaves(1.5f, 0.5f, 2, 4, true), smooth, 1e-6f);
    float perlin = fx_noise(0.75f, 4) / 0.5f + fx_noise(0.75f * 1.1875f, 5) / 1.1875f;
    CHECK_NEAR(fx_octaves(1.5f, 0.5f, 2, 4, false), perlin, 1e-5f);
}

TEST(emitters_spawn_by_rate_until_lifetime_balances) {
    Fx fx;
    fx.emitters.push_back(emitter(8, 1, 200));  // 8 per second, 1 s each: 10 alive (a particle dies over 1 s)
    FxRun run;
    fx_start(run, &fx, 1);
    CHECK_EQ(run_steps(run, 4, 0.25f), 8u);
    CHECK_EQ(run_steps(run, 20, 0.25f), 10u);
    CHECK_EQ(run.time, 6.f);
    for (const FxParticle& particle : run.particles[0])
        CHECK(particle.age <= particle.life + 0.25f);
    FxRun none;
    fx_step(none, 0.25f);
    CHECK(none.particles.empty());
}

TEST(emitters_respect_limit_delay_bursts_and_gravity) {
    Fx limited;
    limited.emitters.push_back(emitter(100, 5, 3));
    FxRun limitedRun;
    fx_start(limitedRun, &limited, 1);
    CHECK_EQ(run_steps(limitedRun, 10, 0.25f), 3u);

    Fx delayed;
    delayed.emitters.push_back(emitter(8, 1, 200));
    delayed.emitters[0].delay = 1;
    FxRun delayedRun;
    fx_start(delayedRun, &delayed, 1);
    CHECK_EQ(run_steps(delayedRun, 3, 0.25f), 0u);
    CHECK(run_steps(delayedRun, 2, 0.25f) > 0);

    // A burst of 5 every cycle (2.5 s at least); short-lived particles; falling.
    Fx burst;
    burst.emitters.push_back(emitter(0, 0.5f, 200));
    burst.emitters[0].bursts.push_back({0, 5});
    burst.emitters[0].gravity = 10;
    FxRun burstRun;
    fx_start(burstRun, &burst, 1);
    CHECK_EQ(run_steps(burstRun, 1, 0.25f), 5u);
    CHECK_EQ(run_steps(burstRun, 1, 0.25f), 5u);
    for (const FxParticle& particle : burstRun.particles[0])
        CHECK(particle.fallSpeed > 0 && particle.position.y < 0);
    CHECK_EQ(run_steps(burstRun, 4, 0.25f), 0u);  // all expired, the next cycle not yet begun
    CHECK_EQ(run_steps(burstRun, 4, 0.25f), 5u);  // 2.5 s: the second cycle
}

TEST(acceleration_offsets_the_start_velocity_and_kill_volumes_take_particles) {
    // Acceleration adds to the start velocity every step (no time factor): a constant 3 moves at 3 m/s, it does not
    // speed up.
    Fx fx;
    fx.emitters.push_back(emitter(0, 10, 10));
    fx.emitters[0].bursts.push_back({0, 1});
    fx.emitters[0].acceleration[0] = constant(3);
    FxRun run;
    fx_start(run, &fx, 1);
    run_steps(run, 1, 0.5f);
    float before = run.particles[0][0].position.x;
    run_steps(run, 2, 0.5f);
    CHECK_NEAR(run.particles[0][0].position.x - before, 3.f, 1e-5f);
    CHECK_NEAR(run.particles[0][0].velocity.x, 3.f, 1e-6f);
    // A box kill volume around the start point takes every particle, once it lived two steps.
    fx.emitters[0].killVolumes.push_back({});
    fx.emitters[0].killVolumes[0].domain.shape = FX_BOX;
    fx.emitters[0].killVolumes[0].domain.width = 1;
    fx.emitters[0].killVolumes[0].domain.height = 1;
    fx.emitters[0].killVolumes[0].domain.depth = 1;
    fx.emitters[0].acceleration[0] = FxValue{};
    fx_start(run, &fx, 1);
    CHECK_EQ(run_steps(run, 3, 0.1f), 1u);
    CHECK_EQ(run_steps(run, 1, 0.1f), 0u);
}

TEST(turbulence_pushes_inside_its_sphere_and_is_deterministic) {
    Fx fx;
    fx.emitters.push_back(emitter(20, 3, 200));
    fx.emitters[0].domain.shape = FX_SPHERE;
    fx.emitters[0].domain.outer = 1;
    FxTurbulence turbulence;
    turbulence.magnitude = 2;
    turbulence.frequency = 0.5f;
    turbulence.octaves = 3;
    turbulence.ratio[0] = turbulence.ratio[1] = turbulence.ratio[2] = 1;
    turbulence.domain.shape = FX_SPHERE;
    turbulence.domain.outer = 5;
    Fx still = fx;
    fx.emitters[0].turbulence.push_back(turbulence);
    FxRun pushed, calm, again;
    fx_start(pushed, &fx, 9);
    fx_start(again, &fx, 9);
    fx_start(calm, &still, 9);
    for (int step = 0; step < 60; step++) {
        fx_step(pushed, kFxStep);
        fx_step(again, kFxStep);
        fx_step(calm, kFxStep);
    }
    CHECK_EQ(pushed.particles[0].size(), calm.particles[0].size());
    bool moved = false;
    for (size_t index = 0; index < pushed.particles[0].size(); index++) {
        const FxParticle& left = pushed.particles[0][index];
        const FxParticle& right = again.particles[0][index];
        CHECK(left.position.x == right.position.x && left.position.y == right.position.y && left.seed == right.seed);
        moved |= left.position.x != calm.particles[0][index].position.x;
    }
    CHECK(moved);
    // Outside its sphere the turbulence does nothing.
    fx.emitters[0].turbulence[0].domain.offset = {100, 0, 0};
    FxRun outside;
    fx_start(outside, &fx, 9);
    for (int step = 0; step < 60; step++)
        fx_step(outside, kFxStep);
    for (size_t index = 0; index < outside.particles[0].size(); index++)
        CHECK(outside.particles[0][index].position.x == calm.particles[0][index].position.x);
}

TEST(trail_emitters_and_unplayed_actions_are_read) {
    // An emitter with a trail action and a light: the trail is noted (the game does not draw it), the light named.
    bc::Node root = node("", bc::TABLE);
    bc::Node lod = node("LOD 0", bc::TABLE);
    bc::Node emitterNode = node("", bc::TABLE);
    bc::Node type = node("particle_entity_type", bc::STRING);
    type.set_text("particle_entity_emitter_type");
    bc::Node props = node("properties", bc::TABLE);
    bc::Node children = node("children", bc::ARRAY);
    for (const char* action : {"particle_action_trail_type", "particle_action_light_type"}) {
        bc::Node actionNode = node("", bc::TABLE);
        bc::Node actionType = node("particle_entity_type", bc::STRING);
        actionType.set_text(action);
        actionNode.kids = {actionType, node("properties", bc::TABLE)};
        children.kids.push_back(actionNode);
    }
    emitterNode.kids = {type, props, children};
    bc::Node lodChildren = node("children", bc::ARRAY);
    lodChildren.kids.push_back(emitterNode);
    lod.kids.push_back(lodChildren);
    root.kids.push_back(lod);
    Fx fx;
    fx_read(root, fx);
    CHECK(fx.found);
    CHECK_EQ(fx.emitters.size(), 1u);
    CHECK(fx.emitters[0].trail && !fx.emitters[0].billboard);
    CHECK_EQ(fx.unplayed.size(), 1u);
    CHECK_EQ(fx.unplayed["light"], 1);
}

TEST(the_peak_is_the_first_step_with_the_most_particles) {
    // A burst of 5 living 0.5 s: the peak is the first step, 5 particles.
    Fx burst;
    burst.emitters.push_back(emitter(0, 0.5f, 200));
    burst.emitters[0].bursts.push_back({0, 5});
    FxPeakSearch search;
    fx_peak_start(search, &burst, 1);
    CHECK(!fx_peak_step(search, 10));
    while (!fx_peak_step(search, 10)) {
    }
    CHECK_EQ(search.bestCount, 5);
    CHECK_NEAR(search.bestTime, kFxStep, 1e-6f);
    CHECK_EQ(fx_count(search.best), 5);
    CHECK_NEAR(search.run.time, kFxPeakSeconds, kFxStep / 2);
    // 30 per second living 1 s: about 30 alive from 1 s on; the peak is reached once and stays.
    Fx steady;
    steady.emitters.push_back(emitter(30, 1, 200));
    fx_peak_start(search, &steady, 1);
    while (!fx_peak_step(search, 7)) {
    }
    CHECK(search.bestCount >= 29 && search.bestCount <= 31);
    CHECK(search.bestTime >= 0.95f && search.bestTime <= 1.1f);
}

TEST(seek_lands_on_the_particles_playing_there) {
    Fx fx;
    fx.emitters.push_back(emitter(25, 1.5f, 200));
    fx.emitters[0].domain.shape = FX_BOX;
    fx.emitters[0].domain.width = fx.emitters[0].domain.height = fx.emitters[0].domain.depth = 2;
    FxRun played, sought;
    fx_start(played, &fx, 5);
    fx_start(sought, &fx, 5);
    for (int step = 0; step < 90; step++)
        fx_step(played, kFxStep);
    fx_step(sought, kFxStep);  // seeking starts again from the seed
    fx_seek(sought, 1.5f);
    CHECK_EQ(fx_count(sought), fx_count(played));
    CHECK(sought.particles[0].back().position.x == played.particles[0].back().position.x);
    XMFLOAT3 low, high;
    CHECK(fx_bounds(played, low, high));
    CHECK(low.x >= -1.5f && high.x <= 1.5f);
    CHECK_EQ(fx_length(fx), 1.5f);
}

TEST(bone_domains_start_particles_on_the_stand_in_figure) {
    // An emitter whose animated domain names only the head: every particle starts at the stand-in head (1.68 m).
    Fx fx;
    fx.emitters.push_back(emitter(0, 5, 50));
    fx.emitters[0].bursts.push_back({0, 20});
    fx.emitters[0].domain.shape = FX_BONES;
    fx.emitters[0].domain.bones = 1u;  // bit 0: Head
    FxRun run;
    fx_start(run, &fx, 3);
    run_steps(run, 1, kFxStep);
    CHECK_EQ(run.particles[0].size(), 20u);
    for (const FxParticle& particle : run.particles[0])
        CHECK(fabsf(particle.position.y - 1.68f) < 0.01f && fabsf(particle.position.x) < 1e-6f);
}
