// See menu_preview.hpp.

#include "platform/ctr/menu_preview.hpp"

#include "core/mesh/vertex.hpp"
#include "core/texture/entity_skins.hpp"
#include "core/texture/tiled.hpp"
#include "platform/ctr/bottom_screen.hpp"
#include "platform/ctr/heap.hpp"

#include <detail_shader_shbin.h>

#include <cmath>
#include <cstring>

namespace mc::ctr {

namespace {

using texture::tiledOffsetFlipped;

constexpr int kBottomWidth = 320;
constexpr int kBottomHeight = 240;
constexpr int kSheetEdge = 256;

// **Read-ahead is not what more memory buys.** A world is 576 chunk reads off the card,
// and the card, not the RAM, is what a scroll outruns -- so with this much linear memory
// free a New 3DS reads one row further, and the rest goes into keeping what has already
// been read: tile meshes, and `gridLimit()` grids.
constexpr u32 kRoomyLinearBytes = 24u << 20;
// Linear memory a world's tile buffers leave for everything else; below it a
// world outside the preload window gives its buffers back first.
constexpr u32 kLinearReserveBytes = 4u << 20;

// What one frame may copy into linear memory from finished work. An atlas is a
// quarter of a megabyte, a tile buffer usually under a tenth of one.
constexpr usize kUploadBytesPerFrame = 600u * 1024u;

// The most quads one draw can index: a whole diorama tile.
constexpr int kMaxQuads = preview::kDioramaMaxTileQuads;

constexpr u32 rgbaWord(u8 r, u8 g, u8 b, u8 a)
{
    return (u32(r) << 24) | (u32(g) << 16) | (u32(b) << 8) | a;
}

// RGBA bytes into a rectangle of a linear-memory texture, in the tiled and
// flipped layout every texture here is sampled in (see core/texture/tiled.hpp).
void writeTexels(C3D_Tex* tex, const u8* rgba, int x0, int y0, int width, int height)
{
    u32* data = static_cast<u32*>(tex->data);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const usize i = (usize(y) * usize(width) + usize(x)) * 4;
            data[tiledOffsetFlipped(u32(x0 + x), u32(y0 + y), tex->width, tex->height)] =
                rgbaWord(rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]);
        }
    }
    GSPGPU_FlushDataCache(tex->data, u32(tex->width) * tex->height * 4);
}

bool makeTexture(C3D_Tex* tex, int edge)
{
    if (!C3D_TexInit(tex, u16(edge), u16(edge), GPU_RGBA8)) {
        return false;
    }
    std::memset(tex->data, 0, usize(edge) * usize(edge) * 4);
    C3D_TexSetFilter(tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    return true;
}

// A terrain atlas into a texture made for it on first use.
bool storeSheet(C3D_Tex* tex, const u8* rgba)
{
    if (tex->data == nullptr && !makeTexture(tex, kSheetEdge)) {
        *tex = C3D_Tex{};
        return false;
    }
    writeTexels(tex, rgba, 0, 0, texture::kAtlasEdge, texture::kAtlasEdge);
    return true;
}

void deleteTexture(C3D_Tex* tex)
{
    if (tex->data != nullptr) {
        C3D_TexDelete(tex);
        *tex = C3D_Tex{};
    }
}

// Whether this is a New 3DS, for `gridLimit`.
bool gRoomyHeap = false;

// How many diorama grids the heap can stand right now, measured, not fixed.
usize gridLimit(usize held)
{
    // **The menu is the one time the heap is empty**, so how many grids fit is
    // measured rather than fixed. No world is loaded, and the renderer's VBO
    // pool is a cap and not a reservation -- it holds nothing until sections
    // mesh, and it is sized in `Renderer::init` and again after
    // `Menu::shutdown` has given all of this back, so nothing the menu keeps
    // comes out of the render distance.
    //
    // `heapFreeBytes` cannot see fragmentation, so like every other reader it
    // is halved before it is spent. The floor is what the previous fixed limit
    // was, for a console that reports almost nothing free; the ceiling is well
    // past any plausible world list, and is there so a bad reading cannot turn
    // into an unbounded cache.
    constexpr usize kHeapReserve = 6u << 20;
    const usize floor = gRoomyHeap ? usize(5) : usize(3);
    const usize spare = heapFreeBytes() / 2;
    const usize room =
        spare > kHeapReserve ? (spare - kHeapReserve) / preview::kDioramaGridBytes : usize(0);
    // What is held already is heap that has been handed out, so the two add.
    usize limit = held + room;
    if (limit < floor) {
        limit = floor;
    }
    constexpr usize kCeiling = 24;
    return limit > kCeiling ? kCeiling : limit;
}

}  // namespace

bool MenuPreview::init(bool isNew3DS)
{
    shutdown();
    isNew3DS_ = isNew3DS;
    gRoomyHeap = isNew3DS;

    const void* shbin = detail_shader_shbin;
    dvlb_ = DVLB_ParseFile(reinterpret_cast<u32*>(const_cast<void*>(shbin)),
                           u32(detail_shader_shbin_size));
    if (dvlb_ == nullptr) {
        return false;
    }
    shaderProgramInit(&program_);
    shaderProgramSetVsh(&program_, &dvlb_->DVLE[0]);
    uMvp_ = shaderInstanceGetUniformLocation(program_.vertexShader, "mvp");
    uFog_ = shaderInstanceGetUniformLocation(program_.vertexShader, "fogparam");
    uUnitSeams_ = shaderInstanceGetUniformLocation(program_.vertexShader, "unitseams");

    // mesh::DetailVertex, 16 bytes -- the loaders Renderer::buildPipeline
    // installs for the same shader, in the same order.
    AttrInfo_Init(&attrs_);
    AttrInfo_AddLoader(&attrs_, 0, GPU_SHORT, 4);
    AttrInfo_AddLoader(&attrs_, 1, GPU_SHORT, 2);
    AttrInfo_AddLoader(&attrs_, 2, GPU_UNSIGNED_BYTE, 4);

    loaded_ = true;  // from here on shutdown() has something to free

    indices_ = static_cast<u16*>(linearAlloc(usize(kMaxQuads) * 6 * sizeof(u16)));
    if (indices_ == nullptr) {
        shutdown();
        return false;
    }
    for (int q = 0; q < kMaxQuads; ++q) {
        const u16 base = u16(q * 4);
        u16* t = &indices_[q * 6];
        t[0] = base;
        t[1] = u16(base + 1);
        t[2] = u16(base + 2);
        t[3] = base;
        t[4] = u16(base + 2);
        t[5] = u16(base + 3);
    }
    GSPGPU_FlushDataCache(indices_, u32(usize(kMaxQuads) * 6 * sizeof(u16)));

    // Noon: the diorama is never at night, so this is written once.
    if (!lightmap_.init()) {
        shutdown();
        return false;
    }
    lightmapReady_ = true;
    lightmap_.setSkyDarken(0);

    if (!makeTexture(&white_, 8) || !makeTexture(&skinSheet_, kSheetEdge)) {
        shutdown();
        return false;
    }
    std::memset(white_.data, 0xFF, 8 * 8 * 4);
    GSPGPU_FlushDataCache(white_.data, 8 * 8 * 4);

    // Core 2 on a New 3DS, the bottom priority on an Old one: either way the reader runs in
    // what the menu leaves while it waits on VBlank.
    Config config;
    config.skinsDrawn = 3;
    config.uploadBytesPerFrame = kUploadBytesPerFrame;
    config.gridLimit = &gridLimit;
    if (!begin(config)) {
        shutdown();
        return false;
    }
    return true;
}

void MenuPreview::shutdown()
{
    end();
    if (target_ != nullptr) {
        showScreen(PreviewScreen::None);
    }
    if (!loaded_) {
        return;
    }
    for (C3D_Tex& pack : packs_) {
        deleteTexture(&pack);
    }
    deleteTexture(&atlas_);
    deleteTexture(&skinSheet_);
    deleteTexture(&white_);
    if (lightmapReady_) {
        lightmap_.shutdown();
        lightmapReady_ = false;
    }
    if (indices_ != nullptr) {
        linearFree(indices_);
        indices_ = nullptr;
    }
    // The program is the caller's to park before C2D_Fini -- see Menu::shutdown -- and it
    // is only freed after that park has happened, because citro3d dereferences the last
    // program bound.
    shaderProgramFree(&program_);
    if (dvlb_ != nullptr) {
        DVLB_Free(dvlb_);
        dvlb_ = nullptr;
    }
    loaded_ = false;
}

void MenuPreview::showScreen(PreviewScreen screen)
{
    if (!ready()) {
        screen = PreviewScreen::None;
    }
    if (screen == PreviewScreen::None) {
        if (target_ != nullptr) {
            C3D_RenderTargetSetOutput(nullptr, GFX_BOTTOM, GFX_LEFT, 0);
            C3D_RenderTargetDelete(target_);
            target_ = nullptr;
            bottom::setGpuOwned(false);
            // The console's framebuffer, cached at consoleInit, is the one the
            // screen shows again -- and whatever the target last transferred
            // into it is cleared by the re-init.
            bottom::initConsole();
        }
    } else if (target_ == nullptr) {
        target_ = C3D_RenderTargetCreate(kBottomHeight, kBottomWidth, GPU_RB_RGBA8,
                                         GPU_RB_DEPTH16);
        if (target_ == nullptr) {
            screen = PreviewScreen::None;
        } else {
            // Nothing the console prints is copied over the GPU's picture
            // while this target owns the screen. See bottom_screen.hpp.
            bottom::setGpuOwned(true);
            // **The output format has to be the framebuffer's, and citro3d
            // does not look it up.** It hands these flags to GX_DisplayTransfer
            // as they are, and an OUT_FORMAT of 0 is RGBA8 -- four bytes a
            // pixel into the console's two-byte RGB565 framebuffer, which
            // garbles the picture and runs off the end of the buffer into
            // whatever linear memory follows it, textures included. citro2d's
            // own screen target passes OUT_FORMAT(RGB8) for the top screen for
            // the same reason. The GSP and GX format enums share numbering.
            C3D_RenderTargetSetOutput(
                target_, GFX_BOTTOM, GFX_LEFT,
                GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO)
                    | GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8)
                    | GX_TRANSFER_OUT_FORMAT(gfxGetScreenFormat(GFX_BOTTOM)));
        }
    }
    setScreen(screen);
}

void* MenuPreview::allocVertices(usize bytes)
{
    return linearAlloc(bytes);
}

void MenuPreview::freeVertices(void* block)
{
    linearFree(block);
}

void MenuPreview::flushVertices(void* block, usize offset, usize bytes)
{
    GSPGPU_FlushDataCache(static_cast<u8*>(block) + offset, u32(bytes));
}

bool MenuPreview::storeSkinPage(int page, const u8* rgba)
{
    writeTexels(&skinSheet_, rgba, (page % 4) * texture::kSkinPageWidth,
                (page / 4) * texture::kSkinPageHeight, texture::kSkinPageWidth,
                texture::kSkinPageHeight);
    return true;
}

bool MenuPreview::storePack(int index, const u8* rgba)
{
    return storeSheet(&packs_[index], rgba);
}

bool MenuPreview::storeAtlas(const u8* rgba)
{
    return storeSheet(&atlas_, rgba);
}

int MenuPreview::extraRadius() const
{
    return isNew3DS_ && linearSpaceFree() > kRoomyLinearBytes ? 1 : 0;
}

bool MenuPreview::roomFor(usize bytes) const
{
    return linearSpaceFree() >= bytes + kLinearReserveBytes;
}

void MenuPreview::bindPipeline()
{
    C3D_BindProgram(&program_);
    C3D_SetAttrInfo(&attrs_);

    C3D_CullFace(GPU_CULL_NONE);
    // The world renderer's convention: cleared to 0, nearer is larger.
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    C3D_DepthMap(true, -1.0f, 0.0f);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    // Leaves and glass are cut-outs, as they are in the world.
    C3D_AlphaTest(true, GPU_GREATER, 0x7F);

    // The world renderer's first two stages, and no fog: texture times vertex
    // colour, then times the lightmap at the (block, sky) texel the shader
    // unpacked from the vertex's light byte. The diorama carries the world's
    // stored light in that byte; everything else here is 0xFF, which is the
    // lightmap's fully lit corner.
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
    C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_TEXTURE0, GPU_TEXTURE0);
    C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
    C3D_TexEnv* env1 = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env1);
    C3D_TexEnvSrc(env1, C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE1, GPU_PREVIOUS);
    C3D_TexEnvFunc(env1, C3D_RGB, GPU_MODULATE);
    C3D_TexEnvSrc(env1, C3D_Alpha, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
    C3D_TexEnvFunc(env1, C3D_Alpha, GPU_REPLACE);
    for (int stage = 2; stage < 6; ++stage) {
        C3D_TexEnvInit(C3D_GetTexEnv(stage));
    }
    lightmap_.bind(1);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uFog_, 0.0f, 0.0f, 0.0f, 0.0f);
    // Nothing here is in the entity encoding, so both seams go past the end of any
    // short. Left at zero the shader counts in 1/64 of a block and everything is
    // drawn sixteen times too big. See detail.v.pica.
    constexpr float kNoUnitSeam = 65536.0f;
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uUnitSeams_, kNoUnitSeam, kNoUnitSeam, 0.0f, 0.0f);
}

void MenuPreview::setView(const preview::PreviewCamera& camera)
{
    // An orthographic camera turned by `camera.yaw` about the vertical and tipped
    // down by `camera.pitch`, in screen pixels: x right, y down, and a depth that is
    // larger nearer the viewer. The shader has already divided positions by
    // 1024, so a mesh in other units is scaled back here.
    const float k = 1024.0f / camera.unitsPerBlock;
    const float cy = std::cos(camera.yaw);
    const float sy = std::sin(camera.yaw);
    const float cp = std::cos(camera.pitch);
    const float sp = std::sin(camera.pitch);
    const float s = camera.pixelsPerBlock;
    const float r = camera.depthRadius;

    const float ax[3] = {s * cy, 0.0f, s * sy};
    const float ay[3] = {-s * sp * sy, -s * cp, s * sp * cy};
    const float az[3] = {-cp * sy / r, sp / r, cp * cy / r};
    const auto dot = [&](const float* row) {
        return row[0] * camera.originX + row[1] * camera.originY + row[2] * camera.originZ;
    };

    C3D_Mtx screen;
    Mtx_Zeros(&screen);
    screen.r[0].x = ax[0] * k;
    screen.r[0].y = ax[1] * k;
    screen.r[0].z = ax[2] * k;
    screen.r[0].w = camera.centreX - dot(ax);
    screen.r[1].x = ay[0] * k;
    screen.r[1].y = ay[1] * k;
    screen.r[1].z = ay[2] * k;
    screen.r[1].w = camera.centreY - dot(ay);
    screen.r[3].w = 1.0f;

    C3D_Mtx projection;
    Mtx_OrthoTilt(&projection, 0.0f, float(kBottomWidth), float(kBottomHeight), 0.0f, 1.0f,
                  -1.0f, true);
    C3D_Mtx mvp;
    Mtx_Multiply(&mvp, &projection, &screen);

    // Depth by hand, into the middle half of the range so the backdrop's own
    // depth of 0 is always behind: z = -(0.5 + 0.25 * d), d in [-1, 1].
    mvp.r[2].x = -0.25f * az[0] * k;
    mvp.r[2].y = -0.25f * az[1] * k;
    mvp.r[2].z = -0.25f * az[2] * k;
    mvp.r[2].w = -0.5f + 0.25f * dot(az);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uMvp_, &mvp);
}

C3D_Tex* MenuPreview::textureOf(preview::PreviewSheet sheet)
{
    switch (sheet.which) {
    case preview::PreviewSheet::Atlas:
        return &atlas_;
    case preview::PreviewSheet::Skins:
        return &skinSheet_;
    case preview::PreviewSheet::Pack:
        return &packs_[sheet.pack];
    case preview::PreviewSheet::White:
    case preview::PreviewSheet::Given:
        break;
    }
    return &white_;
}

void MenuPreview::drawVertices(const void* block, u32 first, u32 count,
                               preview::PreviewSheet sheet)
{
    C3D_Tex* texture = textureOf(sheet);
    if (block == nullptr || count < 4 || texture->data == nullptr) {
        return;
    }
    C3D_TexBind(0, texture);
    C3D_BufInfo buffers;
    BufInfo_Init(&buffers);
    BufInfo_Add(&buffers, static_cast<const mesh::DetailVertex*>(block) + first,
                sizeof(mesh::DetailVertex), 3, 0x210);
    C3D_SetBufInfo(&buffers);
    u32 quads = count / 4;
    if (quads > u32(kMaxQuads)) {
        quads = u32(kMaxQuads);
    }
    C3D_DrawElements(GPU_TRIANGLES, int(quads * 6), C3D_UNSIGNED_SHORT, indices_);
}

void MenuPreview::draw()
{
    if (!ready() || target_ == nullptr) {
        return;
    }
    C3D_FrameDrawOn(target_);
    bindPipeline();
    drawScreen(kBottomWidth, kBottomHeight);
}

}  // namespace mc::ctr
