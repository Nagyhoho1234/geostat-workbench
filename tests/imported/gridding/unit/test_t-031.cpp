#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <string>

#include "style_codecs.hpp"

using namespace gs::core;
using namespace gs::io;

TEST_CASE("T-031: .CLR legacy ASCII & extended JSON round-trip", "[t031]") {
    const std::string legacy_clr =
        "ColorMap 2 1\n"
        "0.0 0 0 128 255\n"
        "50.0 0 255 0 200\n"
        "100.0 255 255 255 255\n";

    auto cm = parse_clr(legacy_clr);
    REQUIRE(cm.has_value());
    REQUIRE(cm->color_stops.size() == 3);
    REQUIRE(cm->color_stops[1].position_0_1 == Catch::Approx(0.5));
    REQUIRE(cm->color_stops[1].color.g == 255);
    REQUIRE(cm->color_stops[1].color.a == 200);

    cm->interp = InterpolationMode::Cosine;
    cm->logarithmic = true;
    cm->opacity_stops = {{0.0, 0.2f}, {1.0, 1.0f}};
    auto js = serialize_clr_json(*cm);
    auto cm2 = parse_clr(js);
    REQUIRE(cm2.has_value());
    REQUIRE(cm2->interp == InterpolationMode::Cosine);
    REQUIRE(cm2->logarithmic);
    REQUIRE(cm2->opacity_stops.size() == 2);

    auto ascii = serialize_clr_ascii(*cm2);
    auto cm3 = parse_clr(ascii);
    REQUIRE(cm3.has_value());
    REQUIRE(cm3->color_stops.size() == 3);
}

TEST_CASE("T-031: .LVL legacy LVL3 ASCII & JSON round-trip", "[t031]") {
    const std::string lvl3 =
        "LVL3\n"
        "'Level Flags LColor LStyle LWidth FFGColor FBGColor FPattern FMode\n"
        "120.0 3 \"R0 G0 B255 A255\" \"Solid\" 0.02 \"R0 G200 B180 A255\" \"White\" \"Solid\" 1\n"
        "100.0 1 \"Black\" \"Dash\" 0.01 \"Red\" \"White\" \"None\" 0\n";

    auto tbl = parse_lvl(lvl3);
    REQUIRE(tbl.has_value());
    REQUIRE(tbl->levels.size() == 2);
    // Sorted ascending
    REQUIRE(tbl->levels[0].z == Catch::Approx(100.0));
    REQUIRE(tbl->levels[0].show_label);
    REQUIRE_FALSE(tbl->levels[0].show_hachure);
    REQUIRE(tbl->levels[1].z == Catch::Approx(120.0));
    REQUIRE(tbl->levels[1].show_label);
    REQUIRE(tbl->levels[1].show_hachure);
    REQUIRE(tbl->levels[1].line.color.b == 255);
    REQUIRE(tbl->levels[1].fill.bg_opaque);

    auto tbl2 = parse_lvl(serialize_lvl_json(*tbl));
    REQUIRE(tbl2.has_value());
    REQUIRE(tbl2->levels.size() == 2);
    auto tbl3 = parse_lvl(serialize_lvl_ascii(*tbl2));
    REQUIRE(tbl3.has_value());
    REQUIRE(tbl3->levels[1].line.width_in == Catch::Approx(0.02f));
}

TEST_CASE("T-031: .CLS, Symbology (.SSUV/.COLORCLASS/.SYMBOLCLASS), .LBT & Legacy .SET parsers", "[t031]") {
    // .CLS JSON + ASCII
    ClassedPostFile cls;
    cls.binning_method = "EqualNumber";
    ClassBin b;
    b.name = "Low";
    b.min_inclusive = 0.0;
    b.max_exclusive = 10.0;
    b.symbol.glyph_index = 12;
    b.symbol.size_in = 0.15f;
    b.symbol.fill_color = {255, 0, 0, 255};
    cls.classes.push_back(b);
    auto cls2 = parse_cls(serialize_cls_json(cls));
    REQUIRE(cls2.has_value());
    REQUIRE(cls2->classes.size() == 1);
    REQUIRE(cls2->classes[0].symbol.glyph_index == 12);

    auto cls_ascii = parse_cls("0.0 10.0 \"MSI Default Symbols\" 12 0.15 \"Red\" \"Black\" \"Low\"\n");
    REQUIRE(cls_ascii.has_value());
    REQUIRE(cls_ascii->classes.size() == 1);
    REQUIRE(cls_ascii->classes[0].symbol.fill_color.r == 255);

    // Symbology
    SymbologyFile sym;
    sym.kind = "ClassedColors";
    sym.attribute_field = "POP";
    sym.bins.push_back(b);
    auto sym2 = parse_symbology(serialize_symbology_json(sym));
    REQUIRE(sym2.has_value());
    REQUIRE(sym2->attribute_field == "POP");

    // .LBT
    TextTemplate tpl;
    tpl.name = "Sqrt";
    tpl.main_symbol_index = 182;
    tpl.strings.push_back({"#", 10.0, 0.0, {}, 1});
    tpl.lines.push_back({0.0, 12.0, 20.0, 12.0, "ExtendRight"});
    auto lbt2 = parse_lbt(serialize_lbt_json({tpl}));
    REQUIRE(lbt2.has_value());
    REQUIRE(lbt2->size() == 1);
    REQUIRE((*lbt2)[0].main_symbol_index == 182);

    // Legacy .SET attribute parsers
    auto sl = parse_set_line("\"R10 G20 B30\" \"Solid\" 25");
    REQUIRE(sl.has_value());
    REQUIRE(sl->color.r == 10);
    REQUIRE(sl->width_in == Catch::Approx(0.025f));

    auto sf = parse_set_fill("1 \"Black\" \"White\" \"Solid\" 0.1 0.2 1.5 2.0 0 1");
    REQUIRE(sf.has_value());
    REQUIRE(sf->stretch);
    REQUIRE(sf->scale_x == Catch::Approx(1.5f));

    auto sfn = parse_set_font("\"Arial\" \"Blue\" 48 14.5");
    REQUIRE(sfn.has_value());
    REQUIRE(sfn->flags == (FontStyle::kBold | FontStyle::kItalic));
    REQUIRE(sfn->size_pt == Catch::Approx(14.5f));

    auto ssym = parse_set_symbol("\"MSI Default Symbols\" \"Red\" \"Black\" 0 14 0.25");
    REQUIRE(ssym.has_value());
    REQUIRE(ssym->glyph_index == 14);

    auto slbl = parse_set_numeric_label("5 1 3 3 0 0 \"$\" \" m\"");
    REQUIRE(slbl.has_value());
    REQUIRE(slbl->type == 1);
    REQUIRE(slbl->prefix == "$");
    REQUIRE(slbl->suffix == " m");
}
