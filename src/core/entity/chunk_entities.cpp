// a1.1.2's chunk `Entities` compounds <-> this port's entity pools. The layout
// and the reasons for every default are in chunk_entities.hpp.
#include "core/entity/chunk_entities.hpp"

#include "core/entity/mob_spawner.hpp"
#include "core/item/item_stack.hpp"
#include "core/item/registry.hpp"
#include "core/nbt/nbt.hpp"
#include "core/nbt/writer.hpp"
#include "core/util/math_helper.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>

namespace mc::entity {
namespace {

using nbt::TagType;

// Entity.air's starting value, which nothing but `EntityLiving` ever moves.
constexpr i16 kEntityAir = 300;
// `EntityLiving`'s method reads `Health` and, when the tag is absent, sets 10.
constexpr i16 kMissingHealth = 10;
// Further than any world this port can generate; a coordinate past it is a
// damaged file, not a place.
constexpr double kMaxCoordinate = 32000000.0;

// **Everything any of the jar's readers looks at**, gathered in one pass over
// the compound. A tag the jar reads with the wrong type would throw in
// `NBTTagCompound`'s getters, so it marks the record `bad` -- kept, not claimed.
}  // namespace

struct ChunkEntityFields {
    std::string_view id;
    bool hasPos = false;
    double pos[3] = {};
    double motion[3] = {};
    float rotation[2] = {};
    float fallDistance = 0.0f;
    i16 fire = 0;
    i16 air = kEntityAir;
    bool onGround = false;

    bool hasHealth = false;
    i16 health = 0;
    i16 hurtTime = 0, deathTime = 0, attackTime = 0;
    i32 size = 0;
    bool saddle = false, sheared = false;

    i16 xTile = 0, yTile = 0, zTile = 0;
    i8 inTile = 0, shake = 0, inGround = 0;

    i16 age = 0;
    bool hasItem = false;
    i16 itemId = 0;
    i8 itemCount = 0;
    i16 itemDamage = 0;

    i8 dir = 0;
    bool hasMotive = false;
    std::string_view motive;
    i32 tileX = 0, tileY = 0, tileZ = 0;

    i8 fuse = 0;
    i8 tile = 0;

    i32 type = 0;
    double pushX = 0.0, pushZ = 0.0;
    i16 fuel = 0;
    item::ItemStack slots[kMinecartChestSlots];

    bool bad = false;
};

namespace {

using Parsed = ChunkEntityFields;

// Reads a list of up to `n` numbers into `out`, consuming the whole list
// whatever it holds. A list of the wrong element type is `bad`.
template <class T>
bool readNumbers(nbt::Reader& r, TagType want, T* out, int n, Parsed* p)
{
    TagType element;
    i32 count = 0;
    if (!r.enterList(&element, &count)) return false;
    if (count != 0 && element != want) {
        p->bad = true;
        for (i32 i = 0; i < count; ++i) {
            if (!r.skipValue(element)) return false;
        }
        return r.ok();
    }
    // `NBTTagList.tagAt` past the end throws; a short list is as bad as a
    // mistyped one.
    if (count < n) p->bad = true;
    for (i32 i = 0; i < count; ++i) {
        const T value = want == TagType::Double ? T(r.doubleValue()) : T(r.floatValue());
        if (i < n) out[i] = value;
    }
    return r.ok();
}

// `ItemStack(NBTTagCompound)`: id, Count, Damage, and nothing else read.
bool readStack(nbt::Reader& r, i16* id, i8* count, i16* damage, int* slot, Parsed* p)
{
    TagType type;
    std::string_view name;
    while (r.nextField(&type, &name)) {
        if (name == "id" && type == TagType::Short) {
            *id = r.shortValue();
        } else if (name == "Count" && type == TagType::Byte) {
            *count = r.byteValue();
        } else if (name == "Damage" && type == TagType::Short) {
            *damage = r.shortValue();
        } else if (slot != nullptr && name == "Slot" && type == TagType::Byte) {
            *slot = int(u8(r.byteValue()));
        } else {
            if (name == "id" || name == "Count" || name == "Damage"
                || (slot != nullptr && name == "Slot")) {
                p->bad = true;
            }
            if (!r.skipValue(type)) return false;
        }
    }
    return r.ok();
}

// A known tag with the wrong type: skipped, and the record is not claimed.
bool wrongType(nbt::Reader& r, TagType type, Parsed* p)
{
    p->bad = true;
    return r.skipValue(type);
}

bool parse(ConstByteSpan payload, Parsed* p)
{
    for (item::ItemStack& stack : p->slots) stack = item::ItemStack{};
    nbt::Reader r(payload);
    TagType type;
    std::string_view name;
    while (r.nextField(&type, &name)) {
        // The three lists `Entity.readFromNBT` takes apart.
        if (name == "Pos" || name == "Motion" || name == "Rotation") {
            if (type != TagType::List) {
                if (!wrongType(r, type, p)) return false;
                continue;
            }
            bool ok;
            if (name == "Pos") {
                ok = readNumbers(r, TagType::Double, p->pos, 3, p);
                p->hasPos = true;
            } else if (name == "Motion") {
                ok = readNumbers(r, TagType::Double, p->motion, 3, p);
            } else {
                ok = readNumbers(r, TagType::Float, p->rotation, 2, p);
            }
            if (!ok) return false;
            continue;
        }
        // The rest, each with the one type the jar's getter casts to.
        struct Want {
            const char* name;
            TagType type;
        };
        static constexpr Want kWants[] = {
            {"id", TagType::String},        {"FallDistance", TagType::Float},
            {"Fire", TagType::Short},       {"Air", TagType::Short},
            {"OnGround", TagType::Byte},    {"Health", TagType::Short},
            {"HurtTime", TagType::Short},   {"DeathTime", TagType::Short},
            {"AttackTime", TagType::Short}, {"Size", TagType::Int},
            {"Saddle", TagType::Byte},      {"Sheared", TagType::Byte},
            {"xTile", TagType::Short},      {"yTile", TagType::Short},
            {"zTile", TagType::Short},      {"inTile", TagType::Byte},
            {"shake", TagType::Byte},       {"inGround", TagType::Byte},
            {"Age", TagType::Short},        {"Item", TagType::Compound},
            {"Dir", TagType::Byte},         {"Motive", TagType::String},
            {"TileX", TagType::Int},        {"TileY", TagType::Int},
            {"TileZ", TagType::Int},        {"Fuse", TagType::Byte},
            {"Tile", TagType::Byte},        {"Type", TagType::Int},
            {"PushX", TagType::Double},     {"PushZ", TagType::Double},
            {"Fuel", TagType::Short},       {"Items", TagType::List},
        };
        const Want* want = nullptr;
        for (const Want& w : kWants) {
            if (name == w.name) {
                want = &w;
                break;
            }
        }
        if (want == nullptr) {
            if (!r.skipValue(type)) return false;
            continue;
        }
        if (type != want->type) {
            if (!wrongType(r, type, p)) return false;
            continue;
        }
        if (name == "id") {
            p->id = r.string();
        } else if (name == "FallDistance") {
            p->fallDistance = r.floatValue();
        } else if (name == "Fire") {
            p->fire = r.shortValue();
        } else if (name == "Air") {
            p->air = r.shortValue();
        } else if (name == "OnGround") {
            p->onGround = r.byteValue() != 0;
        } else if (name == "Health") {
            p->health = r.shortValue();
            p->hasHealth = true;
        } else if (name == "HurtTime") {
            p->hurtTime = r.shortValue();
        } else if (name == "DeathTime") {
            p->deathTime = r.shortValue();
        } else if (name == "AttackTime") {
            p->attackTime = r.shortValue();
        } else if (name == "Size") {
            p->size = r.intValue();
        } else if (name == "Saddle") {
            p->saddle = r.byteValue() != 0;
        } else if (name == "Sheared") {
            p->sheared = r.byteValue() != 0;
        } else if (name == "xTile") {
            p->xTile = r.shortValue();
        } else if (name == "yTile") {
            p->yTile = r.shortValue();
        } else if (name == "zTile") {
            p->zTile = r.shortValue();
        } else if (name == "inTile") {
            p->inTile = r.byteValue();
        } else if (name == "shake") {
            p->shake = r.byteValue();
        } else if (name == "inGround") {
            p->inGround = r.byteValue();
        } else if (name == "Age") {
            p->age = r.shortValue();
        } else if (name == "Item") {
            p->hasItem = true;
            if (!readStack(r, &p->itemId, &p->itemCount, &p->itemDamage, nullptr, p)) {
                return false;
            }
        } else if (name == "Dir") {
            p->dir = r.byteValue();
        } else if (name == "Motive") {
            p->motive = r.string();
            p->hasMotive = true;
        } else if (name == "TileX") {
            p->tileX = r.intValue();
        } else if (name == "TileY") {
            p->tileY = r.intValue();
        } else if (name == "TileZ") {
            p->tileZ = r.intValue();
        } else if (name == "Fuse") {
            p->fuse = r.byteValue();
        } else if (name == "Tile") {
            p->tile = r.byteValue();
        } else if (name == "Type") {
            p->type = r.intValue();
        } else if (name == "PushX") {
            p->pushX = r.doubleValue();
        } else if (name == "PushZ") {
            p->pushZ = r.doubleValue();
        } else if (name == "Fuel") {
            p->fuel = r.shortValue();
        } else if (name == "Items") {
            // `EntityMinecart`'s reader: each compound's `Slot & 255` indexes the
            // 27-slot array and one outside it is dropped.
            TagType element;
            i32 count = 0;
            if (!r.enterList(&element, &count)) return false;
            if (count != 0 && element != TagType::Compound) {
                p->bad = true;
                for (i32 i = 0; i < count; ++i) {
                    if (!r.skipValue(element)) return false;
                }
                continue;
            }
            for (i32 i = 0; i < count; ++i) {
                item::ItemStack stack;
                int slot = 0;
                stack.count = 0;
                if (!readStack(r, &stack.id, &stack.count, &stack.damage, &slot, p)) return false;
                if (slot >= 0 && slot < kMinecartChestSlots) {
                    stack.slot = i8(slot);
                    p->slots[slot] = stack;
                }
            }
        }
    }
    return r.ok();
}

bool finite(double v)
{
    return std::isfinite(v) && std::abs(v) <= kMaxCoordinate;
}

// What every claim needs: a position, and numbers rather than NaNs.
bool usableBase(const Parsed& p)
{
    if (p.bad || !p.hasPos) return false;
    for (int i = 0; i < 3; ++i) {
        if (!finite(p.pos[i]) || !finite(p.motion[i])) return false;
    }
    return std::isfinite(p.rotation[0]) && std::isfinite(p.rotation[1])
           && std::isfinite(p.fallDistance);
}

i32 chunkOf(double v)
{
    return MathHelper::floorDouble(v) >> 4;
}

// ---- encoding --------------------------------------------------------------

// `Entity.addEntityID` and `Entity.writeToNBT`, up to the subclass's own tags.
void writeBase(nbt::Writer& w, std::string_view id, double x, double y, double z, double mx,
               double my, double mz, float yaw, float pitch, float fallDistance, i16 fire,
               i16 air, bool onGround)
{
    w.writeString("id", id);
    w.beginList("Pos", TagType::Double);
    w.listDouble(x);
    w.listDouble(y);
    w.listDouble(z);
    w.endList();
    w.beginList("Motion", TagType::Double);
    w.listDouble(mx);
    w.listDouble(my);
    w.listDouble(mz);
    w.endList();
    w.beginList("Rotation", TagType::Float);
    w.listFloat(yaw);
    w.listFloat(pitch);
    w.endList();
    w.writeFloat("FallDistance", fallDistance);
    w.writeShort("Fire", fire);
    w.writeShort("Air", air);
    w.writeByte("OnGround", onGround ? 1 : 0);
}

// `EntityArrow`'s and `EntitySnowball`'s six, which are the same six.
void writeTileState(nbt::Writer& w, i32 x, int y, i32 z, int inTile, int shake, bool inGround)
{
    w.writeShort("xTile", i16(x));
    w.writeShort("yTile", i16(y));
    w.writeShort("zTile", i16(z));
    w.writeByte("inTile", i8(inTile));
    w.writeByte("shake", i8(shake));
    w.writeByte("inGround", inGround ? 1 : 0);
}

void writeStack(nbt::Writer& w, i16 id, i8 count, i16 damage)
{
    w.writeShort("id", id);
    w.writeByte("Count", count);
    w.writeShort("Damage", damage);
}

}  // namespace

i64 ChunkEntities::key(i32 chunkX, i32 chunkZ)
{
    return i64((u64(u32(chunkX)) << 32) | u64(u32(chunkZ)));
}

bool ChunkEntities::columnOf(const EntityPools& pools, ChunkEntityKind kind, int i, i32* cx,
                             i32* cz)
{
    double x = 0.0;
    double z = 0.0;
    switch (kind) {
    case ChunkEntityKind::Mob: {
        if (pools.mobs == nullptr || i < 0 || i >= pools.mobs->mobs_.size()) return false;
        const Mob& e = pools.mobs->mobs_[i];
        x = e.body.x;
        z = e.body.z;
        break;
    }
    case ChunkEntityKind::Item: {
        if (pools.items == nullptr || i < 0 || i >= pools.items->items_.size()) return false;
        x = pools.items->items_[i].x;
        z = pools.items->items_[i].z;
        break;
    }
    case ChunkEntityKind::Painting: {
        if (pools.paintings == nullptr || i < 0 || i >= pools.paintings->paintings_.size()) {
            return false;
        }
        x = pools.paintings->paintings_[i].x;
        z = pools.paintings->paintings_[i].z;
        break;
    }
    case ChunkEntityKind::Arrow: {
        if (pools.arrows == nullptr || i < 0 || i >= pools.arrows->arrows_.size()) return false;
        x = pools.arrows->arrows_[i].x;
        z = pools.arrows->arrows_[i].z;
        break;
    }
    case ChunkEntityKind::Snowball: {
        if (pools.snowballs == nullptr || i < 0 || i >= pools.snowballs->snowballs_.size()) {
            return false;
        }
        x = pools.snowballs->snowballs_[i].x;
        z = pools.snowballs->snowballs_[i].z;
        break;
    }
    case ChunkEntityKind::Boat: {
        if (pools.boats == nullptr || i < 0 || i >= pools.boats->boats_.size()) return false;
        x = pools.boats->boats_[i].x;
        z = pools.boats->boats_[i].z;
        break;
    }
    case ChunkEntityKind::Minecart: {
        if (pools.minecarts == nullptr || i < 0 || i >= pools.minecarts->carts_.size()) {
            return false;
        }
        x = pools.minecarts->carts_[i].x;
        z = pools.minecarts->carts_[i].z;
        break;
    }
    case ChunkEntityKind::FallingBlock: {
        if (pools.fallingBlocks == nullptr || i < 0 || i >= pools.fallingBlocks->items_.size()) {
            return false;
        }
        x = pools.fallingBlocks->items_[i].x;
        z = pools.fallingBlocks->items_[i].z;
        break;
    }
    case ChunkEntityKind::PrimedTnt: {
        if (pools.primedTnt == nullptr || i < 0 || i >= pools.primedTnt->items_.size()) {
            return false;
        }
        x = pools.primedTnt->items_[i].x;
        z = pools.primedTnt->items_[i].z;
        break;
    }
    }
    if (!std::isfinite(x) || !std::isfinite(z)) return false;
    *cx = chunkOf(x);
    *cz = chunkOf(z);
    return true;
}

// ---- claim -----------------------------------------------------------------

// Each returns true when the record became a pool entity. `false` leaves the
// record as it is -- including when the pool's heap refused, so a column read
// on a console with less memory than the one that saved it keeps what it could
// not hold.

bool ChunkEntities::claimMob(const EntityPools& pools, const ChunkEntityFields& p, MobType type)
{
    MobSystem* mobs = pools.mobs;
    if (mobs == nullptr) return false;
    if (p.hasHealth && p.health > 1000) return false;
    const MobDef& def = mobDef(type);

    Mob mob{};
    mob.alive = true;
    mob.type = type;
    mob.health = p.hasHealth ? p.health : kMissingHealth;
    mob.prevHealth = mob.health;
    mob.hurtTime = p.hurtTime;
    mob.deathTime = p.deathTime;
    mob.attackTime = p.attackTime;
    mob.air = p.air;
    mob.fire = p.fire;
    mob.yaw = p.rotation[0];
    mob.pitch = p.rotation[1];
    mob.prevYaw = mob.yaw;
    mob.prevPitch = mob.pitch;
    mob.renderYaw = mob.yaw;
    mob.prevRenderYaw = mob.yaw;

    float width = def.width;
    float height = def.height;
    if (type == MobType::Slime) {
        // `EntitySlime`'s reader sets the size field to `Size + 1` and nothing
        // else. A slime in this version is 1, 2 or 4; anything else is not one
        // of a1.1.2's and stays in the file.
        const i32 size = p.size + 1;
        if (size != 1 && size != 2 && size != kSlimeMaxSize) return false;
        mob.slimeSize = u8(size);
        width = height = kSlimeSizeUnit * float(size);
        // The constructor's first hop delay; the jar's file does not carry it.
        mob.hopDelay = i16(mobs->rand_.nextInt(kSlimeHopSpread) + kSlimeHopBase);
    }
    if (type == MobType::Chicken) {
        // `EntityChicken`'s constructor: the first egg is five to ten minutes off.
        mob.eggTime = mobs->rand_.nextInt(kEggTimeSpread) + kEggTimeBase;
        mob.wingSpeed = 1.0f;
    }
    if (type == MobType::Pig) mob.flag = p.saddle;
    if (type == MobType::Sheep) mob.flag = p.sheared;

    mob.body.setSize(width, height, 0.0f);
    mob.body.setFeet(p.pos[0], p.pos[1], p.pos[2]);
    mob.body.motionX = p.motion[0];
    mob.body.motionY = p.motion[1];
    mob.body.motionZ = p.motion[2];
    mob.body.fallDistance = p.fallDistance;
    mob.body.onGround = p.onGround;
    mob.light = 0xf0;

    Mob* slot = mobs->mobs_.push();
    if (slot == nullptr) {
        ++mobs->refused_;
        return false;
    }
    mob.handle = mobs->nextHandle_++;
    *slot = mob;
    return true;
}

bool ChunkEntities::claimItem(const EntityPools& pools, const ChunkEntityFields& p)
{
    ItemEntitySystem* items = pools.items;
    if (items == nullptr || !p.hasItem) return false;
    if (p.itemId <= 0 || p.itemId >= mcver::kItemTableSize || p.itemCount <= 0) return false;

    ItemEntity e;
    e.item = item::ItemId(p.itemId);
    e.count = p.itemCount;
    e.damage = p.itemDamage;
    // `(short)(byte) health` out, `& 255` back in.
    e.health = i16(int(p.health) & 255);
    e.age = p.age;
    e.pickupDelay = 0;
    e.fire = p.fire;
    e.onGround = p.onGround;
    e.yaw = p.rotation[0];
    // `EntityItem`'s constructor's `hoverStart`, which the file does not carry.
    e.hoverPhase = float(items->rand_.nextDouble() * 3.141592653589793 * 2.0);
    e.setPosition(p.pos[0], p.pos[1], p.pos[2]);
    e.motionX = p.motion[0];
    e.motionY = p.motion[1];
    e.motionZ = p.motion[2];
    e.light = 0xf0;

    ItemEntity* slot = items->items_.push();
    if (slot == nullptr) {
        ++items->refused_;
        return false;
    }
    *slot = e;
    return true;
}

bool ChunkEntities::claimPainting(const EntityPools& pools, const ChunkEntityFields& p)
{
    PaintingSystem* paintings = pools.paintings;
    if (paintings == nullptr || !p.hasMotive) return false;
    // `EntityPainting`'s reader matches `Motive` against every `EnumArt` title
    // and then calls `setDirection(Dir)`, which places the canvas from the tile
    // and the art -- `Pos` is read and overwritten. A title this version does
    // not have leaves the art null and the jar would throw on it.
    char title[32];
    if (p.motive.size() >= sizeof(title)) return false;
    std::memcpy(title, p.motive.data(), p.motive.size());
    title[p.motive.size()] = '\0';
    const int art = PaintingSystem::artByName(title);
    if (art < 0 || p.dir < 0 || p.dir > 3) return false;
    if (std::abs(double(p.tileX)) > kMaxCoordinate || std::abs(double(p.tileZ)) > kMaxCoordinate
        || std::abs(double(p.tileY)) > kMaxCoordinate) {
        return false;
    }

    Painting e;
    e.tileX = p.tileX;
    e.tileY = p.tileY;
    e.tileZ = p.tileZ;
    e.art = art;
    setPaintingDirection(&e, p.dir);
    for (u8& light : e.cellLight) light = 0xf0;
    e.light = 0xf0;
    e.alive = true;

    Painting* slot = paintings->paintings_.push();
    if (slot == nullptr) {
        ++paintings->refused_;
        return false;
    }
    *slot = e;
    return true;
}

bool ChunkEntities::claimArrow(const EntityPools& pools, const ChunkEntityFields& p)
{
    ArrowSystem* arrows = pools.arrows;
    if (arrows == nullptr) return false;
    Arrow e;
    e.setPosition(p.pos[0], p.pos[1], p.pos[2]);
    e.prevX = e.x;
    e.prevY = e.y;
    e.prevZ = e.z;
    e.motionX = p.motion[0];
    e.motionY = p.motion[1];
    e.motionZ = p.motion[2];
    e.yaw = p.rotation[0];
    e.pitch = p.rotation[1];
    e.prevYaw = e.yaw;
    e.prevPitch = e.pitch;
    e.tileX = p.xTile;
    e.tileY = p.yTile;
    e.tileZ = p.zTile;
    e.inTile = int(u8(p.inTile));
    e.shake = int(u8(p.shake));
    e.inGround = p.inGround == 1;
    e.alive = true;
    e.light = 0xf0;

    Arrow* slot = arrows->arrows_.push();
    if (slot == nullptr) {
        ++arrows->refused_;
        return false;
    }
    *slot = e;
    return true;
}

bool ChunkEntities::claimSnowball(const EntityPools& pools, const ChunkEntityFields& p)
{
    SnowballSystem* snowballs = pools.snowballs;
    if (snowballs == nullptr) return false;
    Snowball e;
    e.setPosition(p.pos[0], p.pos[1], p.pos[2]);
    e.prevX = e.x;
    e.prevY = e.y;
    e.prevZ = e.z;
    e.motionX = p.motion[0];
    e.motionY = p.motion[1];
    e.motionZ = p.motion[2];
    e.alive = true;
    e.light = 0xf0;

    Snowball* slot = snowballs->snowballs_.push();
    if (slot == nullptr) {
        ++snowballs->refused_;
        return false;
    }
    *slot = e;
    return true;
}

bool ChunkEntities::claimBoat(const EntityPools& pools, const ChunkEntityFields& p)
{
    BoatSystem* boats = pools.boats;
    if (boats == nullptr) return false;
    Boat e;
    e.setPosition(p.pos[0], p.pos[1], p.pos[2]);
    e.prevX = e.x;
    e.prevY = e.y;
    e.prevZ = e.z;
    e.motionX = p.motion[0];
    e.motionY = p.motion[1];
    e.motionZ = p.motion[2];
    e.yaw = p.rotation[0];
    e.prevYaw = e.yaw;
    e.fire = p.fire;
    e.onGround = p.onGround;
    e.alive = true;
    e.light = 0xf0;

    Boat* slot = boats->boats_.push();
    if (slot == nullptr) {
        ++boats->refused_;
        return false;
    }
    *slot = e;
    return true;
}

bool ChunkEntities::claimMinecart(const EntityPools& pools, const ChunkEntityFields& p)
{
    MinecartSystem* carts = pools.minecarts;
    if (carts == nullptr) return false;
    if (p.type < 0 || p.type > int(MinecartType::Furnace)) return false;
    const MinecartType type = MinecartType(p.type);
    if (type == MinecartType::Furnace && (!finite(p.pushX) || !finite(p.pushZ))) return false;

    Minecart e;
    e.type = type;
    e.setPosition(p.pos[0], p.pos[1], p.pos[2]);
    e.prevX = e.x;
    e.prevY = e.y;
    e.prevZ = e.z;
    e.motionX = p.motion[0];
    e.motionY = p.motion[1];
    e.motionZ = p.motion[2];
    e.yaw = p.rotation[0];
    e.prevYaw = e.yaw;
    e.fire = p.fire;
    e.onGround = p.onGround;
    if (type == MinecartType::Furnace) {
        e.pushX = p.pushX;
        e.pushZ = p.pushZ;
        e.fuel = int(p.fuel);
    }
    e.alive = true;
    e.light = 0xf0;

    Minecart* slot = carts->carts_.push();
    if (slot == nullptr) {
        ++carts->refused_;
        return false;
    }
    e.id = carts->nextId_++;
    *slot = e;
    if (type == MinecartType::Chest) {
        MinecartSystem::CartChest* store = carts->openChestStore(e.id);
        for (int i = 0; i < kMinecartChestSlots; ++i) {
            const item::ItemStack& from = p.slots[i];
            item::ItemStack stack;
            if (from.count > 0 && from.id > 0) {
                stack.id = from.id;
                stack.count = from.count;
                stack.damage = from.damage;
            }
            stack.slot = i8(i);
            store->slots[i] = stack;
        }
    }
    return true;
}

bool ChunkEntities::claimFallingBlock(const EntityPools& pools, const ChunkEntityFields& p)
{
    FallingBlockSystem* falling = pools.fallingBlocks;
    // `EntityFallingSand` reads `Tile & 255`; an air one is dead on its first tick.
    const int block = int(u8(p.tile));
    if (falling == nullptr || block == 0) return false;
    FallingBlock e;
    e.block = block::BlockId(block);
    e.setPosition(p.pos[0], p.pos[1], p.pos[2]);
    e.motionX = p.motion[0];
    e.motionY = p.motion[1];
    e.motionZ = p.motion[2];
    e.fire = p.fire;
    e.onGround = p.onGround;
    e.light = 0xf0;

    FallingBlock* slot = falling->items_.push();
    if (slot == nullptr) {
        ++falling->refused_;
        return false;
    }
    *slot = e;
    return true;
}

bool ChunkEntities::claimPrimedTnt(const EntityPools& pools, const ChunkEntityFields& p)
{
    PrimedTntSystem* tnt = pools.primedTnt;
    if (tnt == nullptr) return false;
    PrimedTnt e;
    // A fuse at or below zero goes off on the next tick in the jar, which is
    // what zero does here; this version never lights one longer than 80.
    int fuse = int(p.fuse);
    fuse = fuse < 0 ? 0 : (fuse > kPrimedTntFuse ? kPrimedTntFuse : fuse);
    e.fuse = fuse;
    e.setPosition(p.pos[0], p.pos[1], p.pos[2]);
    e.motionX = p.motion[0];
    e.motionY = p.motion[1];
    e.motionZ = p.motion[2];
    e.fire = p.fire;
    e.onGround = p.onGround;
    e.active = true;
    e.light = 0xf0;

    PrimedTnt* slot = tnt->items_.push();
    if (slot == nullptr) {
        ++tnt->refused_;
        return false;
    }
    *slot = e;
    return true;
}

bool ChunkEntities::claimRecord(const EntityPools& pools, ConstByteSpan payload)
{
    ChunkEntityFields p;
    if (!parse(payload, &p) || !usableBase(p)) return false;
    MobType mob;
    if (mobTypeForSaveId(p.id, &mob)) return claimMob(pools, p, mob);
    if (p.id == "Item") return claimItem(pools, p);
    if (p.id == "Painting") return claimPainting(pools, p);
    if (p.id == "Arrow") return claimArrow(pools, p);
    if (p.id == "Snowball") return claimSnowball(pools, p);
    if (p.id == "Boat") return claimBoat(pools, p);
    if (p.id == "Minecart") return claimMinecart(pools, p);
    if (p.id == "FallingSand") return claimFallingBlock(pools, p);
    if (p.id == "PrimedTnt") return claimPrimedTnt(pools, p);
    return false;
}

int ChunkEntities::claim(const EntityPools& pools, world::ChunkColumn& column)
{
    int claimed = 0;
    for (world::ChunkEntityRecord& record : column.entities) {
        record.live = claimRecord(pools, ConstByteSpan(record.nbt.data(), record.nbt.size()));
        claimed += record.live ? 1 : 0;
    }
    return claimed;
}

// ---- index, store, release -------------------------------------------------

// The one definition of "an entity the chunks save": alive, not on its way into
// an inventory, and not a guest's copy of the host's.
template <class Fn>
void ChunkEntities::forEachLocal(const EntityPools& pools, Fn&& fn)
{
    if (MobSystem* s = pools.mobs) {
        for (int i = 0; i < s->mobs_.size(); ++i) {
            if (s->mobs_[i].alive && !s->mobs_[i].remote) fn(ChunkEntityKind::Mob, i);
        }
    }
    if (ItemEntitySystem* s = pools.items) {
        for (int i = 0; i < s->items_.size(); ++i) {
            if (s->items_[i].alive() && !s->items_[i].collecting()) fn(ChunkEntityKind::Item, i);
        }
    }
    if (PaintingSystem* s = pools.paintings) {
        for (int i = 0; i < s->paintings_.size(); ++i) {
            if (s->paintings_[i].alive && !s->paintings_[i].remote) {
                fn(ChunkEntityKind::Painting, i);
            }
        }
    }
    if (ArrowSystem* s = pools.arrows) {
        for (int i = 0; i < s->arrows_.size(); ++i) {
            if (s->arrows_[i].alive && !s->arrows_[i].remote) fn(ChunkEntityKind::Arrow, i);
        }
    }
    if (SnowballSystem* s = pools.snowballs) {
        for (int i = 0; i < s->snowballs_.size(); ++i) {
            if (s->snowballs_[i].alive && !s->snowballs_[i].remote) {
                fn(ChunkEntityKind::Snowball, i);
            }
        }
    }
    if (BoatSystem* s = pools.boats) {
        for (int i = 0; i < s->boats_.size(); ++i) {
            if (s->boats_[i].alive && !s->boats_[i].remote) fn(ChunkEntityKind::Boat, i);
        }
    }
    if (MinecartSystem* s = pools.minecarts) {
        for (int i = 0; i < s->carts_.size(); ++i) {
            if (s->carts_[i].alive && !s->carts_[i].remote) fn(ChunkEntityKind::Minecart, i);
        }
    }
    if (FallingBlockSystem* s = pools.fallingBlocks) {
        for (int i = 0; i < s->items_.size(); ++i) {
            if (s->items_[i].alive() && !s->items_[i].remote) {
                fn(ChunkEntityKind::FallingBlock, i);
            }
        }
    }
    if (PrimedTntSystem* s = pools.primedTnt) {
        for (int i = 0; i < s->items_.size(); ++i) {
            if (s->items_[i].alive() && !s->items_[i].remote) fn(ChunkEntityKind::PrimedTnt, i);
        }
    }
}

void ChunkEntities::index(const EntityPools& pools, std::vector<ChunkEntityRef>* out)
{
    out->clear();
    forEachLocal(pools, [&](ChunkEntityKind kind, int i) {
        i32 cx = 0;
        i32 cz = 0;
        if (columnOf(pools, kind, i, &cx, &cz)) {
            out->push_back(ChunkEntityRef{key(cx, cz), kind, i});
        }
    });
    std::sort(out->begin(), out->end(), [](const ChunkEntityRef& a, const ChunkEntityRef& b) {
        if (a.column != b.column) return a.column < b.column;
        if (a.kind != b.kind) return a.kind < b.kind;
        return a.index < b.index;
    });
}

bool ChunkEntities::encode(const EntityPools& pools, const ChunkEntityRef& ref,
                           std::vector<u8>* out)
{
    out->clear();
    nbt::Writer w(*out);
    w.beginRoot();
    const int i = ref.index;
    switch (ref.kind) {
    case ChunkEntityKind::Mob: {
        if (pools.mobs == nullptr || i < 0 || i >= pools.mobs->mobs_.size()) return false;
        const Mob& e = pools.mobs->mobs_[i];
        writeBase(w, mobDef(e.type).saveId, e.body.x, e.body.y, e.body.z, e.body.motionX,
                  e.body.motionY, e.body.motionZ, e.yaw, e.pitch, e.body.fallDistance, e.fire,
                  e.air, e.body.onGround);
        w.writeShort("Health", e.health);
        w.writeShort("HurtTime", e.hurtTime);
        w.writeShort("DeathTime", e.deathTime);
        w.writeShort("AttackTime", e.attackTime);
        if (e.type == MobType::Slime) w.writeInt("Size", i32(e.slimeSize) - 1);
        if (e.type == MobType::Pig) w.writeByte("Saddle", e.flag ? 1 : 0);
        if (e.type == MobType::Sheep) w.writeByte("Sheared", e.flag ? 1 : 0);
        break;
    }
    case ChunkEntityKind::Item: {
        if (pools.items == nullptr || i < 0 || i >= pools.items->items_.size()) return false;
        const ItemEntity& e = pools.items->items_[i];
        writeBase(w, "Item", e.x, e.y, e.z, e.motionX, e.motionY, e.motionZ, e.yaw, 0.0f, 0.0f,
                  e.fire, kEntityAir, e.onGround);
        w.writeShort("Health", i16(i8(e.health)));
        w.writeShort("Age", i16(e.age));
        w.beginCompound("Item");
        writeStack(w, i16(e.item), i8(e.count), e.damage);
        w.endCompound();
        break;
    }
    case ChunkEntityKind::Painting: {
        if (pools.paintings == nullptr || i < 0 || i >= pools.paintings->paintings_.size()) {
            return false;
        }
        const Painting& e = pools.paintings->paintings_[i];
        // `setDirection` turns the canvas to `direction * 90`; nothing else moves it.
        writeBase(w, "Painting", e.x, e.y, e.z, 0.0, 0.0, 0.0, float(e.direction * 90), 0.0f,
                  0.0f, 0, kEntityAir, false);
        w.writeByte("Dir", i8(e.direction));
        w.writeString("Motive", paintingArt(e.art).name);
        w.writeInt("TileX", e.tileX);
        w.writeInt("TileY", e.tileY);
        w.writeInt("TileZ", e.tileZ);
        break;
    }
    case ChunkEntityKind::Arrow: {
        if (pools.arrows == nullptr || i < 0 || i >= pools.arrows->arrows_.size()) return false;
        const Arrow& e = pools.arrows->arrows_[i];
        writeBase(w, "Arrow", e.x, e.y, e.z, e.motionX, e.motionY, e.motionZ, e.yaw, e.pitch,
                  0.0f, 0, kEntityAir, false);
        writeTileState(w, e.tileX, e.tileY, e.tileZ, e.inTile, e.shake, e.inGround);
        break;
    }
    case ChunkEntityKind::Snowball: {
        if (pools.snowballs == nullptr || i < 0 || i >= pools.snowballs->snowballs_.size()) {
            return false;
        }
        const Snowball& e = pools.snowballs->snowballs_[i];
        writeBase(w, "Snowball", e.x, e.y, e.z, e.motionX, e.motionY, e.motionZ, 0.0f, 0.0f,
                  0.0f, 0, kEntityAir, false);
        // `EntitySnowball`'s constructor's tile, which a snowball never leaves:
        // it is spent on the first block it meets.
        writeTileState(w, -1, -1, -1, 0, 0, false);
        break;
    }
    case ChunkEntityKind::Boat: {
        if (pools.boats == nullptr || i < 0 || i >= pools.boats->boats_.size()) return false;
        const Boat& e = pools.boats->boats_[i];
        writeBase(w, "Boat", e.x, e.y, e.z, e.motionX, e.motionY, e.motionZ, e.yaw, 0.0f, 0.0f,
                  e.fire, kEntityAir, e.onGround);
        break;
    }
    case ChunkEntityKind::Minecart: {
        if (pools.minecarts == nullptr || i < 0 || i >= pools.minecarts->carts_.size()) {
            return false;
        }
        const MinecartSystem& carts = *pools.minecarts;
        const Minecart& e = carts.carts_[i];
        writeBase(w, "Minecart", e.x, e.y, e.z, e.motionX, e.motionY, e.motionZ, e.yaw, 0.0f,
                  0.0f, e.fire, kEntityAir, e.onGround);
        w.writeInt("Type", i32(e.type));
        if (e.type == MinecartType::Furnace) {
            w.writeDouble("PushX", e.pushX);
            w.writeDouble("PushZ", e.pushZ);
            w.writeShort("Fuel", i16(e.fuel));
        } else if (e.type == MinecartType::Chest) {
            // One compound per occupied slot, `Slot` first, as `EntityMinecart`'s writer builds it.
            w.beginList("Items", TagType::Compound);
            for (const MinecartSystem::CartChest& chest : carts.chests_) {
                if (chest.cart != e.id) continue;
                for (int slot = 0; slot < kMinecartChestSlots; ++slot) {
                    const item::ItemStack& stack = chest.slots[slot];
                    if (stack.empty()) continue;
                    w.beginListElementCompound();
                    w.writeByte("Slot", i8(slot));
                    writeStack(w, stack.id, stack.count, stack.damage);
                    w.endCompound();
                }
                break;
            }
            w.endList();
        }
        break;
    }
    case ChunkEntityKind::FallingBlock: {
        if (pools.fallingBlocks == nullptr || i < 0 || i >= pools.fallingBlocks->items_.size()) {
            return false;
        }
        const FallingBlock& e = pools.fallingBlocks->items_[i];
        writeBase(w, "FallingSand", e.x, e.y, e.z, e.motionX, e.motionY, e.motionZ, 0.0f, 0.0f,
                  0.0f, e.fire, kEntityAir, e.onGround);
        w.writeByte("Tile", i8(u8(e.block)));
        break;
    }
    case ChunkEntityKind::PrimedTnt: {
        if (pools.primedTnt == nullptr || i < 0 || i >= pools.primedTnt->items_.size()) {
            return false;
        }
        const PrimedTnt& e = pools.primedTnt->items_[i];
        writeBase(w, "PrimedTnt", e.x, e.y, e.z, e.motionX, e.motionY, e.motionZ, 0.0f, 0.0f,
                  0.0f, e.fire, kEntityAir, e.onGround);
        w.writeByte("Fuse", i8(e.fuse));
        break;
    }
    }
    w.endRoot();
    if (!w.ok() || out->size() < 3) return false;
    // The root's type byte and empty name: a list element is the payload alone.
    out->erase(out->begin(), out->begin() + 3);
    return true;
}

bool ChunkEntities::store(const EntityPools& pools, world::ChunkColumn& column,
                          const ChunkEntityRef* first, const ChunkEntityRef* last)
{
    bool anyLive = false;
    for (const world::ChunkEntityRecord& record : column.entities) {
        anyLive = anyLive || record.live;
    }
    if (first == last && !anyLive) {
        return false;  // nothing of the session's here, then or now
    }

    std::vector<world::ChunkEntityRecord> next;
    next.reserve(column.entities.size() + usize(last - first));
    for (const world::ChunkEntityRecord& record : column.entities) {
        if (!record.live) next.push_back(record);
    }
    std::vector<u8> bytes;
    for (const ChunkEntityRef* ref = first; ref != last; ++ref) {
        if (!encode(pools, *ref, &bytes)) continue;
        world::ChunkEntityRecord record;
        record.nbt = bytes;
        record.live = true;
        next.push_back(std::move(record));
    }

    bool changed = next.size() != column.entities.size();
    for (usize i = 0; !changed && i < next.size(); ++i) {
        changed = next[i].nbt != column.entities[i].nbt;
    }
    column.entities = std::move(next);
    return changed;
}

bool ChunkEntities::store(const EntityPools& pools, world::ChunkColumn& column,
                          std::vector<ChunkEntityRef>* scratch)
{
    collect(pools, column.x, column.z, scratch);
    return store(pools, column, scratch->data(), scratch->data() + scratch->size());
}

void ChunkEntities::collect(const EntityPools& pools, i32 chunkX, i32 chunkZ,
                            std::vector<ChunkEntityRef>* out)
{
    // A walk rather than `index`: this runs once per column leaving the grid,
    // and a fast camera at a long render distance lets a hundred go in one
    // frame -- a hundred sorts of every entity in the world is the cost this
    // avoids. Pool order, kind by kind, is the order `index` sorts into.
    out->clear();
    const i64 want = key(chunkX, chunkZ);
    forEachLocal(pools, [&](ChunkEntityKind kind, int i) {
        i32 cx = 0;
        i32 cz = 0;
        if (columnOf(pools, kind, i, &cx, &cz) && key(cx, cz) == want) {
            out->push_back(ChunkEntityRef{want, kind, i});
        }
    });
}

void ChunkEntities::removeAt(const EntityPools& pools, ChunkEntityKind kind, int i)
{
    // Each pool's own removal, so its bookkeeping follows the swap: a ridden
    // vehicle's index, a jockey's mount, a chest cart's store.
    switch (kind) {
    case ChunkEntityKind::Mob: pools.mobs->removeAt(i); break;
    case ChunkEntityKind::Item: pools.items->removeAt(i); break;
    case ChunkEntityKind::Painting: pools.paintings->paintings_.swapRemove(i); break;
    case ChunkEntityKind::Arrow: pools.arrows->arrows_.swapRemove(i); break;
    case ChunkEntityKind::Snowball: pools.snowballs->snowballs_.swapRemove(i); break;
    case ChunkEntityKind::Boat: pools.boats->removeAt(i); break;
    case ChunkEntityKind::Minecart: pools.minecarts->removeAt(i); break;
    case ChunkEntityKind::FallingBlock: pools.fallingBlocks->removeAt(i); break;
    case ChunkEntityKind::PrimedTnt: pools.primedTnt->removeAt(i); break;
    }
}

int ChunkEntities::release(const EntityPools& pools, i32 chunkX, i32 chunkZ,
                           std::vector<ChunkEntityRef>* scratch)
{
    collect(pools, chunkX, chunkZ, scratch);
    // **Backwards**, because every pool removes by moving its last entry into
    // the hole: with each kind's indices ascending, going from the end means
    // whatever moves into a hole is never one of this column's still to go.
    for (usize n = scratch->size(); n-- > 0;) {
        removeAt(pools, (*scratch)[n].kind, (*scratch)[n].index);
    }
    return int(scratch->size());
}

}  // namespace mc::entity
