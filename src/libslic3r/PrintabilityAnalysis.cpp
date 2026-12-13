#include "PrintabilityAnalysis.hpp"

#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "TriangleMeshSlicer.hpp"
#include "libslic3r.h"

#include <Eigen/Geometry>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace Slic3r {

namespace {

// How far above the lowest point a face still lies on the bed, mm.
constexpr double kBedTolerance = 0.05;
// A face lying on the bed may tilt this much (degrees) and still count as contact.
constexpr double kFlatOnBed = 1.;

struct FaceTotals
{
    double surface = 0., volume = 0., contact = 0., overhang = 0., bridge = 0.;
};

// Sums the faces of `its` with every vertex turned by `rotation`; `on_overhang` gets each overhanging face's
// height span and area.
template<class OnOverhang>
FaceTotals face_totals(const indexed_triangle_set& its, const Eigen::Matrix3d& rotation, const PrintabilityParams& params, OnOverhang&& on_overhang)
{
    double min_z = std::numeric_limits<double>::max();
    for (const stl_vertex& v : its.vertices)
        min_z = std::min(min_z, (rotation * v.cast<double>()).z());

    const double cos_overhang = std::cos(params.overhang_angle * PI / 180.);
    const double cos_bridge   = std::cos(params.bridge_angle * PI / 180.);
    const double cos_flat     = std::cos(kFlatOnBed * PI / 180.);
    FaceTotals   t;
    for (const stl_triangle_vertex_indices& f : its.indices) {
        const Vec3d  a     = rotation * its.vertices[f[0]].cast<double>();
        const Vec3d  b     = rotation * its.vertices[f[1]].cast<double>();
        const Vec3d  c     = rotation * its.vertices[f[2]].cast<double>();
        const Vec3d  cross = (b - a).cross(c - a);
        const double area  = 0.5 * cross.norm();
        t.volume += a.dot(b.cross(c)) / 6.;
        if (area <= 0.)
            continue;
        t.surface += area;
        // How much the face looks down: 1 for a ceiling, 0 for a wall.
        const double down = -cross.z() / (2. * area);
        if (down <= 0.)
            continue;
        const double low  = std::min({a.z(), b.z(), c.z()}) - min_z;
        const double high = std::max({a.z(), b.z(), c.z()}) - min_z;
        if (high <= kBedTolerance && down >= cos_flat)
            t.contact += area;
        // Flatter than the overhang angle from the horizontal is steeper than its cosine from straight down.
        else if (down >= cos_overhang) {
            t.overhang += area;
            if (down >= cos_bridge)
                t.bridge += area;
            on_overhang(low, high, area);
        }
    }
    return t;
}

// Merges sorted bands that touch or lie within `gap` of each other, adding their areas (or keeping the larger, for
// `max_area`), and sorts the result by area, largest first.
std::vector<HeightBand> merge_bands(std::vector<HeightBand> bands, double gap, bool max_area)
{
    std::sort(bands.begin(), bands.end(), [](const HeightBand& l, const HeightBand& r) { return l.min_z < r.min_z; });
    std::vector<HeightBand> merged;
    for (const HeightBand& band : bands) {
        if (!merged.empty() && band.min_z <= merged.back().max_z + gap) {
            HeightBand& last = merged.back();
            last.max_z       = std::max(last.max_z, band.max_z);
            last.area        = max_area ? std::max(last.area, band.area) : last.area + band.area;
        } else
            merged.push_back(band);
    }
    std::sort(merged.begin(), merged.end(), [](const HeightBand& l, const HeightBand& r) { return l.area > r.area; });
    return merged;
}

// The area of `slice` (scaled) that an opening by half of `width` (mm) removes: where it is narrower than `width`.
double thin_area(const ExPolygons& slice, double width)
{
    double area = 0.;
    for (const ExPolygon& thin : diff_ex(slice, opening_ex(slice, float(scale_(width / 2.)))))
        area += thin.area();
    return area * SCALING_FACTOR * SCALING_FACTOR;
}

} // namespace

PrintabilityReport analyze_printability(const indexed_triangle_set& its, const PrintabilityParams& params)
{
    PrintabilityReport report;
    if (its.vertices.empty() || its.indices.empty())
        return report;

    Vec3d lo = Vec3d::Constant(std::numeric_limits<double>::max());
    Vec3d hi = Vec3d::Constant(std::numeric_limits<double>::lowest());
    for (const stl_vertex& v : its.vertices) {
        lo = lo.cwiseMin(v.cast<double>());
        hi = hi.cwiseMax(v.cast<double>());
    }
    report.size = hi - lo;

    std::vector<HeightBand> overhangs;
    const FaceTotals        t = face_totals(its, Eigen::Matrix3d::Identity(), params,
                                            [&overhangs](double low, double high, double area) { overhangs.push_back({low, high, area}); });
    report.volume           = std::abs(t.volume);
    report.surface_area     = t.surface;
    report.bed_contact_area = t.contact;
    report.overhang_area    = t.overhang;
    report.bridge_area      = t.bridge;
    report.overhangs        = merge_bands(std::move(overhangs), 0.5, false);

    // Thin features: cross-sections spread evenly over the height, each opened by half the width it must have; what
    // the opening removes is narrower than that. A sliver shorter than about a millimetre is a sharp corner, not a wall.
    const double height = report.size.z();
    if (height <= 0.)
        return report;
    const std::size_t  layers = std::max<std::size_t>(1, std::min(params.max_layers, std::size_t(height / 0.2)));
    const double       step   = height / double(layers);
    std::vector<float> zs;
    for (std::size_t i = 0; i < layers; ++i)
        zs.push_back(float(lo.z() + step * (double(i) + 0.5)));
    const std::vector<ExPolygons> slices = slice_mesh_ex(its, zs);
    std::vector<HeightBand>       too_thin, weak;
    for (std::size_t i = 0; i < slices.size(); ++i) {
        if (slices[i].empty())
            continue;
        const double z        = zs[i] - lo.z();
        const double thinnest = thin_area(slices[i], params.min_width);
        const double thin     = thin_area(slices[i], params.weak_width) - thinnest;
        if (thinnest > params.min_width)
            too_thin.push_back({z - step / 2., z + step / 2., thinnest});
        if (thin > params.weak_width)
            weak.push_back({z - step / 2., z + step / 2., thin});
    }
    report.too_thin = merge_bands(std::move(too_thin), step * 0.5, true);
    report.weak     = merge_bands(std::move(weak), step * 0.5, true);
    return report;
}

std::vector<OrientationCandidate> compare_orientations(const indexed_triangle_set& its, const PrintabilityParams& params)
{
    const std::pair<const char*, Vec3d> directions[] = {{"current", -Vec3d::UnitZ()}, {"+Z", Vec3d::UnitZ()},
                                                        {"+X", Vec3d::UnitX()},       {"-X", -Vec3d::UnitX()},
                                                        {"+Y", Vec3d::UnitY()},       {"-Y", -Vec3d::UnitY()}};
    std::vector<OrientationCandidate> out;
    if (its.vertices.empty())
        return out;
    for (const auto& [name, down] : directions) {
        // The turn that brings `down` to face the bed; the upside-down turn needs an axis of its own.
        const Eigen::Matrix3d rotation = name == std::string("+Z") ?
                                             Eigen::Matrix3d(Eigen::AngleAxisd(PI, Vec3d::UnitX())) :
                                             Eigen::Quaterniond::FromTwoVectors(down, -Vec3d::UnitZ()).toRotationMatrix();
        double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
        for (const stl_vertex& v : its.vertices) {
            const double z = (rotation * v.cast<double>()).z();
            lo             = std::min(lo, z);
            hi             = std::max(hi, z);
        }
        const FaceTotals t = face_totals(its, rotation, params, [](double, double, double) {});
        out.push_back({name, down, hi - lo, t.contact, t.overhang, t.bridge});
    }
    // Overhang areas in the same square centimetre count as equal, so the bed contact decides between them.
    const auto bucket = [](const OrientationCandidate& c) { return std::floor(c.overhang_area / 100.); };
    std::stable_sort(out.begin(), out.end(), [&bucket](const OrientationCandidate& l, const OrientationCandidate& r) {
        return bucket(l) != bucket(r) ? bucket(l) < bucket(r) : l.bed_contact_area > r.bed_contact_area;
    });
    return out;
}

} // namespace Slic3r
