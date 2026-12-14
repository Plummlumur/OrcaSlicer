#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "libslic3r/PrintabilityAnalysis.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <string>

using namespace Slic3r;
using Catch::Matchers::WithinAbs;

namespace {

indexed_triangle_set box(double x, double y, double z, const Vec3f& origin = Vec3f::Zero())
{
    indexed_triangle_set its = its_make_cube(x, y, z);
    for (stl_vertex& v : its.vertices)
        v += origin;
    return its;
}

} // namespace

TEST_CASE("a cube stands on its bottom face and asks for nothing", "[PrintabilityAnalysis]")
{
    const PrintabilityReport r = analyze_printability(box(20, 20, 20), PrintabilityParams());
    CHECK_THAT(r.size.z(), WithinAbs(20., 1e-6));
    CHECK_THAT(r.volume, WithinAbs(8000., 1e-3));
    CHECK_THAT(r.bed_contact_area, WithinAbs(400., 1e-3));
    CHECK(r.overhang_area == 0.);
    CHECK(r.too_thin.empty());
    CHECK(r.weak.empty());
}

TEST_CASE("a plate on a pillar overhangs as a bridge at the pillar's top", "[PrintabilityAnalysis]")
{
    indexed_triangle_set its = box(10, 10, 10, Vec3f(10, 10, 0));
    its_merge(its, box(30, 30, 2, Vec3f(0, 0, 10)));
    const PrintabilityReport r = analyze_printability(its, PrintabilityParams());
    CHECK_THAT(r.bed_contact_area, WithinAbs(100., 1e-3));
    CHECK_THAT(r.overhang_area, WithinAbs(900., 1e-3));
    CHECK_THAT(r.bridge_area, WithinAbs(900., 1e-3));
    REQUIRE(r.overhangs.size() == 1);
    CHECK_THAT(r.overhangs.front().min_z, WithinAbs(10., 1e-3));
}

TEST_CASE("a wall thinner than a line is too thin, one thinner than two lines is weak", "[PrintabilityAnalysis]")
{
    const PrintabilityParams params; // 0.42 and 0.84 mm
    const PrintabilityReport too_thin = analyze_printability(box(20, 0.3, 10), params);
    CHECK_FALSE(too_thin.too_thin.empty());

    const PrintabilityReport weak = analyze_printability(box(20, 0.6, 10), params);
    CHECK(weak.too_thin.empty());
    REQUIRE_FALSE(weak.weak.empty());
    CHECK_THAT(weak.weak.front().max_z - weak.weak.front().min_z, WithinAbs(10., 0.5));

    const PrintabilityReport solid = analyze_printability(box(20, 2, 10), params);
    CHECK(solid.too_thin.empty());
    CHECK(solid.weak.empty());
}

TEST_CASE("a plate standing on its edge is better laid flat", "[PrintabilityAnalysis]")
{
    const auto candidates = compare_orientations(box(2, 40, 40), PrintabilityParams());
    REQUIRE(candidates.size() == 6);
    CHECK((candidates.front().name == "+X" || candidates.front().name == "-X"));
    CHECK_THAT(candidates.front().bed_contact_area, WithinAbs(1600., 1e-3));
    CHECK_THAT(candidates.front().height, WithinAbs(2., 1e-6));
}
