#include "core/render/horizon.hpp"

#include "core/render/visible_set.hpp"

#include <cmath>

namespace mc::render {

namespace {

constexpr float kScale = HorizonCuller::kBins / 4.0f;

// Slack in bins, far larger than float error and far smaller than a bin: an
// occluder gives up this much at each end, a candidate takes this much extra.
constexpr float kBinSlack = 1e-3f;

// Blocks an occluder's solid interval gives up at each end, so a ray that only
// grazes the top of a hill is not counted as blocked by it.
constexpr float kHeightSlack = 0.05f;

constexpr int kSectionSize = 16;

int floorInt(float v)
{
    const int i = static_cast<int>(v);
    return static_cast<float>(i) > v ? i - 1 : i;
}

int ceilInt(float v)
{
    const int i = static_cast<int>(v);
    return static_cast<float>(i) < v ? i + 1 : i;
}

// A monotone stand-in for atan2 that needs one divide: 0 along +x, 1 along +z,
// 2 along -x, 3 along -z. Opposite directions differ by exactly 2, which is what
// lets a footprint's span be unwrapped without knowing any real angle.
// The caller guarantees the point is not the origin.
float pseudoAngle(float x, float z)
{
    const float p = z / (std::fabs(x) + std::fabs(z));
    if (x < 0.0f) {
        return 2.0f - p;
    }
    return z < 0.0f ? 4.0f + p : p;
}

// Bounds on sqrt(a*a + b*b) for a, b >= 0, with no square root. Below: the
// tangent at a == b, and the larger of the two. Above: the chord from b == 0 to
// a == b, which lies over a convex curve. Each is within 8 % of the truth.
float distLower(float a, float b)
{
    const float hi = a > b ? a : b;
    const float lo = a > b ? b : a;
    const float tangent = 0.70710678f * (hi + lo);
    return tangent > hi ? tangent : hi;
}

float distUpper(float a, float b)
{
    const float hi = a > b ? a : b;
    const float lo = a > b ? b : a;
    return hi + 0.4143f * lo;
}

}  // namespace

bool HorizonCuller::footprint(i32 dx, i32 dz, ColumnInfo* out) const
{
    const float x0 = static_cast<float>(dx * kSectionSize) - eyeX_;
    const float x1 = x0 + static_cast<float>(kSectionSize);
    const float z0 = static_cast<float>(dz * kSectionSize) - eyeZ_;
    const float z1 = z0 + static_cast<float>(kSectionSize);

    // The eye is in the column or on its edge: it has no bounded angular span,
    // and a camera standing in it is not looking *past* it anyway.
    if (x0 <= 0.0f && x1 >= 0.0f && z0 <= 0.0f && z1 >= 0.0f) {
        return false;
    }

    const float a0 = pseudoAngle(x0, z0);
    float lo = a0;
    float hi = a0;
    const float cornersX[3] = {x1, x1, x0};
    const float cornersZ[3] = {z0, z1, z1};
    for (int i = 0; i < 3; ++i) {
        float a = pseudoAngle(cornersX[i], cornersZ[i]);
        const float d = a - a0;
        if (d > 2.0f) {
            a -= 4.0f;
        } else if (d < -2.0f) {
            a += 4.0f;
        }
        lo = a < lo ? a : lo;
        hi = a > hi ? a : hi;
    }

    // A rectangle the origin is outside of subtends less than half a turn. If
    // rounding says otherwise, it is a sliver on the edge of that case.
    if (hi - lo >= 1.99f) {
        return false;
    }

    const float nearX = x0 > 0.0f ? x0 : (x1 < 0.0f ? -x1 : 0.0f);
    const float nearZ = z0 > 0.0f ? z0 : (z1 < 0.0f ? -z1 : 0.0f);
    const float ax0 = std::fabs(x0), ax1 = std::fabs(x1);
    const float az0 = std::fabs(z0), az1 = std::fabs(z1);
    out->nearDist = distLower(nearX, nearZ);
    out->farDist = distUpper(ax0 > ax1 ? ax0 : ax1, az0 > az1 ? az0 : az1);
    out->angleMin = lo * kScale;
    out->angleMax = hi * kScale;
    return true;
}

void HorizonCuller::build(const SectionField& field, i32 cameraChunkX, i32 cameraChunkZ,
                          const Vec3& eye)
{
    active_ = false;
    if (field.edge() == 0) {
        return;
    }

    eyeX_ = eye.x;
    eyeY_ = eye.y;
    eyeZ_ = eye.z;
    cameraChunkX_ = cameraChunkX;
    cameraChunkZ_ = cameraChunkZ;

    // A stamp rather than a clear, as in the walk: the cache is one entry per
    // column of the render distance and is read once per section.
    const usize cellCount = static_cast<usize>(field.cellCount());
    if (columns_.size() != cellCount || stamp_ == 0xFFFFFFFFu) {
        columns_.assign(cellCount, ColumnInfo{});
        stamp_ = 0;
    }
    ++stamp_;

    for (i32& head : binHead_) {
        head = -1;
    }
    entries_.clear();
    occluderColumns_ = 0;
    minFarDist_ = 3.0e38f;

    const int radius = field.radius();
    for (i32 dz = -radius; dz <= radius; ++dz) {
        for (i32 dx = -radius; dx <= radius; ++dx) {
            const SectionField::ColumnRef col = field.column(cameraChunkX + dx, cameraChunkZ + dz);
            if (!col) {
                continue;
            }

            // The topmost run of sections the walk cannot see through. Not the
            // longest: for terrain the top run is the one that meets the sky.
            int top = SectionField::kSectionsY - 1;
            while (top >= 0 && col.visibility(top).mask() != 0) {
                --top;
            }
            if (top < 0) {
                continue;
            }
            int bottom = top;
            while (bottom > 0 && col.visibility(bottom - 1).mask() == 0) {
                --bottom;
            }

            ColumnInfo info;
            if (!footprint(dx, dz, &info)) {
                continue;
            }

            // Only bins the footprint spans end to end.
            const int first = ceilInt(info.angleMin + kBinSlack);
            const int last = floorInt(info.angleMax - kBinSlack) - 1;
            if (first > last) {
                continue;
            }

            Entry entry;
            entry.nearDist = info.nearDist;
            entry.farDist = info.farDist;
            entry.relLo = static_cast<float>(bottom * kSectionSize) - eyeY_ + kHeightSlack;
            entry.relHi = static_cast<float>((top + 1) * kSectionSize) - eyeY_ - kHeightSlack;

            for (int bin = first; bin <= last; ++bin) {
                const int slot = bin & (kBins - 1);
                entry.next = binHead_[slot];
                binHead_[slot] = static_cast<i32>(entries_.size());
                entries_.push_back(entry);
            }
            ++occluderColumns_;
            minFarDist_ = entry.farDist < minFarDist_ ? entry.farDist : minFarDist_;
        }
    }

    active_ = true;
}

bool HorizonCuller::hides(i32 chunkX, int sectionY, i32 chunkZ, int cell)
{
    if (!active_ || cell < 0 || static_cast<usize>(cell) >= columns_.size()) {
        return false;
    }

    ColumnInfo& info = columns_[static_cast<usize>(cell)];
    if (info.stamp != stamp_) {
        info.stamp = stamp_;
        info.usable = footprint(chunkX - cameraChunkX_, chunkZ - cameraChunkZ_, &info);
    }

    // Nothing ends before this column starts: nothing is in front of it.
    if (!info.usable || info.nearDist < minFarDist_) {
        return false;
    }

    // The slopes of every line from the eye into this section. A point at
    // height e above the eye and horizontal distance d is on the slope e / d,
    // and the extremes are at the near or far end of the footprint depending on
    // which side of the eye the point is.
    const float eLo = static_cast<float>(sectionY * kSectionSize) - eyeY_;
    const float eHi = eLo + static_cast<float>(kSectionSize);
    const float sMin = eLo >= 0.0f ? eLo / info.farDist : eLo / info.nearDist;
    const float sMax = eHi >= 0.0f ? eHi / info.nearDist : eHi / info.farDist;

    const int first = floorInt(info.angleMin - kBinSlack);
    const int last = floorInt(info.angleMax + kBinSlack);

    for (int bin = first; bin <= last; ++bin) {
        bool covered = false;

        for (i32 i = binHead_[bin & (kBins - 1)]; i >= 0; i = entries_[static_cast<usize>(i)].next) {
            const Entry& e = entries_[static_cast<usize>(i)];

            // Behind the occluder on every line, not just most of them.
            if (e.farDist > info.nearDist) {
                continue;
            }

            // The line's height at both ends of the occluder's footprint, for
            // both extreme slopes. Height is linear in distance and in slope, so
            // the corners of that box bound everything inside it.
            const float a = sMin * e.nearDist;
            const float b = sMin * e.farDist;
            const float c = sMax * e.nearDist;
            const float d = sMax * e.farDist;
            if (a >= e.relLo && a <= e.relHi && b >= e.relLo && b <= e.relHi
                && c >= e.relLo && c <= e.relHi && d >= e.relLo && d <= e.relHi) {
                covered = true;
                break;
            }
        }

        if (!covered) {
            return false;
        }
    }

    return true;
}

}  // namespace mc::render
