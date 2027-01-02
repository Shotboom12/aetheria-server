/*
 * Player ships: hull tiers and hulls (shared by SeamlessOcean.cpp, which summons and carries ships across the sea
 * handoffs, and SeamlessShips.cpp, which adds the ship game: Shipwright, whistle, stats, upgrades, hold, cannons,
 * ship PvP, sinking, pirates and the Sailing achievements).
 */

#ifndef SEAMLESS_SHIPS_H
#define SEAMLESS_SHIPS_H

#include <vector>
#include "Define.h"
#include "SharedDefines.h"
#include <algorithm>
#include <iterator>

class Creature;
class Player;
struct Position;

// Ships, their accessories (cannons, the galleon deck) and pirate ships: creature entries 9610000-9610099.
constexpr uint32 TestShipEntry = 9610000;
constexpr uint32 LastShipEntry = 9610099;
// Cannon mounts seated on a hull (a player sits in one to fire it): one entry per mount, so each keeps a fixed GUID
// per ship (derived from the captain) and never collides with other maps' creatures when the ship changes map.
constexpr uint32 FirstCannonEntry = 9610020; // 9610020-9610025
constexpr uint32 FirstDeckEntry = 9610026;   // galleon decks: unseen vehicles holding 8 more passenger seats (26-30)
constexpr uint32 WreckEntry = 9610040;       // floating wreckage of a sunk player ship (spilled cargo)
constexpr uint32 PirateSloopEntry = 9610050;
constexpr uint32 PirateGalleonEntry = 9610051;
constexpr uint32 LastPirateEntry = 9610057;

inline bool IsShipEntry(uint32 entry)
{
    return entry >= TestShipEntry && entry <= LastShipEntry;
}

inline bool IsMountEntry(uint32 entry) // a cannon or a deck: part of the hull it sits on
{
    return entry >= FirstCannonEntry && entry <= FirstDeckEntry + 4;
}

inline bool IsPirateEntry(uint32 entry)
{
    return entry >= PirateSloopEntry && entry <= LastPirateEntry;
}

// Each hull is bought separately. Its tier determines cost and shared upgrades.
struct HullTier
{
    uint8 tier;
    char const* name;
    uint8 level;
    uint32 cost;      // copper
    uint32 timber;    // Salvaged Timber
    uint32 doubloons; // Pirate Doubloons
    uint32 health;    // hull points before Hull Plating
    uint8 hold;       // cargo slots before Cargo Hold upgrades
    uint8 cannons;    // most cannon mounts
    uint8 maxRank;    // most ranks of Plating, Sails, Hold and Powder
    uint32 bowDamage; // the captain's bow chaser per shot; 0: no guns
};

inline constexpr HullTier HullTiers[] =
{
    { 1, "Rowboat",  20, 0,            0,   0,  2500,  4, 0, 1, 0    }, // shortcut: free; give it from a quest later
    { 2, "Longboat", 40, 250 * GOLD,   0,   0,  8000,  8, 0, 2, 0    },
    { 3, "Sloop",    60, 1500 * GOLD,  25,  0,  20000, 16, 2, 3, 700  },
    { 4, "Tier IV",  70, 7500 * GOLD,  75,  10, 40000, 24, 4, 3, 1000 },
    { 5, "Tier V",   80, 25000 * GOLD, 200, 40, 80000, 32, 6, 4, 1400 }
};

constexpr uint8 NoSeat = 0xFF;

// One entry per account unlock. Each character selects its own active hull.
// turnRate matches the hull's Vehicle row (tools/make_test_map.py HULLS, tools/stage_ships.py HULLS).
// cannonSeats: the seats a cannon mount takes, in the order cannons are added; deckSeat/deckEntry: the galleon deck.
// Append new hulls at the end. HullStatBit preserves the retired Raider slot.
// A real ship cannot spin on the spot: the share of the art's turn rate a hull really turns at.
// Smaller is quicker: full circles at full speed take about 6 s (rowboats), 9-11 s (longboats), 17 s (sloops),
// 28 s (tier IV) and 42 s (tier V). How fast the rudder comes over follows from the turn rate this gives
// (kShipRudderPerTurn in the client's InputControl.cpp, PirateRudderPerTurn in SeamlessShips.cpp).
inline float HelmShare(uint8 tier)
{
    return tier <= 1 ? 0.42f : tier == 2 ? 0.36f : tier == 3 ? 0.26f : tier == 4 ? 0.23f : 0.21f;
}

struct Hull
{
    uint32 entry;
    uint8 tier;
    char const* name;
    float draft;    // least water depth (yd) the whistle calls it into
    float turnRate; // rad/s
    uint8 cannonSeats[6];
    uint8 deckSeat;
    uint32 deckEntry;
    char const* shipClass; // Vessel design, independent of the account unlock and upgrade tier.
};

// How much bigger than its art a hull is drawn, by the hull whose art it uses. ShipDecks.inl (server and client)
// holds the deck already scaled by this, so change the two together.
inline float HullScale(uint32 modelHull) { return modelHull == 9610009 ? 1.5f : 1.0f; }

// Default size of the cannons mounted on a hull (1 = the art's own size).
inline float CannonSize(uint32 hull) { return hull == 9610009 || hull == 9610010 ? 0.7f : 1.0f; }

#define NO_CANNONS { NoSeat, NoSeat, NoSeat, NoSeat, NoSeat, NoSeat }

inline constexpr Hull Hulls[] =
{
    { 9610001, 1, "Stormwind Rowboat",   1.0f, 3.142f, NO_CANNONS, NoSeat, 0, "Rowboat" },
    { 9610002, 1, "Silvermoon Rowboat",  1.0f, 3.142f, NO_CANNONS, NoSeat, 0, "Rowboat" },
    { 9610003, 1, "Darnassian Skiff",    1.0f, 3.142f, NO_CANNONS, NoSeat, 0, "Skiff" },
    { 9610004, 2, "Vrykul Longboat",     2.0f, 2.0f,   NO_CANNONS, NoSeat, 0, "Longboat" },
    { 9610006, 2, "Tauren Canoe",        1.0f, 2.4f,   NO_CANNONS, NoSeat, 0, "Canoe" },
    { 9610007, 4, "Alliance Icebreaker", 4.0f, 1.2f,   { 4, 5, 6, 7, NoSeat, NoSeat }, NoSeat, 0, "Ironclad" },
    { 9610008, 4, "Forsaken Frigate",    4.0f, 1.2f,   { 4, 5, 6, 7, NoSeat, NoSeat }, NoSeat, 0, "Frigate" },
    { 9610009, 3, "Kul Tiran Sloop",     3.0f, 1.8f,   { 6, 7, NoSeat, NoSeat, NoSeat, NoSeat }, NoSeat, 0, "Sloop" },
    { 9610010, 3, "Nightborne Sloop",    3.0f, 1.8f,   { 6, 7, NoSeat, NoSeat, NoSeat, NoSeat }, NoSeat, 0, "Sloop" },
    { 9610011, 5, "Alliance Frigate",    6.0f, 0.9f,   { 2, 3, 4, 5, 6, 7 }, 1, FirstDeckEntry, "Frigate" },
    { 9610012, 5, "Forsaken Heavy Frigate",    6.0f, 0.9f,   { 2, 3, 4, 5, 6, 7 }, 1, FirstDeckEntry + 1, "Frigate" },
    { 9610060, 1, "Kul Tiran Rowboat",   1.0f, 3.142f, NO_CANNONS, NoSeat, 0, "Rowboat" },
    { 9610061, 1, "Nightborne Gondola",   1.0f, 3.142f, NO_CANNONS, NoSeat, 0, "Gondola" },
    { 9610062, 1, "Night Elf Boat",   1.0f, 3.142f, NO_CANNONS, NoSeat, 0, "Rowboat" },
    { 9610063, 1, "Fae Boat",   1.0f, 3.142f, NO_CANNONS, NoSeat, 0, "Rowboat" },
    { 9610064, 2, "Tuskarr Sailboat",     2.0f, 2.0f,   NO_CANNONS, NoSeat, 0, "Sailboat" },
    { 9610065, 2, "Vrykul Longship",     2.0f, 2.0f,   NO_CANNONS, NoSeat, 0, "Longship" },
    { 9610066, 2, "Vrykul Ghostship",     2.0f, 2.0f,   NO_CANNONS, NoSeat, 0, "Longship" },
    { 9610067, 3, "Kul Tiran Barge",     3.0f, 1.8f,   { 6, 7, NoSeat, NoSeat, NoSeat, NoSeat }, NoSeat, 0, "Barge" },
    { 9610068, 3, "Goblin Riverboat",     3.0f, 1.8f,   { 6, 7, NoSeat, NoSeat, NoSeat, NoSeat }, NoSeat, 0, "Riverboat" },
    { 9610069, 4, "Horde Sailing Ship", 4.0f, 1.2f,   { 4, 5, 6, 7, NoSeat, NoSeat }, NoSeat, 0, "Galleon" },
    { 9610070, 4, "Alliance Sailing Ship", 4.0f, 1.2f,   { 4, 5, 6, 7, NoSeat, NoSeat }, NoSeat, 0, "Galleon" },
    { 9610071, 5, "Pirate Ship",    6.0f, 0.9f,   { 2, 3, 4, 5, 6, 7 }, 1, FirstDeckEntry + 2, "Frigate" },
    { 9610072, 5, "Alliance Cargo Ship",    6.0f, 0.9f,   { 2, 3, 4, 5, 6, 7 }, 1, FirstDeckEntry + 3, "Cargo Ship" },
    { 9610073, 2, "Darkspear Troll Canoe", 2.0f, 2.0f, NO_CANNONS, NoSeat, 0, "Canoe" },
    { 9610074, 2, "Zandalari Covered Transport Boat", 2.0f, 2.0f, NO_CANNONS, NoSeat, 0, "Transport" },
    { 9610075, 1, "Zandalari Rowboat", 1.0f, 3.142f, NO_CANNONS, NoSeat, 0, "Rowboat" },
    { 9610076, 4, "Small Zandalari Destroyer", 4.0f, 1.2f, { 4, 5, 6, 7, NoSeat, NoSeat }, NoSeat, 0, "Destroyer" },
    { 9610077, 5, "Zandalari Destroyer", 6.0f, 0.9f, { 2, 3, 4, 5, 6, 7 }, 1, FirstDeckEntry + 4, "Destroyer" },
};

#undef NO_CANNONS

inline Hull const* FindHull(uint32 entry)
{
    auto it = std::find_if(std::begin(Hulls), std::end(Hulls), [entry](Hull const& h) { return h.entry == entry; });
    return it != std::end(Hulls) ? &*it : nullptr;
}

inline uint32 HullStatBit(Hull const& hull)
{
    uint32 index = uint32(&hull - std::begin(Hulls));
    return index < 4 ? index : index + 1; // bit 4 belonged to the duplicate Raider
}

inline bool HasShipyard(uint32 entry)
{
    Hull const* hull = FindHull(entry);
    return hull && (hull->tier >= 3 || entry == 9610004 || entry == 9610065 || entry == 9610066);
}

inline HullTier const* FindTier(uint32 tier)
{
    auto it = std::find_if(std::begin(HullTiers), std::end(HullTiers),
        [tier](HullTier const& t) { return t.tier == tier; });
    return it != std::end(HullTiers) ? &*it : nullptr;
}

// SeamlessOcean.cpp: the ship a player drives (charmer of its vehicle base), summoning and dismissing it.
Creature* SeamlessDrivenShip(Player* player);
void SeamlessHearth(Player* player);
Creature* SeamlessOwnShip(Player* player); // the player's summoned ship, driven or not
uint32 SeamlessDeployedHull(Player* player);
bool SeamlessPackRemote(Player* player);
void SeamlessRestoreShip(Player* player, uint32 entry, uint32 mapId, uint32 phase, Position const& pos);
bool SeamlessAutopilot(Player* player);
bool SeamlessSetCourse(Player* player);
bool SeamlessTakeHelm(Player* player);
void SeamlessPlotTo(Player* player, float x, float y); // autopilot to a spot on the chart
void SeamlessEndRoute(Player* player);                  // the captain takes over
bool SeamlessSpawnShip(Player* player, Position const& pos, uint32 entry);
// On a border tile the sea on the far side lies ahead, also where this map has no terrain for it.
bool SeamlessBorderTile(uint32 mapId, float x, float y);
void SeamlessDespawnShip(Player* player);
uint32 SeamlessShipCounter(Player* player); // the fixed GUID counter of the player's ship (and its mounts)

// SeamlessShips.cpp: called by SeamlessOcean.cpp.
namespace SeamlessShips
{
    bool ClearRoute(Creature* ship, Position& end);
    void HullSize(uint32 entry, float& draft, float& halfBeam, float& bow);
    // Tells the captain's chart the course being sailed; an empty one clears it.
    void SetSails(Creature* ship, uint32 stage); // 0 furled, 1 half, 2 full
    void CourseState(Player* player, std::vector<Position> const& route);
    bool UnderFire(Creature* ship);
    void PrepareDeck(Player* captain, Creature* ship);
    uint32 ResizeCannons(Player* captain, float size);
    bool HasDeckCannon(Creature* ship);
    void OnShipSpawned(Player* captain, Creature* ship);    // health, speed, cannons, deck, colours
    void OnShipDespawning(Player* captain, Creature* ship); // keeps the hull's damage; removes cannons and deck
    bool CanRecoverHearth(Player* captain, uint32 entry);
    Position HearthLanding(Player* captain, Creature* ship);
    void PublishMoored(Player* player, Creature* ship);
    void OnShipCrossed(Player* captain, uint32 toMap);      // Sailing achievements
}

void AddSeamlessShipsScripts();

#endif
