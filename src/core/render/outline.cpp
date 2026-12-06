// The selection outline's geometry. See outline.hpp for why there are two
// builders and which console uses which.

#include "core/render/outline.hpp"

namespace mc::render {
namespace {

// The original's expansion, then everything relative to the origin. The
// subtraction is the last thing done in double.
struct Corners {
    double x0, y0, z0, x1, y1, z1;
};

Corners expanded(const AABB& box, double originX, double originY, double originZ)
{
    return Corners{
        box.minX - kOutlineExpand - originX, box.minY - kOutlineExpand - originY,
        box.minZ - kOutlineExpand - originZ, box.maxX + kOutlineExpand - originX,
        box.maxY + kOutlineExpand - originY, box.maxZ + kOutlineExpand - originZ,
    };
}

void emitPoint(double x, double y, double z, OutlineVertex* out)
{
    out->x = float(x);
    out->y = float(y);
    out->z = float(z);
}

// One axis-aligned box, as six quads wound counter-clockwise when seen from
// outside -- the winding the renderer culls against.
int emitBox(double minX, double minY, double minZ, double maxX, double maxY, double maxZ,
            OutlineVertex* out)
{
    const float x0 = float(minX);
    const float y0 = float(minY);
    const float z0 = float(minZ);
    const float x1 = float(maxX);
    const float y1 = float(maxY);
    const float z1 = float(maxZ);

    // Each face as two triangles. Written out rather than indexed: 432
    // vertices a frame is nothing, and an index buffer would be a second
    // allocation and a second upload for no gain.
    const float faces[6][4][3] = {
        {{x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}},  // -Y
        {{x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}},  // +Y
        {{x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}},  // -Z
        {{x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}},  // +Z
        {{x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}},  // -X
        {{x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}},  // +X
    };

    int n = 0;
    for (const auto& face : faces) {
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (const int i : order) {
            out[n].x = face[i][0];
            out[n].y = face[i][1];
            out[n].z = face[i][2];
            ++n;
        }
    }
    return n;
}

}  // namespace

int buildOutlineLines(const AABB& box, double originX, double originY, double originZ,
                      OutlineVertex* out, int max)
{
    if (out == nullptr || max < kOutlineLineVertexCount) {
        return 0;
    }

    const Corners c = expanded(box, originX, originY, originZ);
    const double xs[2] = {c.x0, c.x1};
    const double ys[2] = {c.y0, c.y1};
    const double zs[2] = {c.z0, c.z1};

    int n = 0;

    // The four edges running along X, at each combination of the y and z faces.
    for (const double y : ys) {
        for (const double z : zs) {
            emitPoint(c.x0, y, z, out + n++);
            emitPoint(c.x1, y, z, out + n++);
        }
    }

    // The four along Y.
    for (const double x : xs) {
        for (const double z : zs) {
            emitPoint(x, c.y0, z, out + n++);
            emitPoint(x, c.y1, z, out + n++);
        }
    }

    // And the four along Z.
    for (const double x : xs) {
        for (const double y : ys) {
            emitPoint(x, y, c.z0, out + n++);
            emitPoint(x, y, c.z1, out + n++);
        }
    }

    return n;
}

int buildOutline(const AABB& box, double originX, double originY, double originZ,
                 OutlineVertex* out, int max)
{
    if (out == nullptr || max < kOutlineVertexCount) {
        return 0;
    }

    const Corners c = expanded(box, originX, originY, originZ);
    const double t = kOutlineHalfThickness;

    int n = 0;

    // The four edges running along X, at each combination of the y and z faces.
    const double ys[2] = {c.y0, c.y1};
    const double zs[2] = {c.z0, c.z1};
    for (const double y : ys) {
        for (const double z : zs) {
            n += emitBox(c.x0 - t, y - t, z - t, c.x1 + t, y + t, z + t, out + n);
        }
    }

    // The four along Y.
    const double xs[2] = {c.x0, c.x1};
    for (const double x : xs) {
        for (const double z : zs) {
            n += emitBox(x - t, c.y0 - t, z - t, x + t, c.y1 + t, z + t, out + n);
        }
    }

    // And the four along Z.
    for (const double x : xs) {
        for (const double y : ys) {
            n += emitBox(x - t, y - t, c.z0 - t, x + t, y + t, c.z1 + t, out + n);
        }
    }

    return n;
}

}  // namespace mc::render
