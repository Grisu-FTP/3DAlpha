#pragma once

// **Nearest first, when there is more to draw than room to draw it.**
//
// The entity pools have no cap (core/util/segmented_pool.hpp), but each entity
// pass draws out of one vertex buffer taken once at init, and it has to: the
// GPU reads the buffer after the frame is submitted, so it cannot be grown or
// reused mid-frame, and linear memory is the chunk meshes' too. So what is
// bounded is what is *drawn*, not what exists.
//
// A builder used to fill its buffer in pool order and stop, which drops
// whichever entities happen to sit late in the pool -- and swap-removal
// reshuffles that order, so the missing ones changed from frame to frame. Now
// a pass that would overflow first sorts its entities into half-block rings
// round the eye and adds up what each ring costs. Every ring that fits is drawn
// whole; the first that does not -- the **edge** -- gets exactly the room that
// is left, in pool order; nothing past it is drawn. What a player sees past the
// budget is the far side of a crowd not drawn, which is what a shorter render
// distance looks like. A pile of drops all in one ring still draws as much of
// itself as fits rather than vanishing.
//
// **No allocation and no sort**: 336 counters on the stack and two passes, and
// a pass that already fits skips the first one entirely.
//
// **A pass that walks several pools** -- the flames, the shadows -- cannot
// hand `compute` one index for everything, so it fills a `DrawRingTally` an
// entity at a time and settles the cutoff from that. Same rings, same answer.

#include <cmath>

namespace mc::render {

// Half a block each, out to 168 blocks: past the 164 an entity's units can
// reach (entity_units.hpp) and the 154 a1.1.2 draws its furthest entity at, so
// the last ring only ever collects a cube's corners.
inline constexpr int kDrawRings = 336;
inline constexpr double kDrawRingsPerBlock = 2.0;

inline int drawRing(double dx, double dy, double dz)
{
    const double ring = std::sqrt(dx * dx + dy * dy + dz * dz) * kDrawRingsPerBlock;
    return ring >= double(kDrawRings - 1) ? kDrawRings - 1 : int(ring);
}

// What each ring costs, added up an entity at a time. See `DrawCutoff::settle`.
class DrawRingTally {
public:
    void add(double dx, double dy, double dz, int cost)
    {
        ringCost_[drawRing(dx, dy, dz)] += cost;
        total_ += cost;
    }
    int total() const { return total_; }
    int ring(int index) const { return ringCost_[index]; }

private:
    int ringCost_[kDrawRings] = {};
    int total_ = 0;
};

class DrawCutoff {
public:
    // A default cutoff draws everything; `compute` is what narrows it.
    bool computed() const { return computed_; }

    // Settled without counting, because the caller knows everything fits. A
    // cutoff shared between two passes has to be settled by the first, which
    // is the one handed the whole buffer.
    void drawAll()
    {
        computed_ = true;
        edgeRing_ = kDrawRings;
    }
    bool drawsEverything() const { return edgeRing_ >= kDrawRings; }

    // `place(i, &dx, &dy, &dz)` answers whether entity `i` would be drawn at
    // all and where it is relative to the origin; `cost(i)` how many vertices
    // it takes, at most. **The builder must pass `admit` the same position**,
    // or the two passes disagree about which ring an entity is in.
    template <class Place, class Cost>
    void compute(int count, int budget, Place place, Cost cost)
    {
        DrawRingTally tally;
        for (int i = 0; i < count; ++i) {
            double dx = 0.0;
            double dy = 0.0;
            double dz = 0.0;
            if (!place(i, &dx, &dy, &dz)) {
                continue;
            }
            tally.add(dx, dy, dz, cost(i));
        }
        settle(tally, budget);
    }

    // Narrowed to what `budget` holds, nearest ring first, from a tally the
    // caller filled itself. The builder must then `admit` exactly the entities
    // it tallied, at the same positions and the same costs.
    void settle(const DrawRingTally& tally, int budget)
    {
        computed_ = true;
        edgeRing_ = kDrawRings;
        if (tally.total() <= budget) {
            return;
        }
        int nearer = 0;
        for (int ring = 0; ring < kDrawRings; ++ring) {
            if (nearer + tally.ring(ring) > budget) {
                edgeRing_ = ring;
                edgeStart_ = budget - nearer;
                edgeLeft_ = edgeStart_;
                return;
            }
            nearer += tally.ring(ring);
        }
    }

    // Whether an entity this far away and this dear is drawn. An entity in the
    // edge ring is charged against what the edge has left, so call this once
    // per entity and only for one that will be built.
    bool admit(double dx, double dy, double dz, int cost)
    {
        if (edgeRing_ >= kDrawRings) {
            return true;
        }
        const int ring = drawRing(dx, dy, dz);
        if (ring != edgeRing_) {
            return ring < edgeRing_;
        }
        if (cost > edgeLeft_) {
            return false;
        }
        edgeLeft_ -= cost;
        return true;
    }

    // Back to the edge's full allowance, so a second pass over the *same*
    // entities, charging the same costs, admits exactly the same ones. The sign
    // text uses it to draw the signs whose boards were drawn, and the slime's
    // shell and the spider's eyes the mobs whose bodies were.
    void rewind() { edgeLeft_ = edgeStart_; }

private:
    int edgeRing_ = kDrawRings;
    int edgeStart_ = 0;
    int edgeLeft_ = 0;
    bool computed_ = false;
};

}  // namespace mc::render
