#pragma once

// Whether the camera can see a thing an entity builder is about to pay for.
//
// a1.1.2 tests every entity against the view before drawing it (`e.class`,
// a method of another original class on the entity's box). Here the test has a second job: each pass
// draws out of a fixed buffer, nearest first once it is over budget
// (draw_budget.hpp), so anything behind the camera that is still counted takes
// the room of something in front of it. The builders ask this before they ask
// the budget, so the budget is only ever spent on what can be seen.
//
// **A sphere, generous on purpose.** The original's box is the entity's collision
// box, and a model overhangs that: a zombie's arms, a spider's legs. Culling
// a little late costs one model built for nothing; culling a little early is
// a mob that pops out of existence at the edge of the screen. The radius each
// builder passes is measured from whatever point its `place` already computes.
//
// **And a1.1.2's draw distance, which is per entity.** `RenderGlobal.renderEntities`
// (`e.a(aj, oe, F)`) asks `Entity.isInRangeToRenderVec3D` (`kh.a(aj)`) before
// the frustum, and that is `kh.a(D)`: the squared distance from the viewer's
// interpolated position (`dm.e(F)` on the player -- the eye, since a1.1.2's
// player stands at `posY = feet + 1.62`) to the entity's *current* `posX/Y/Z`,
// against `(averageEdge * 64 * renderDistanceWeight)^2`. The weight is 1.0 on
// every entity (`kh.<init>`), and the one override is the snowball's
// (`ao.a(D)`), which is four times further. So a zombie is drawn to 64 blocks,
// a cow to 66, a spider to 79, a chicken to 21 and a dropped item to 16. Tile
// entities -- the spawner's miniature, the signs -- are the dispatcher's flat
// 64 from the block's centre instead.
//
// This is not a draw budget: it is the game's own rule, and it is applied
// whatever the buffer could hold. The units an entity is written in reach far
// enough for all of it -- see entity_units.hpp.

#include "core/util/frustum.hpp"

namespace mc::render {

// `getAverageEdgeLength() * 64.0` for an entity `setSize(width, height)` made:
// its box is width x height x width.
constexpr double entityDrawRange(double width, double height)
{
    return (width + height + width) / 3.0 * 64.0;
}

// `TileEntityRenderer`'s `4096.0D`, as a distance.
inline constexpr double kTileEntityDrawRange = 64.0;

class EntityView {
public:
    // A default view sees everything, which is what the tests and the host
    // harness want.
    EntityView() = default;

    // `originX/Y/Z` is how far the builders' origin is from the origin the
    // frustum's planes are measured from -- the eye's block against the
    // camera's chunk, on every platform.
    EntityView(const Frustum& frustum, double originX, double originY, double originZ)
        : frustum_(&frustum),
          originX_(float(originX)),
          originY_(float(originY)),
          originZ_(float(originZ))
    {
    }

    // **Where a1.1.2 measures its draw distance from**: the player's
    // interpolated position -- the eye -- relative to the builders' origin.
    // A view without one applies no distance at all.
    void setEye(double x, double y, double z)
    {
        hasEye_ = true;
        eyeX_ = x;
        eyeY_ = y;
        eyeZ_ = z;
    }

    // `kh.a(D)`: whether an entity whose *current* position is (x, y, z) --
    // relative to the builders' origin, not interpolated -- is nearer the eye
    // than `range`. Strictly nearer, as the jar's `dcmpg`/`ifge` is.
    bool inRange(double x, double y, double z, double range) const
    {
        if (!hasEye_) {
            return true;
        }
        const double dx = x - eyeX_;
        const double dy = y - eyeY_;
        const double dz = z - eyeZ_;
        return dx * dx + dy * dy + dz * dz < range * range;
    }

    // (x, y, z) is relative to the builders' origin, as `place` computes it.
    bool sees(double x, double y, double z, double radius) const
    {
        if (frustum_ == nullptr) {
            return true;
        }
        const float px = float(x) + originX_;
        const float py = float(y) + originY_;
        const float pz = float(z) + originZ_;
        for (int i = 0; i < Frustum::kPlaneCount; ++i) {
            if (frustum_->plane(i).distanceTo(px, py, pz) < -float(radius)) {
                return false;
            }
        }
        return true;
    }

private:
    const Frustum* frustum_ = nullptr;
    float originX_ = 0.0f;
    float originY_ = 0.0f;
    float originZ_ = 0.0f;
    bool hasEye_ = false;
    double eyeX_ = 0.0;
    double eyeY_ = 0.0;
    double eyeZ_ = 0.0;
};

// The builders take an optional view, so one that was not given sees everything.
inline bool canSee(const EntityView* view, double x, double y, double z, double radius)
{
    return view == nullptr || view->sees(x, y, z, radius);
}

// The same for the draw distance: no view, or a view with no eye, draws at any
// distance the units can reach.
inline bool inRange(const EntityView* view, double x, double y, double z, double range)
{
    return view == nullptr || view->inRange(x, y, z, range);
}

}  // namespace mc::render
