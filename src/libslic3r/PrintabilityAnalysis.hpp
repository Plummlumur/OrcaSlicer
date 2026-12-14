#pragma once

#include "Point.hpp"

#include <admesh/stl.h>

#include <cstddef>
#include <string>
#include <vector>

namespace Slic3r {

// What a model asks of the printer, read from its mesh alone before slicing: the faces that lie on the bed, the
// overhangs that need support or bridging, the features too thin to print well, and how the six axis-aligned
// orientations compare. The MCP command object_analyze reports it, so an assistant can recommend orientation,
// supports, walls and infill from numbers rather than from a screenshot. It is an estimate: the slicer's own
// overhang and thin-wall detection, after slicing, stays what decides the print.

struct PrintabilityParams
{
    // A down-facing surface flatter than this, in degrees from the horizontal, is an overhang. 45° is the usual
    // limit an FFF printer bridges without support.
    double overhang_angle = 45.;
    // An overhang flatter than this is a bridge (a horizontal ceiling).
    double bridge_angle = 5.;
    // A cross-section narrower than this (mm) is too thin to print: about one line width.
    double min_width = 0.42;
    // A cross-section narrower than this (mm) prints with one wall on each side, or a single line: weak and often
    // gappy. About two line widths.
    double weak_width = 0.84;
    // The most cross-sections checked for thin features, spread evenly over the height.
    std::size_t max_layers = 200;
};

// A height band of the model, mm above the bed, with the area found in it (mm²).
struct HeightBand
{
    double min_z = 0.;
    double max_z = 0.;
    double area  = 0.;
};

struct PrintabilityReport
{
    Vec3d  size             = Vec3d::Zero(); // bounding box, mm
    double volume           = 0.;            // mm³
    double surface_area     = 0.;            // mm²
    double bed_contact_area = 0.;            // faces lying flat on the bed, mm²
    double overhang_area    = 0.;            // down-facing faces flatter than overhang_angle, off the bed, mm²
    double bridge_area      = 0.;            // the part of overhang_area flatter than bridge_angle, mm²
    // Where the overhangs are, largest area first.
    std::vector<HeightBand> overhangs;
    // Heights where a cross-section is narrower than min_width (too_thin) or weak_width (weak, the thinner ones
    // excluded); area is the largest thin area of one cross-section in the band.
    std::vector<HeightBand> too_thin;
    std::vector<HeightBand> weak;
};

// One way to lay the model on the bed: the face direction `down` (in the frame of the mesh analysed) turned to face
// the bed, and what that orientation asks for.
struct OrientationCandidate
{
    std::string name; // "current", "+X", "-X", "+Y", "-Y" or "+Z": the mesh direction laid down
    Vec3d       down = Vec3d::Zero();
    double      height           = 0.;
    double      bed_contact_area = 0.;
    double      overhang_area    = 0.;
    double      bridge_area      = 0.;
};

// Analyses `its`, given as it stands on the bed (z up; the lowest point is taken as the bed).
PrintabilityReport analyze_printability(const indexed_triangle_set& its, const PrintabilityParams& params);

// The current orientation and the five other axis-aligned ones, the fewest overhangs first and, among equal ones, the
// largest bed contact.
std::vector<OrientationCandidate> compare_orientations(const indexed_triangle_set& its, const PrintabilityParams& params);

} // namespace Slic3r
