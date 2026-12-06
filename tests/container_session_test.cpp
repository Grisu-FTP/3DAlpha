// The open container screen: which stack a click lands on, and what it sets off.

#include "core/entity/minecart.hpp"
#include "core/item/container_session.hpp"
#include "core/item/inventory.hpp"
#include "core/item/registry.hpp"
#include "core/tick/furnace.hpp"
#include "core/tick/tick_world.hpp"
#include "core/world/tile_entity.hpp"
#include "framework.hpp"
#include "scene_world.hpp"

#include "blocks.hpp"  // generated; see tools/configure.py
#include "items.hpp"   // generated; see tools/configure.py

using namespace mc;
using mc::item::ContainerSession;
using mc::item::Inventory;
using mc::item::ItemStack;
using mc::test::SceneWorld;
using mcver::Block;
using mcver::Item;

namespace {

constexpr i32 kX = 8;
constexpr int kY = 64;
constexpr i32 kZ = 8;

// The first backpack slot's index on a screen with `own` slots of its own.
int backpack(const ContainerSession& s, int n) { return s.containerSlots() + n; }

constexpr int kHotbarSlotsForTest = item::kHotbarSlots;

}  // namespace

TEST(sticks_are_crafted_at_the_workbench_from_the_backpack)
{
    Inventory inventory;
    inventory.set(9, item::ItemId(Block::Planks), 2);
    ContainerSession s;
    s.openWorkbench(kX, kY, kZ);
    CHECK_EQ(s.containerSlots(), 10);

    // Pick the planks up, and put one in each of two stacked cells.
    s.click(nullptr, inventory, backpack(s, 0), 0);
    CHECK_EQ(int(s.cursor().count), 2);
    s.click(nullptr, inventory, 1 + 1, 1);            // cell (1, 0)
    s.click(nullptr, inventory, 1 + 1 + 3, 1);        // cell (1, 1)
    CHECK(s.cursor().empty());
    CHECK_EQ(int(s.slotAt(inventory, 0).id), int(Item::Stick));

    // Take the result: four sticks on the cursor, the grid spent.
    s.click(nullptr, inventory, 0, 0);
    CHECK_EQ(int(s.cursor().id), int(Item::Stick));
    CHECK_EQ(int(s.cursor().count), 4);
    CHECK(s.slotAt(inventory, 2).empty());
    CHECK(s.slotAt(inventory, 5).empty());
    CHECK(s.slotAt(inventory, 0).empty());
}

TEST(the_inventory_screens_armour_slots_take_only_their_own_piece)
{
    Inventory inventory;
    inventory.set(10, item::ItemId(Item::IronBoots), 1);
    ContainerSession s;
    s.openInventory();
    CHECK_EQ(s.containerSlots(), 9);

    s.click(nullptr, inventory, backpack(s, 1), 0);  // boots onto the cursor
    // Row 0 is the helmet: refused.
    CHECK(!s.click(nullptr, inventory, 5, 0).changed);
    // Row 3 is the boots, held in armour[0].
    CHECK(s.click(nullptr, inventory, 8, 0).changed);
    CHECK_EQ(int(inventory.armour[0].id), int(Item::IronBoots));
}

TEST(a_furnace_click_writes_the_tile_entity_and_a_tick_shows_after_a_pull)
{
    SceneWorld scene(0, 0);
    scene.place(kX, kY, kZ, block::BlockId(Block::Furnace), 2);
    Inventory inventory;
    inventory.set(9, item::ItemId(Block::Cobblestone), 1);
    inventory.set(10, item::ItemId(Item::Coal), 1);

    ContainerSession s;
    CHECK(s.openFurnace(scene.w(), kX, kY, kZ));
    s.click(&scene.w(), inventory, backpack(s, 0), 0);
    s.click(&scene.w(), inventory, tick::kFurnaceInputSlot, 0);
    s.click(&scene.w(), inventory, backpack(s, 1), 0);
    s.click(&scene.w(), inventory, tick::kFurnaceFuelSlot, 0);

    const world::TileEntity* tile =
        world::findTileEntity(*scene.w().tileEntitiesAt(kX, kZ), kX, kY, kZ);
    CHECK(tile != nullptr);
    CHECK_EQ(int(tile->items.size()), 2);

    for (int t = 0; t < tick::kFurnaceCookTicks; ++t) {
        tick::furnaceTickAt(scene.w(), kX, kY, kZ);
    }
    CHECK(s.pull(&scene.w()));
    CHECK_EQ(int(s.slotAt(inventory, tick::kFurnaceOutputSlot).id), int(Block::Stone));
    CHECK(s.furnaceBurnScaled(14) > 0);
}

TEST(a_double_chests_second_half_starts_at_slot_twenty_seven)
{
    SceneWorld scene(0, 0);
    scene.place(kX, kY, kZ, block::BlockId(Block::Chest), 0);
    scene.place(kX + 1, kY, kZ, block::BlockId(Block::Chest), 0);
    Inventory inventory;
    inventory.set(9, item::ItemId(Block::Dirt), 5);

    ContainerSession s;
    CHECK(s.openChest(scene.w(), kX, kY, kZ));
    CHECK_EQ(s.containerSlots(), 54);
    CHECK_EQ(s.chestRows(), 6);
    s.click(&scene.w(), inventory, backpack(s, 0), 0);
    s.click(&scene.w(), inventory, 27 + 3, 0);

    const world::TileEntity* second =
        world::findTileEntity(*scene.w().tileEntitiesAt(kX + 1, kZ), kX + 1, kY, kZ);
    CHECK(second != nullptr);
    CHECK_EQ(int(second->items.size()), 1);
    CHECK_EQ(int(second->items[0].slot), 3);
    CHECK_EQ(int(second->items[0].count), 5);
}

TEST(a_screen_on_a_block_that_has_gone_reports_it)
{
    SceneWorld scene(0, 0);
    scene.place(kX, kY, kZ, block::BlockId(Block::Chest), 0);
    ContainerSession s;
    CHECK(s.openChest(scene.w(), kX, kY, kZ));
    scene.w().setBlockWithNotify(kX, kY, kZ, block::kAir);
    CHECK(!s.pull(&scene.w()));
}

TEST(closing_hands_back_the_cursor_and_the_grid)
{
    Inventory inventory;
    inventory.set(9, item::ItemId(Block::Dirt), 3);
    ContainerSession s;
    s.openWorkbench(kX, kY, kZ);
    s.click(nullptr, inventory, backpack(s, 0), 0);
    s.click(nullptr, inventory, 1, 1);  // one dirt into the grid, two on the cursor
    ItemStack dropped[10];
    CHECK_EQ(s.close(dropped, 10), 2);
    CHECK(!s.isOpen());
    CHECK_EQ(int(dropped[0].count) + int(dropped[1].count), 3);
}

// ---------------------------------------------------------------- quickMove
//
// Ours rather than a1.1.2's -- see ContainerSession::quickMove.

TEST(a_quick_move_takes_a_chest_stack_to_the_hands_last_slot_and_back)
{
    SceneWorld scene(0, 0);
    scene.place(kX, kY, kZ, block::BlockId(Block::Chest), 0);
    Inventory inventory;
    inventory.set(9, item::ItemId(Block::Dirt), 5);

    ContainerSession s;
    CHECK(s.openChest(scene.w(), kX, kY, kZ));

    // The backpack's stack goes into the chest's first slot, and the tile
    // entity is written.
    CHECK(s.quickMove(&scene.w(), inventory, backpack(s, 0)).changed);
    CHECK(inventory.at(9).empty());
    CHECK_EQ(int(s.slotAt(inventory, 0).count), 5);
    const world::TileEntity* tile =
        world::findTileEntity(*scene.w().tileEntitiesAt(kX, kZ), kX, kY, kZ);
    CHECK(tile != nullptr);
    CHECK_EQ(int(tile->items.size()), 1);

    // And back out, into the hand from its right-hand end.
    CHECK(s.quickMove(&scene.w(), inventory, 0).changed);
    CHECK(s.slotAt(inventory, 0).empty());
    CHECK_EQ(int(inventory.at(kHotbarSlotsForTest - 1).id), int(Block::Dirt));
    CHECK_EQ(int(inventory.at(kHotbarSlotsForTest - 1).count), 5);
}

TEST(a_quick_move_tops_up_what_is_there_before_it_takes_an_empty_slot)
{
    SceneWorld scene(0, 0);
    scene.place(kX, kY, kZ, block::BlockId(Block::Chest), 0);
    Inventory inventory;
    inventory.set(0, item::ItemId(Block::Dirt), 60);
    inventory.set(9, item::ItemId(Block::Dirt), 10);

    ContainerSession s;
    CHECK(s.openChest(scene.w(), kX, kY, kZ));
    CHECK(s.quickMove(&scene.w(), inventory, backpack(s, 0)).changed);
    CHECK(s.quickMove(&scene.w(), inventory, 0).changed);

    CHECK_EQ(int(inventory.at(0).count), 64);
    CHECK_EQ(int(inventory.at(kHotbarSlotsForTest - 1).count), 6);
    CHECK(inventory.at(9).empty());
}

TEST(a_quick_move_on_a_workbench_fills_the_grid_and_the_inventory_grid_is_left_alone)
{
    Inventory inventory;
    inventory.set(9, item::ItemId(Block::Cobblestone), 10);

    item::ItemId helmet = 0;
    for (item::ItemId id = 1; id < item::ItemId(mcver::kItemTableSize); ++id) {
        if (item::def(id).known && item::def(id).armour == 0) {
            helmet = id;
            break;
        }
    }
    CHECK(helmet != 0);
    inventory.set(10, helmet, 1);

    ContainerSession plain;
    plain.openInventory();
    // The inventory's own 2x2 is not a target: the stack crosses to the hotbar.
    CHECK(plain.quickMove(nullptr, inventory, backpack(plain, 0)).changed);
    CHECK(inventory.at(9).empty());
    for (int i = 1; i <= 4; ++i) {
        CHECK(plain.slotAt(inventory, i).empty());
    }
    inventory.set(9, item::ItemId(Block::Cobblestone), 10);
    for (int i = 0; i < 9; ++i) {
        inventory.main[i] = item::ItemStack{};
    }

    ContainerSession s;
    s.openWorkbench(kX, kY, kZ);

    // Backpack into the crafting grid's first cell (slot 0 is the result)...
    CHECK(s.quickMove(nullptr, inventory, backpack(s, 0)).changed);
    CHECK(inventory.at(9).empty());
    CHECK_EQ(int(s.slotAt(inventory, 1).count), 10);
    // ...and back out of it, to the backpack's first slot.
    CHECK(s.quickMove(nullptr, inventory, 1).changed);
    CHECK(s.slotAt(inventory, 1).empty());
    CHECK_EQ(int(inventory.at(9).count), 10);

    // A helmet goes on the head rather than into the grid.
    s.openInventory();
    CHECK(s.quickMove(nullptr, inventory, backpack(s, 1)).changed);
    CHECK(inventory.at(10).empty());
    CHECK_EQ(int(inventory.armour[item::kArmourSlots - 1].id), int(helmet));
}

TEST(a_quick_move_on_the_result_crafts_as_many_as_there_are_ingredients_for)
{
    Inventory inventory;
    inventory.set(9, item::ItemId(Block::Planks), 3);
    inventory.set(10, item::ItemId(Block::Planks), 3);
    ContainerSession s;
    s.openWorkbench(kX, kY, kZ);

    s.click(nullptr, inventory, backpack(s, 0), 0);
    s.click(nullptr, inventory, 1 + 1, 0);        // cell (1, 0)
    s.click(nullptr, inventory, backpack(s, 1), 0);
    s.click(nullptr, inventory, 1 + 1 + 3, 0);    // cell (1, 1)
    CHECK_EQ(int(s.slotAt(inventory, 0).id), int(Item::Stick));

    CHECK(s.quickMove(nullptr, inventory, 0).changed);
    CHECK_EQ(int(inventory.at(kHotbarSlotsForTest - 1).id), int(Item::Stick));
    CHECK_EQ(int(inventory.at(kHotbarSlotsForTest - 1).count), 12);
    CHECK(s.slotAt(inventory, 0).empty());
    CHECK(s.slotAt(inventory, 2).empty());
    CHECK(s.slotAt(inventory, 5).empty());
    CHECK(s.cursor().empty());
}

TEST(a_quick_move_into_a_furnace_puts_fuel_on_the_fire_and_ore_in_the_top)
{
    SceneWorld scene(0, 0);
    scene.place(kX, kY, kZ, block::BlockId(Block::Furnace), 2);
    Inventory inventory;
    inventory.set(9, item::ItemId(Item::Coal), 3);
    inventory.set(10, item::ItemId(Block::Cobblestone), 4);

    ContainerSession s;
    CHECK(s.openFurnace(scene.w(), kX, kY, kZ));
    CHECK(s.quickMove(&scene.w(), inventory, backpack(s, 0)).changed);
    CHECK(s.quickMove(&scene.w(), inventory, backpack(s, 1)).changed);
    CHECK_EQ(int(s.slotAt(inventory, tick::kFurnaceFuelSlot).id), int(Item::Coal));
    CHECK_EQ(int(s.slotAt(inventory, tick::kFurnaceInputSlot).id), int(Block::Cobblestone));
    CHECK_EQ(int(s.slotAt(inventory, tick::kFurnaceInputSlot).count), 4);
}

// ---------------------------------------------------------------------------
// A chest minecart, which is a chest whose 27 slots are an entity's
// ---------------------------------------------------------------------------

// `player.displayGUIChest(minecart)` opens `GuiChest` on the cart itself --
// `EntityMinecart` implements `IInventory` -- so the screen, the click rules and the row
// count are a chest's exactly and only the storage differs.
TEST(a_chest_cart_opens_a_chests_screen_on_the_carts_own_slots)
{
    SceneWorld scene(0, 0);
    entity::MinecartSystem carts(1234);
    scene.place(kX, kY, kZ, block::BlockId(Block::Rail), 0);
    CHECK(carts.place(scene.w(), kX, kY, kZ, entity::MinecartType::Chest));
    const u32 cart = carts[0].id;

    Inventory inventory;
    inventory.set(9, item::ItemId(Block::Stone), 20);

    ContainerSession s;
    CHECK(s.openMinecartChest(carts, cart));
    CHECK(s.kind() == item::ScreenKind::MinecartChest);
    CHECK_EQ(s.containerSlots(), entity::kMinecartChestSlots);
    CHECK_EQ(s.chestRows(), 3);
    CHECK_EQ(s.minecartChest(), cart);

    // Twenty stone out of the backpack and into the cart's first slot.
    s.click(nullptr, inventory, backpack(s, 0), 0);
    CHECK_EQ(int(s.cursor().count), 20);
    s.click(nullptr, inventory, 0, 0);
    CHECK(s.cursor().empty());

    // **It reached the cart, not just the screen's copy.** This is the whole
    // of what `push` is for: the stacks the screen edits are a copy, and a
    // click writes them back through the pool.
    const item::ItemStack* slots = carts.chestSlots(cart);
    CHECK(slots != nullptr);
    CHECK_EQ(int(slots[0].id), int(Block::Stone));
    CHECK_EQ(int(slots[0].count), 20);

    // And a fresh screen on the same cart sees it.
    ContainerSession again;
    CHECK(again.openMinecartChest(carts, cart));
    CHECK_EQ(int(again.slotAt(inventory, 0).count), 20);
}

// A cart that is not a chest cart, and an id nothing carries, both refuse --
// and refusing is what the caller turns into "no screen opened".
TEST(only_a_chest_cart_opens_a_screen)
{
    SceneWorld scene(0, 0);
    entity::MinecartSystem carts(1234);
    scene.place(kX, kY, kZ, block::BlockId(Block::Rail), 0);
    CHECK(carts.place(scene.w(), kX, kY, kZ, entity::MinecartType::Furnace));

    ContainerSession s;
    CHECK(!s.openMinecartChest(carts, carts[0].id));
    CHECK(!s.openMinecartChest(carts, 4242));
    CHECK(!s.isOpen());
}

// **The screen closes when the cart goes**, which is the same answer a chest
// gives for a block blown up under it: every stack taken out of a container
// that is no longer there would be a copy.
TEST(a_chest_carts_screen_closes_when_the_cart_is_gone)
{
    SceneWorld scene(0, 0);
    entity::MinecartSystem carts(1234);
    scene.place(kX, kY, kZ, block::BlockId(Block::Rail), 0);
    CHECK(carts.place(scene.w(), kX, kY, kZ, entity::MinecartType::Chest));
    const u32 cart = carts[0].id;

    ContainerSession s;
    CHECK(s.openMinecartChest(carts, cart));
    CHECK(s.pull(nullptr));

    // Five bare-handed hits break a cart -- see tests/minecart_test.cpp.
    for (int i = 0; i < 5; ++i) {
        carts.attack(scene.w(), 0, 1);
    }
    CHECK_EQ(carts.count(), 0);
    CHECK(!s.pull(nullptr));
}

// **Drag-placing**: a slot takes the carried stack when it is empty or holds
// the same item with room, never the crafting result or a slot whose rule
// refuses it; the drag moves items out of the cursor and back, and says how
// many actually went.
TEST(a_drag_moves_items_between_the_cursor_and_the_slots_it_crosses)
{
    Inventory inventory;
    inventory.set(9, item::ItemId(Block::Cobblestone), 10);
    inventory.set(11, item::ItemId(Block::Dirt), 3);

    ContainerSession s;
    s.openInventory();
    CHECK(s.click(nullptr, inventory, backpack(s, 0), 0).changed);  // all ten up
    CHECK_EQ(int(s.cursor().count), 10);

    CHECK(s.takesOne(inventory, backpack(s, 1)));    // empty
    CHECK(!s.takesOne(inventory, backpack(s, 2)));   // dirt
    CHECK(!s.takesOne(inventory, 0));                // the crafting result
    CHECK(!s.takesOne(inventory, 5));                // the helmet slot

    const ItemStack proto = s.cursor();
    CHECK_EQ(s.adjustDrag(nullptr, inventory, backpack(s, 1), proto, 5), 5);
    CHECK_EQ(int(inventory.at(10).count), 5);
    CHECK_EQ(int(s.cursor().count), 5);

    // Back from the slot onto the cursor.
    CHECK_EQ(s.adjustDrag(nullptr, inventory, backpack(s, 1), proto, -2), -2);
    CHECK_EQ(int(inventory.at(10).count), 3);
    CHECK_EQ(int(s.cursor().count), 7);

    // No more than the cursor holds, and nothing into the dirt.
    CHECK_EQ(s.adjustDrag(nullptr, inventory, backpack(s, 3), proto, 20), 7);
    CHECK(s.cursor().empty());
    CHECK_EQ(s.adjustDrag(nullptr, inventory, backpack(s, 2), proto, 1), 0);

    // An empty cursor still accepts the drag's own item back.
    CHECK(s.accepts(inventory, backpack(s, 4), proto));
    CHECK_EQ(s.adjustDrag(nullptr, inventory, backpack(s, 3), proto, -4), -4);
    CHECK_EQ(int(s.cursor().count), 4);
}
