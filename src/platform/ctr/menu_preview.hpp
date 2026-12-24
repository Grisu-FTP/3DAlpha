#pragma once

// **The bottom screen of the main menu's Skins, Texture Pack and World
// screens**: a row of players wearing the listed skins, a little scene in the
// pack under the cursor, and a turning diorama of the world under it.
//
// **This is the one place the bottom screen is a GPU target.** Everywhere else
// it is libctru's console with pixels written into it -- see
// core/gui/paint.hpp -- and in game it still is, because the world renderer
// owns the frame and the VRAM there. On the main menu nothing else wants
// either, so while one of these three screens is up a render target is linked
// to the bottom screen and drawn in the same frame as the menu's top screen;
// leaving them deletes it and hands the framebuffer back to the console with
// `consoleInit`, which is safe to repeat (see overlay.cpp).
//
// **What is read, kept, moved and drawn is core/preview/list_preview.hpp's.** Here are the
// render target, the textures, the shader and the draws, and how much memory there is to
// keep things in. `PreviewScreen::Plain` is the target with nothing drawn into it: the
// online host's lobby wants the player list on the dirt rather than on the console's text
// grid, so the menu draws its own backdrop and rows there.

#include "core/preview/list_preview.hpp"
#include "core/util/types.hpp"
#include "platform/ctr/textures.hpp"

#include <3ds.h>
#include <citro3d.h>

namespace mc::ctr {

using preview::PreviewScreen;

class MenuPreview final : public preview::ListPreview {
public:
    MenuPreview() = default;
    ~MenuPreview() override { shutdown(); }

    // The shader, the shared buffers and the worker. False when there is no memory for
    // them, in which case the menu keeps its console.
    bool init(bool isNew3DS);
    void shutdown();

    // Links the bottom screen to a render target for one of the screens that want one, or
    // gives it back to the console for None. Outside a frame only.
    void showScreen(PreviewScreen screen);
    C3D_RenderTarget* target() const { return target_; }

    // The 3D half of the bottom screen, into `target()`. The caller has begun the frame,
    // cleared the target and drawn the backdrop, and puts citro2d's state back afterwards.
    void draw();

private:
    void* allocVertices(usize bytes) override;
    void freeVertices(void* block) override;
    void flushVertices(void* block, usize offset, usize bytes) override;
    bool storeSkinPage(int page, const u8* rgba) override;
    bool storePack(int index, const u8* rgba) override;
    bool storeAtlas(const u8* rgba) override;
    void setView(const preview::PreviewCamera& camera) override;
    void drawVertices(const void* block, u32 first, u32 count,
                      preview::PreviewSheet sheet) override;
    int extraRadius() const override;
    bool roomFor(usize bytes) const override;

    void bindPipeline();
    C3D_Tex* textureOf(preview::PreviewSheet sheet);

    bool loaded_ = false;
    bool isNew3DS_ = false;
    C3D_RenderTarget* target_ = nullptr;

    DVLB_s* dvlb_ = nullptr;
    shaderProgram_s program_{};
    C3D_AttrInfo attrs_{};
    s8 uMvp_ = -1;
    s8 uFog_ = -1;
    s8 uUnitSeams_ = -1;
    u16* indices_ = nullptr;
    // The world's own lightmap, held at noon: the diorama's vertices carry the light their
    // chunks were saved with.
    Lightmap lightmap_;
    bool lightmapReady_ = false;

    // Each is there once its `data` is.
    C3D_Tex white_{};
    C3D_Tex skinSheet_{};
    C3D_Tex packs_[kPackTextures]{};
    C3D_Tex atlas_{};
};

}  // namespace mc::ctr
