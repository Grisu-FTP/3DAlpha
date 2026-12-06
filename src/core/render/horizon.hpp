#pragma once

// Hills hide what is behind them -- the half of occlusion the visibility graph
// cannot see.
//
// The graph in core/mesh/visibility.hpp answers "is there air to walk through",
// and over open ground there always is: the walk climbs the sky above a hill and
// comes down the far side. This answers a different question, geometrically:
// is every line from the eye to this section blocked by solid sections nearer
// than it?
//
// **The occluders are the sections the walk already treats as walls** -- mask 0,
// no air volume joining any two faces -- so a ray that enters one cannot leave
// it, and the claim needs no new data and cannot go stale separately from the
// masks. Per column the topmost run of such sections is one occluder: a
// footprint, and a vertical interval.
//
// Rays are binned by azimuth. A column occludes a bin only if it spans the
// *whole* bin, and a candidate section is hidden only if every bin its
// footprint touches has an occluder nearer than it whose height interval holds
// the section's whole range of slopes. Every approximation in here rounds the
// same way -- occluders shrink, candidates grow -- so a miss costs a section
// drawn that did not need to be, never one missing that did.
//
// Nothing here allocates once warm. Cost is one pass over the columns in range
// to build and a handful of compares per candidate column, with no square roots
// and no trigonometry: Espresso has neither fsqrt nor a fast atan2.

#include "core/util/math.hpp"
#include "core/util/types.hpp"

#include <vector>

namespace mc::render {

class SectionField;

class HorizonCuller {
public:
    // A power of two, so a bin wraps with a mask. Bins are uniform in
    // pseudo-angle, which is 1.8 to 3.6 degrees wide.
    static constexpr int kBins = 128;

    // Rebuilds the occluders for this frame. `eye` is measured from the
    // camera chunk's own corner on x and z and in absolute blocks on y -- the
    // same relative space the frustum lives in, so nothing is a float at the
    // Far Lands.
    void build(const SectionField& field, i32 cameraChunkX, i32 cameraChunkZ, const Vec3& eye);

    // Off until build() has run, and off again after clear(): a caller with no
    // eye position simply never gets any culling from here.
    bool active() const { return active_; }
    void clear() { active_ = false; }

    // Whether every line of sight to the section is blocked. `cell` is
    // SectionField::cellOf for the column, which the caller has in hand and
    // which keys a per-frame cache so a column's eight sections share one
    // angle computation.
    bool hides(i32 chunkX, int sectionY, i32 chunkZ, int cell);

    int occluderColumns() const { return occluderColumns_; }

private:
    struct Entry {
        float nearDist;  // lower bound on where a ray enters the footprint
        float farDist;   // upper bound on where it leaves
        float relLo;     // solid interval, relative to the eye
        float relHi;
        i32 next;
    };

    struct ColumnInfo {
        u32 stamp = 0;
        bool usable = false;
        float nearDist = 0.0f;
        float farDist = 0.0f;
        float angleMin = 0.0f;  // pseudo-angle, unwrapped, in bins
        float angleMax = 0.0f;
    };

    // Returns false when the footprint cannot be bounded -- the eye is inside it
    // or on its edge. Such a column neither occludes nor is ever hidden.
    bool footprint(i32 dx, i32 dz, ColumnInfo* out) const;

    bool active_ = false;
    u32 stamp_ = 0;
    float eyeX_ = 0.0f;
    float eyeY_ = 0.0f;
    float eyeZ_ = 0.0f;
    i32 cameraChunkX_ = 0;
    i32 cameraChunkZ_ = 0;
    int occluderColumns_ = 0;

    // The nearest an occluder ends, over all of them. A candidate that starts
    // before this has nothing in front of it and is rejected in one compare,
    // which is nearly every section in range.
    float minFarDist_ = 0.0f;

    i32 binHead_[kBins];
    std::vector<Entry> entries_;
    std::vector<ColumnInfo> columns_;
};

}  // namespace mc::render
