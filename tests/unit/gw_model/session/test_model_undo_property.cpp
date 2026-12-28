// Property test: random command sequences; undo all the way back and redo all
// the way forward must reproduce every intermediate project state exactly
// (values, names, revisions, dependencies, staleness, order).
#include "test_support.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <random>

using namespace gw;
using nlohmann::json;

namespace {

ObjectValue random_value(std::mt19937& rng, ObjectKind kind) {
    const auto s = static_cast<unsigned>(rng() % 1000);
    switch (kind) {
        case ObjectKind::Dataset: return gwtest::sample_dataset(s, 5 + s % 7);
        case ObjectKind::VariogramModel: return gwtest::sample_model(s);
        case ObjectKind::ExperimentalVariogram: return gwtest::sample_experimental(s);
        case ObjectKind::Grid: return gwtest::sample_grid(s);
        case ObjectKind::GridDef: {
            GridDef g;
            g.nx = 1 + s % 9;
            g.xmn = s;
            return g;
        }
        case ObjectKind::TransformTable: {
            TransformTable t;
            t.source_variable = "Cu";
            t.table = {{0.0, -1.0}, {static_cast<double>(s), 1.0}};
            return t;
        }
        default: {
            ParameterSet ps;
            ps.operation = "gslib.kt3d";
            ps.values = {{"nx", s}};
            return ps;
        }
    }
}

constexpr ObjectKind kKinds[] = {ObjectKind::Dataset,        ObjectKind::VariogramModel, ObjectKind::ExperimentalVariogram,
                                 ObjectKind::Grid,           ObjectKind::GridDef,        ObjectKind::TransformTable,
                                 ObjectKind::ParameterSet};

}  // namespace

TEST_CASE("random command sequences undo and redo exactly", "[project][undo][property]") {
    const auto seed = GENERATE(range(1u, 41u));
    CAPTURE(seed);
    std::mt19937 rng(seed);
    Project p;

    // states[k] = image after k undo entries; merged replaces overwrite the top.
    std::vector<json> states{gwtest::project_image(p)};
    std::vector<json> undone;   // states popped by undo, redo-able until the next execute
    std::optional<ObjectId> last_replaced;   // merge tracking (consecutive replaces of one id)
    int executed = 0;

    auto pick = [&]() -> std::optional<ObjectId> {
        auto all = p.list_all();
        if (all.empty()) return std::nullopt;
        return all[rng() % all.size()];
    };

    const int steps = 60;
    for (int step = 0; step < steps; ++step) {
        const auto op = static_cast<unsigned>(rng() % 100);
        std::unique_ptr<gs::core::ICommand> cmd;
        std::optional<ObjectId> replaced;
        if (op < 10 && p.can_undo()) {   // occasional undo in the middle
            REQUIRE(p.undo());
            undone.push_back(states.back());
            states.pop_back();
            REQUIRE(gwtest::project_image(p) == states.back());
            last_replaced.reset();
            continue;
        }
        if (op < 35 || p.list_all().empty()) {
            const ObjectKind k = kKinds[rng() % std::size(kKinds)];
            std::vector<Dependency> deps;
            if (auto d = pick(); d && rng() % 2) deps.push_back({*d, p.revision_of(*d)});
            cmd = add_object(p, ObjectId::generate(), random_value(rng, k), "obj" + std::to_string(step), deps);
        } else if (op < 65) {
            const auto id = *pick();
            const auto kind = p.info(id)->kind;
            std::optional<std::vector<Dependency>> deps;
            if (rng() % 3 == 0) {
                deps.emplace();
                if (auto d = pick(); d && *d != id) deps->push_back({*d, p.revision_of(*d)});
            }
            cmd = replace_object(p, id, random_value(rng, kind), deps);
            replaced = id;
        } else if (op < 75) {
            cmd = rename_object(p, *pick(), "renamed" + std::to_string(step));
        } else if (op < 85) {
            cmd = remove_object(p, *pick());
        } else if (op < 92) {
            auto sets = p.list(ObjectKind::ParameterSet);
            if (sets.empty()) continue;
            const auto id = sets[rng() % sets.size()];
            cmd = set_binding_override(p, id, "nx", rng() % 2 ? std::optional<json>(json(int(rng() % 50)))
                                                             : std::nullopt);
        } else {
            std::vector<std::unique_ptr<gs::core::ICommand>> parts;
            parts.push_back(add_object(p, ObjectId::generate(), random_value(rng, ObjectKind::GridDef), "macro-a"));
            parts.push_back(rename_object(p, *pick(), "macro-renamed"));
            parts.push_back(add_object(p, ObjectId::generate(), random_value(rng, ObjectKind::VariogramModel), "macro-b"));
            cmd = make_macro_command("macro", std::move(parts));
        }
        REQUIRE(p.execute(std::move(cmd)));
        ++executed;
        undone.clear();
        const bool merged = replaced && last_replaced && *replaced == *last_replaced;
        if (merged)
            states.back() = gwtest::project_image(p);
        else
            states.push_back(gwtest::project_image(p));
        last_replaced = replaced;
    }
    REQUIRE(executed > 0);

    // Undo everything, checking each intermediate state.
    std::vector<json> forward = states;
    forward.insert(forward.end(), undone.rbegin(), undone.rend());
    for (std::size_t k = 0; k < undone.size(); ++k) REQUIRE(p.redo());   // trailing undos first
    REQUIRE(gwtest::project_image(p) == forward.back());
    states = forward;
    for (std::size_t k = states.size() - 1; k > 0; --k) {
        REQUIRE(p.can_undo());
        REQUIRE(p.undo());
        REQUIRE(gwtest::project_image(p) == states[k - 1]);
    }
    CHECK_FALSE(p.can_undo());
    CHECK(p.list_all().empty());

    // Redo everything.
    for (std::size_t k = 1; k < forward.size(); ++k) {
        REQUIRE(p.can_redo());
        REQUIRE(p.redo());
        REQUIRE(gwtest::project_image(p) == forward[k]);
    }
    CHECK_FALSE(p.can_redo());
}
