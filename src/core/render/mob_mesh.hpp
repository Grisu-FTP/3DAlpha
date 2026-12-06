#pragma once

// **All nine mobs as geometry** -- `hg` (ModelQuadruped) and its three
// subclasses, `kv` (ModelChicken), `ModelBiped`/`cb`/`fv` (biped, zombie, skeleton),
// `em` (creeper), `jy` (spider), `hh` (slime), and `RenderLiving` (RenderLiving) which
// poses all of them.
//
// **Six boxes, or nine, or eight.** `hg` is the shape three of the four animals
// share: a head, a body laid on its side and four legs whose length is the one
// number its constructor takes. The sheep replaces the head and the body with
// smaller ones; the cow replaces both and adds two horns and an udder; the
// chicken is not a quadruped at all and has a model of its own.
//
// **The monsters are five, seven, six, eleven and five.** A zombie and a
// skeleton are the player's seven-box biped, posed by `cb` -- which replaces
// both arms outright and is what both of them use, because `fv` extends it and
// only narrows the four limbs. A creeper is six boxes drawn out of seven built:
// `em` constructs a headwear box and a field of another original class never renders it. A spider is eleven
// and a slime is five across the two passes `gq` makes.
//
// **Two of them are not a fixed size**, and both use `RenderLiving`'s one hook,
// `preRenderCallback`, which runs between the `glScalef(-1, -1, 1)` and the
// model's own lift: the creeper's swell is `(1 + s^4 * 0.4) * wobble` on
// `s = fuse / (fuseTime - 2)`, and a slime is scaled by its size -- `hh`'s boxes
// are identical for a size-1 and a size-4. `Placement` carries a per-axis scale
// for them, and because the hook runs *before* the lift, the lift scales too:
// a swollen creeper rises off the ground rather than sinking into it.
//
// **Two of them are drawn twice.** `ns` (RenderSheep) and `gm` (RenderPig) pass
// a second model to `RenderLiving` and answer `shouldRenderPass` for it: the
// sheep's fleece is the same quadruped grown by 0.6 to 1.75 model units in
// different places, drawn from `mob/sheep_fur.png` while the sheep is unshorn,
// and the saddle is the pig's own model grown by a half, drawn from
// `mob/saddle.png` while it is saddled. So a sheared sheep and an unsaddled pig
// are one model each and the other two are two.
//
// **All seventeen pages are in one sheet**, so this is still a single draw call
// with a single bind -- see core/texture/entity_skins.hpp. That is the whole
// reason the mobs cost the frame what a boat costs it.
//
// **The spider's eyes are one part rather than a second model**, and that is a
// stated deviation. `ok` draws the whole of `jy` again from
// `mob/spider_eyes.png` and blends it at `(1 - brightness) * 0.5`; that page is
// transparent everywhere but the head, so the other ten boxes would write 240
// vertices for the alpha test to throw away. Redrawing the head alone is the
// same picture.
//
// **The blend is no longer lost** (2026-09-17). It was an alpha cut here, which
// drew the eyes fully opaque at every light level -- twice as bright as the jar
// ever draws them, and still visible in daylight where the jar's have faded to
// nothing. They are a blended pass now, with the `(1 - brightness) * 0.5` alpha
// coming out of the lightmap in the combiner. See `buildMobEyes`.
//
// **Where `RenderLiving` puts the model**, which is four transforms and an
// eighth of a block that looks like a mistake and is not. In order: translate to the
// interpolated position, turn by the body's heading, tip by the death angle, flip the
// model so +y is down, and lift it by 24 model units plus 0.0078125.
//
// The 24 is the model's own height in model units and the 0.0078125 is an
// eighth of a model unit of lift, which is what keeps the feet out of the floor.
// Composed, that is an origin and three axes -- `render::Placement` -- so
// nothing here needs a matrix library.
//
// **The head turns and the body follows.** `renderYawOffset` is the body's
// heading and chases the direction of travel; the head is drawn at
// `rotationYaw - renderYawOffset` and is clamped to 75 degrees either side by
// the entity tick, which is why an animal watching a player walk past turns its
// head first and its body after. See core/entity/mob.hpp.
//
// **The hurt flash is a tint here and an extra pass in the original.** `RenderLiving`
// draws the whole model again in `glColor4f(brightness, 0, 0, 0.4)` with the
// depth test on equal, which is a second pass with blending. A `DetailVertex`
// carries its own colour, so a hurt animal is drawn once with green and blue
// pulled down instead. The difference is that the original's red is *added*
// over the texture and this multiplies it -- a white sheep flashes pink rather
// than red -- and it costs no pass, no state change and no second bind.

#include "core/entity/mob.hpp"
#include "core/mesh/vertex.hpp"
#include "core/render/box_model.hpp"
#include "core/render/draw_budget.hpp"
#include "core/render/entity_view.hpp"
#include "core/util/types.hpp"

namespace mc::render {

// The most parts one mob can need, and **three different models reach it**: a
// sheep's six plus its fleece's six, a pig's six plus its saddle's six, and a
// spider's eleven plus its eye overlay. A biped is seven, a creeper six and a
// slime five.
inline constexpr int kMobMaxParts = 12;
inline constexpr int kMobVerticesEach = kMobMaxParts * kBoxVertices;

// **What one frame draws**, which is not what exists. a1.1.2 caps *spawning* at
// 15 animals and 200 monsters (core/entity/mob_spawn.hpp) and nothing caps a pen
// somebody bred, so past this many in range the nearest are drawn -- see
// draw_budget.hpp.
//
// **The number is the platform's, not this file's.** The builders take `max`
// and size nothing themselves; each platform's renderer picks a budget for its
// own hardware and sizes the mob buffer and the passes that follow it (shells,
// eyes, flames, shadows) with the functions below. This is the reference the
// host tests are written against. A mob costs 4.5 KiB of vertex buffer at most,
// so 128 of them are 0.6 MiB; the limit that matters is CPU and GPU time.
inline constexpr int kMobDrawBudget = 128;
constexpr int mobMaxVertices(int budget) { return budget * kMobVerticesEach; }
inline constexpr int kMobMaxVertices = mobMaxVertices(kMobDrawBudget);

// **The two models that have a blended pass, and how many parts each is drawn
// with in all**: a slime's four inside and its shell, a spider's eleven and its
// eyes. Both passes are charged the *whole* model, so they admit the animals
// the solid pass admitted; these say how many of those can be slimes or spiders.
inline constexpr int kSlimeModelParts = 5;
inline constexpr int kSpiderModelParts = 12;

// `RenderLiving`'s method for every live animal, nearest first when the buffer
// cannot hold them all. Returns how many vertices were written.
//
// **Everything except the slime's shell and the spider's eyes**, which are the
// parts a1.1.2 draws in a second, blended pass -- see `buildMobShells`. Pass
// `admitted` to keep which animals this pass drew, for those two to draw the
// same ones.
//
// a1.1.2's draw distance applies (`Entity.isInRangeToRenderDist`, a zombie to
// 64 blocks and a spider to 79) when `view` carries the eye -- see
// entity_view.hpp.
int buildMobs(const entity::MobSystem& system, double originX, double originY, double originZ,
              float partial, mesh::DetailVertex* out, int max,
              const EntityView* view = nullptr, DrawCutoff* admitted = nullptr);

// **`gq`'s render pass 0**: the slime's outer jelly, and nothing else in the
// game. It is a separate call because it is a separate *pass* -- the shell's
// texels are alpha 199 and have to be blended over the face inside it, where
// every other box in every other model is cut out by the alpha test. Drawn
// after `buildMobs` with `GL_BLEND` on, which is what a method of another original class does.
//
// **Handed `buildMobs`' `admitted`, it draws round exactly the animals that
// pass drew**, nearest first by the same cutoff, so a shell is never drawn
// around a face that was cut for want of room -- nor a face left bare while
// its shell was. With no cutoff it draws every slime the buffer holds.
int buildMobShells(const entity::MobSystem& system, double originX, double originY,
                   double originZ, float partial, mesh::DetailVertex* out, int max,
                   const EntityView* view = nullptr, const DrawCutoff* admitted = nullptr);

// One box for every slime the solid pass can admit -- they are the cheapest
// model, so more of them fit than the budget's count of animals.
constexpr int mobShellMaxVertices(int budget)
{
    return mobMaxVertices(budget) / (kSlimeModelParts * kBoxVertices) * kBoxVertices;
}
inline constexpr int kMobShellMaxVertices = mobShellMaxVertices(kMobDrawBudget);

// **`ok`'s render pass 0**: the spider's head, redrawn from
// `mob/spider_eyes.png` and blended at `(1 - brightness) * 0.5`. Read out of the
// class file rather than described: `glEnable(GL_BLEND)`,
// `glDisable(GL_ALPHA_TEST)`, `glBlendFunc(SRC_ALPHA, ONE_MINUS_SRC_ALPHA)` and
// a white colour whose alpha is half of one minus the brightness.
//
// **The alpha is computed by the combiner, not by this builder**, and that is
// what makes it exact rather than a per-draw approximation: the lightmap texture
// is monochrome `lightBrightness(effectiveLightLevel(sky, block, subtracted))`
// (see ctr/textures.cpp), which is precisely what `Entity.getBrightness` returns
// -- so `1 - lightmap.r` is that spider's own brightness term, sampled at the
// light coordinate its own vertices already carry. Every spider on screen gets
// its own value out of one draw call. See `Renderer::drawMobs`.
//
// `admitted` as for `buildMobShells`.
int buildMobEyes(const entity::MobSystem& system, double originX, double originY,
                 double originZ, float partial, mesh::DetailVertex* out, int max,
                 const EntityView* view = nullptr, const DrawCutoff* admitted = nullptr);

// One box for every spider the solid pass can admit.
constexpr int mobEyeMaxVertices(int budget)
{
    return mobMaxVertices(budget) / (kSpiderModelParts * kBoxVertices) * kBoxVertices;
}
inline constexpr int kMobEyeMaxVertices = mobEyeMaxVertices(kMobDrawBudget);

// One animal's parts, posed, for the test suite -- the interesting half is the
// pose and it is a pure function of the mob. `skins` takes one page per part.
// Returns the number of parts written, at most `kMobMaxParts`.
int poseMob(const entity::Mob& mob, float partial, ModelPart* parts,
            texture::EntitySkin* skins, int max);

// The origin and axes `RenderLiving` composes for this mob -- see the header.
Placement placeMob(const entity::Mob& mob, double originX, double originY, double originZ,
                   float partial);

}  // namespace mc::render
