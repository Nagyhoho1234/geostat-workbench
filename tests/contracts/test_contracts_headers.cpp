// Compile-level contract check (docs/plan.md §8.1): every contract header is
// included and every contract type is instantiated. Runtime assertions cover
// only what the wave-0 stubs implement for real.
#include "gw/engines/services.hpp"
#include "gw/gslib/roles.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/convention/par_variogram.hpp"
#include "gw/model/dataset.hpp"
#include "gw/model/experimental.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/model/grid.hpp"
#include "gw/model/ids.hpp"
#include "gw/model/persistence.hpp"
#include "gw/model/project.hpp"
#include "gw/model/results.hpp"
#include "gw/model/run_record.hpp"
#include "gw/model/variogram.hpp"

#include <catch2/catch_test_macros.hpp>

#include <type_traits>
#include <unordered_set>

namespace {

// Every ObjectKind maps to its value type, both ways.
static_assert(gw::object_kind_v<gw::Dataset> == gw::ObjectKind::Dataset);
static_assert(gw::object_kind_v<gw::VariogramModel> == gw::ObjectKind::VariogramModel);
static_assert(gw::object_kind_v<gw::IndicatorModelSet> == gw::ObjectKind::IndicatorModelSet);
static_assert(gw::object_kind_v<gw::CoregionalizationModel> == gw::ObjectKind::CoregionalizationModel);
static_assert(gw::object_kind_v<gw::ExperimentalVariogram> == gw::ObjectKind::ExperimentalVariogram);
static_assert(gw::object_kind_v<gw::VariogramMap> == gw::ObjectKind::VariogramMap);
static_assert(gw::object_kind_v<gw::GridDef> == gw::ObjectKind::GridDef);
static_assert(gw::object_kind_v<gw::Grid> == gw::ObjectKind::Grid);
static_assert(gw::object_kind_v<gw::GridStack> == gw::ObjectKind::GridStack);
static_assert(gw::object_kind_v<gw::TransformTable> == gw::ObjectKind::TransformTable);
static_assert(gw::object_kind_v<gw::DeclusterResult> == gw::ObjectKind::DeclusterResult);
static_assert(gw::object_kind_v<gw::CrossValidation> == gw::ObjectKind::CrossValidation);
static_assert(gw::object_kind_v<gw::ReproductionCheck> == gw::ObjectKind::ReproductionCheck);
static_assert(gw::object_kind_v<gw::ParameterSet> == gw::ObjectKind::ParameterSet);
static_assert(gw::object_kind_v<gw::RunRecord> == gw::ObjectKind::RunRecord);

static_assert(!std::is_copy_constructible_v<gw::Project>);
static_assert(std::is_nothrow_move_constructible_v<gw::Project>);
static_assert(std::is_abstract_v<gw::engines::IExperimentalEngine>);
static_assert(std::is_abstract_v<gw::engines::IVariogramFitter>);
static_assert(std::is_abstract_v<gw::engines::IDeclusterer>);
static_assert(std::is_abstract_v<gw::engines::ITransform>);
static_assert(std::is_abstract_v<gw::engines::IEstimator>);
static_assert(std::is_abstract_v<gw::engines::ISimulator>);
static_assert(std::is_abstract_v<gw::engines::IOperation>);
static_assert(std::is_abstract_v<gw::engines::IPreparedRun>);

// Minimal concrete services, to prove the interfaces are implementable.
struct FakeEstimator final : gw::engines::IEstimator {
    std::string_view id() const override { return "test.fake_estimator"; }
    gw::Result<gw::Grid> run(const gw::Dataset&, const gw::VariogramModel&, const gw::engines::KrigeParams&,
                             const gw::GridDef& def, gw::JobContext&) override {
        gw::Grid g;
        g.def = def;
        return g;
    }
};
struct FakeEngine final : gw::engines::IExperimentalEngine {
    std::string_view id() const override { return "test.fake_engine"; }
    gw::Result<gw::ExperimentalVariogram> compute(const gw::Dataset&, const gw::engines::ExpVarParams&,
                                                  gw::JobContext&) override {
        return gw::ExperimentalVariogram{};
    }
};
struct FakeFitter final : gw::engines::IVariogramFitter {
    std::string_view id() const override { return "test.fake_fitter"; }
    gw::Result<gw::engines::FitResult> fit(const gw::ExperimentalVariogram&, const gw::VariogramModel& start,
                                           const gw::engines::FitSpec&, gw::JobContext&) override {
        gw::engines::FitResult r;
        r.model = start;
        return r;
    }
};
struct FakeDeclusterer final : gw::engines::IDeclusterer {
    std::string_view id() const override { return "test.fake_declus"; }
    gw::Result<gw::engines::DeclusOutput> run(const gw::Dataset&, const gw::engines::DeclusParams&,
                                              gw::JobContext&) override {
        return gw::engines::DeclusOutput{};
    }
};
struct FakeTransform final : gw::engines::ITransform {
    std::string_view id() const override { return "test.fake_nscore"; }
    gw::Result<gw::engines::NscoreOutput> forward(const gw::Dataset&, const gw::engines::NscoreParams&,
                                                  gw::JobContext&) override {
        return gw::engines::NscoreOutput{};
    }
    gw::Result<std::vector<double>> back(const gw::TransformTable&, std::span<const double> y,
                                         gw::JobContext&) override {
        return std::vector<double>(y.begin(), y.end());
    }
};
struct FakeSimulator final : gw::engines::ISimulator {
    std::string_view id() const override { return "test.fake_sim"; }
    gw::Result<gw::GridStack> run(const gw::engines::SimInputs&, const gw::engines::SimParams&,
                                  const gw::GridDef&, const std::filesystem::path&, gw::JobContext&) override {
        return gw::not_implemented("FakeSimulator");
    }
};
struct FakePrepared final : gw::engines::IPreparedRun {
    gw::Result<void> compute(gw::JobContext&) override { return {}; }
    gw::Result<std::vector<gw::ObjectId>> commit(gw::Project&) override { return std::vector<gw::ObjectId>{}; }
};
struct FakeOperation final : gw::engines::IOperation {
    std::string_view id() const override { return "native.test"; }
    gw::Result<std::unique_ptr<gw::engines::IPreparedRun>> prepare(const gw::Project&,
                                                                   const nlohmann::json&) override {
        return std::unique_ptr<gw::engines::IPreparedRun>(std::make_unique<FakePrepared>());
    }
};

}  // namespace

TEST_CASE("ids: ObjectId generate / to_string / parse", "[contracts]") {
    const auto a = gw::ObjectId::generate();
    const auto b = gw::ObjectId::generate();
    CHECK_FALSE(a.is_null());
    CHECK(a != b);
    const auto s = a.to_string();
    CHECK(s.size() == 36);
    CHECK(s[14] == '4');   // version 4
    const auto p = gw::ObjectId::parse(s);
    REQUIRE(p.has_value());
    CHECK(*p == a);
    CHECK_FALSE(gw::ObjectId::parse("not-a-uuid").has_value());
    CHECK(gw::ObjectId{}.is_null());

    std::unordered_set<gw::ObjectId> set{a, b};
    CHECK(set.size() == 2);

    gw::Ref<gw::Dataset> r{a};
    gw::Dependency d{a, 3};
    CHECK(r.id == d.id);
}

TEST_CASE("ids: kind names and error codes", "[contracts]") {
    for (int i = 0; i <= static_cast<int>(gw::ObjectKind::RunRecord); ++i) {
        const auto k = static_cast<gw::ObjectKind>(i);
        const auto n = gw::object_kind_name(k);
        CHECK_FALSE(n.empty());
        CHECK(gw::object_kind_from_name(n) == k);
    }
    const auto e = gw::not_implemented("x");
    CHECK(gw::detail_code(e) == gw::kNotImplemented);
    const auto c = gw::make_gw_error(gw::ErrorCode::InvalidArgument, gw::convention::kTooManyStructures, "5 > 4");
    CHECK(gw::detail_code(c) == gw::convention::kTooManyStructures);
    CHECK(gw::detail_code(gw::Error{}).empty());
}

TEST_CASE("model value types instantiate", "[contracts]") {
    gw::Dataset ds;
    ds.name = "cluster";
    ds.columns = {{"x", {0.0, 1.0}}, {"y", {0.0, 1.0}}, {"z", {0.0, 0.0}}, {"Cu", {1.0, 2.0}}};
    ds.roles[gw::ColumnRole::X] = {0};
    ds.roles[gw::ColumnRole::Y] = {1};
    CHECK_FALSE(ds.is3d());
    ds.roles[gw::ColumnRole::Z] = {2};
    CHECK(ds.is3d());
    CHECK(ds.row_count() == 2);
    CHECK(ds.column_index("Cu") == 3u);
    ds.weights.push_back(gw::WeightSet{"declus", {1.0, 1.0}, std::nullopt});
    CHECK(ds.weight_set("declus") != nullptr);
    gw::TransformTable tt;
    tt.table = {{1.0, -1.0}, {2.0, 1.0}};

    gw::GridDef gd;
    gd.nx = 3;
    gd.ny = 2;
    CHECK(gd.validate().has_value());
    CHECK(gd.index(2, 1) == 5);
    auto g2 = gd.to_gs2d();
    REQUIRE(g2.has_value());
    CHECK(gw::GridDef::from_gs2d(*g2) == gd);
    gw::Grid grid{gd, {"estimate"}, {std::vector<double>(6, 0.0)}};
    CHECK(grid.validate().has_value());
    CHECK(grid.band("estimate") != nullptr);
    gw::GridStack stack;
    CHECK(stack.realizations() == 0);

    gw::ExperimentalVariogram ev;
    ev.curves.push_back(gw::DirectionalCurve{gw::Direction3{}, gw::Estimator::Semivariogram, "Cu", "Cu", 0.0,
                                             {gw::LagBin{}}});
    gw::VariogramMap vm;

    gw::VariogramModel m;
    m.nugget_micro = 0.1;
    m.structures.push_back(gw::Structure{gw::StructureType::Exponential, 0.9, 10.0, 1.5, gw::Anisotropy3{}});
    CHECK(m.nugget() == 0.1);
    CHECK(m.bounded());
    for (int i = 0; i < gw::kStructureTypeCount; ++i) {
        const auto t = static_cast<gw::StructureType>(i);
        CHECK(gw::structure_type_from_name(gw::structure_type_name(t)) == t);
    }
    gw::IndicatorModelSet ims{{0.5}, {m}, false};
    gw::CoregionalizationModel cm{{"a", "b"}, {{m, m}, {m}}};

    gw::RunRecord rr;
    rr.operation = "gslib.sgsim";
    CHECK_FALSE(rr.is_terminal());
    CHECK(gw::run_state_name(gw::RunRecord::State::Interrupted) == "interrupted");
    gw::ParameterSet ps;
    ps.overrides["nst"] = 2;

    gw::DeclusterResult dr;
    gw::CrossValidation cv;
    gw::ReproductionCheck rc;

    // Every kind fits in ObjectValue.
    std::vector<gw::ObjectValue> values{ds, m, ims, cm, ev, vm, gd, grid, stack, tt, dr, cv, rc, ps, rr};
    for (std::size_t i = 0; i < values.size(); ++i)
        CHECK(gw::kind_of(values[i]) == static_cast<gw::ObjectKind>(i));
}

TEST_CASE("project API compiles and runs", "[contracts]") {
    gw::Project p;
    p.set_name("demo");
    CHECK(p.name() == "demo");
    CHECK(p.next_seed() % 2 == 1);
    const auto id = gw::ObjectId::generate();
    CHECK(p.get(gw::Ref<gw::Dataset>{id}) == nullptr);
    CHECK(p.snapshot(gw::Ref<gw::VariogramModel>{id}) == nullptr);
    gw::ActiveSelection sel;
    sel.dataset = gw::Ref<gw::Dataset>{id};
    p.set_active(sel);
    CHECK(p.active() == sel);
    const int token = p.subscribe([](std::span<const gw::ChangeEvent>) {});
    p.unsubscribe(token);

    std::vector<std::unique_ptr<gs::core::ICommand>> cmds;
    cmds.push_back(gw::add_object(p, id, gw::VariogramModel{}, "model"));
    cmds.push_back(gw::replace_object(p, id, gw::VariogramModel{}));
    cmds.push_back(gw::rename_object(p, id, "m2"));
    cmds.push_back(gw::set_binding_override(p, id, "nst", nlohmann::json(2)));
    cmds.push_back(gw::remove_object(p, id));
    auto macro = gw::make_macro_command("edit", std::move(cmds));
    auto r = p.execute(std::move(macro));
    // contracts-v2 (I1): the project is implemented (WS6). The macro fails on
    // set_binding_override (the object is not a ParameterSet) and is rolled back.
    REQUIRE_FALSE(r.has_value());
    CHECK(gw::detail_code(r.error()) == "gw.project.kind_mismatch");
    CHECK_FALSE(p.contains(id));
    (void)p.undo();
    (void)p.redo();
    (void)p.begin_run(gw::RunRecord{});
    (void)p.save_as("unused.gwproj");
    auto opened = gw::Project::open("unused.gwproj");
    CHECK(opened.has_value());
}

TEST_CASE("persistence surface compiles", "[contracts]") {
    gw::persistence::Layout layout{"Study.gwproj"};
    const auto id = gw::ObjectId::generate();
    CHECK(layout.object_json(id).filename().string() == id.to_string() + ".json");
    CHECK(gw::persistence::kGwcolMagic.size() == 8);
    CHECK(gw::persistence::kGwgridMagic.size() == 8);
    CHECK(gw::persistence::current_schema_version(gw::ObjectKind::Dataset) >= 1);
    gw::persistence::ProjectHeader h;
    CHECK(h.version == gw::persistence::kFormatVersion);
    (void)gw::persistence::encode_header(h);
}

TEST_CASE("converters compile", "[contracts]") {
    gw::convention::GslibModel gm;
    gm.structures.push_back(gw::convention::GslibStructure{});
    auto r = gw::convention::from_gslib(gm);
    (void)r;
    gw::convention::ToGslibOptions opt;
    CHECK(opt.max_structures == 4);
    // VarioWin / GS converters are declared with forward-declared types only.
    using ToVw = gw::Result<std::vector<gw::convention::ConversionNote>> (*)(
        const gw::VariogramModel&, vw::VariogramModel&, bool);
    ToVw f = &gw::convention::to_variowin;
    CHECK(f != nullptr);
}

TEST_CASE("engine services and registry", "[contracts]") {
    using namespace gw::engines;
    KrigeParams kp;
    CHECK(kp.variance_includes_error_nugget);   // Surfer convention is the default
    ExpVarParams evp;
    FitSpec fs;
    DeclusParams dp;
    NscoreParams np;
    SimParams sp;
    SimInputs si;
    SearchParams srch;
    (void)evp; (void)fs; (void)dp; (void)np; (void)sp; (void)si; (void)srch;

    ServiceRegistry reg;
    register_engine_services(reg);
    REQUIRE(reg.add({"test.fake_estimator", ServiceKind::Estimator, "Fake", true},
                    [] { return std::make_unique<FakeEstimator>(); }).has_value());
    CHECK_FALSE(reg.add({"test.fake_estimator", ServiceKind::Estimator, "Dup", false},
                        [] { return std::make_unique<FakeEstimator>(); }).has_value());
    (void)reg.add({"test.fake_engine", ServiceKind::ExperimentalEngine, "E", false},
                  [] { return std::make_unique<FakeEngine>(); });
    (void)reg.add({"test.fake_fitter", ServiceKind::VariogramFitter, "F", false},
                  [] { return std::make_unique<FakeFitter>(); });
    (void)reg.add({"test.fake_declus", ServiceKind::Declusterer, "D", false},
                  [] { return std::make_unique<FakeDeclusterer>(); });
    (void)reg.add({"test.fake_nscore", ServiceKind::Transform, "T", false},
                  [] { return std::make_unique<FakeTransform>(); });
    (void)reg.add({"test.fake_sim", ServiceKind::Simulator, "S", false},
                  [] { return std::make_unique<FakeSimulator>(); });
    (void)reg.add({"native.test", ServiceKind::Operation, "O", false},
                  [] { return std::make_unique<FakeOperation>(); });

    auto est = reg.create_default<IEstimator>();
    REQUIRE(est);
    gw::JobContext ctx;
    gw::GridDef gd;
    auto grid = est->run(gw::Dataset{}, gw::VariogramModel{}, kp, gd, ctx);
    REQUIRE(grid.has_value());
    auto xv = est->cross_validate(gw::Dataset{}, gw::VariogramModel{}, kp, ctx);
    CHECK(gw::detail_code(xv.error()) == gw::kNotImplemented);
    CHECK(reg.create<IVariogramFitter>("test.fake_estimator") == nullptr);   // wrong kind
    CHECK(reg.create<ITransform>("test.fake_nscore") != nullptr);
    CHECK(reg.list(ServiceKind::Simulator).size() == 1);

    gw::Project p;
    auto op = reg.create<IOperation>("native.test");
    REQUIRE(op);
    auto out = op->run(p, nlohmann::json::object(), ctx);
    CHECK(out.has_value());
}

TEST_CASE("gslib roles", "[contracts]") {
    using namespace gw::gslib;
    for (int i = 0; i < kRoleCount; ++i) {
        const auto r = static_cast<Role>(i);
        CHECK(role_from_name(role_name(r)) == r);
    }
    CHECK(role_group(Role::GridY) == RoleGroup::Grid);
    CHECK(shape_from_name("gslib3d-2line") == VariogramShape::Gslib3d2Line);
    CHECK(output_kind_from_name("realizations") == OutputKind::Realizations);
    CHECK(backend_from_name("native") == Backend::Native);
    CHECK(search_source_from_name("variogram-major-structure") == SearchSource::VariogramMajorStructure);
    OperationBindings ob;
    ob.data = DataBinding{};
    ob.grid = GridBinding{};
    ob.variogram = VariogramBinding{};
    ob.search = SearchBinding{};
    ob.transform = TransformBinding{};
    ob.cutoffs = CutoffBinding{};
    ob.outputs.push_back(OutputBinding{});
    (void)encode_bindings(ob);
}
