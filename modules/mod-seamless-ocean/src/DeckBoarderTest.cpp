/*
 * Test only: one hostile NPC that walks and fights on the deck of a stopped player ship.
 *
 *   .boarder test [creature entry]  - on your own deck, helm free and ship stopped; summons a boarder that comes at you
 *   .boarder clear                  - removes it
 *
 * The boarder is an ordinary creature at world positions. It never uses the navmesh: it walks straight lines and takes
 * its height from the hull's deck mesh. It is removed if the ship moves, you leave the deck, or after five minutes.
 */

#include "SeamlessShips.h"
#include "Chat.h"
#include "CommandScript.h"
#include "Creature.h"
#include "Log.h"
#include "MoveSplineInit.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "ScriptedCreature.h"
#include "TemporarySummon.h"
#include <cmath>

using namespace Acore::ChatCommands;

namespace
{
    constexpr uint32 DefaultBoarderEntry = 1561; // Bloodsail Raider
    constexpr float MaxStep = 1.5f;              // most height change between two deck samples (yd)
    constexpr float MeleeStop = 1.5f;            // walk until this near (yd)
    constexpr uint32 ThinkMs = 200;

    struct BoarderData : public DataMap::Base
    {
        ObjectGuid boarder;
    };

    struct DeckMesh
    {
        short const (*faces)[9];
        size_t count;
        Position landing;
    };

    DeckMesh DeckFor(uint32 entry)
    {
        switch (entry)
        {
#include "ShipDecks.inl"
            default:
                return {};
        }
    }

    // Deck height under a ship-local point, the face closest to `nearZ`. False: no deck within a step of it.
    bool DeckHeight(uint32 entry, float localX, float localY, float nearZ, float& height)
    {
        DeckMesh mesh = DeckFor(entry);
        float x = localX * 100.0f, y = localY * 100.0f, best = MaxStep;
        bool found = false;
        for (size_t i = 0; i < mesh.count; ++i)
        {
            short const* p = mesh.faces[i];
            float ax = p[3] - p[0], ay = p[4] - p[1], bx = p[6] - p[0], by = p[7] - p[1];
            float det = ax * by - ay * bx;
            if (!det)
                continue;
            float u = ((x - p[0]) * by - (y - p[1]) * bx) / det;
            float v = ((y - p[1]) * ax - (x - p[0]) * ay) / det;
            if (u < -0.05f || v < -0.05f || u + v > 1.05f)
                continue;

            float z = (p[2] + u * (p[5] - p[2]) + v * (p[8] - p[2])) * 0.01f;
            if (std::abs(z - nearZ) <= best)
            {
                best = std::abs(z - nearZ);
                height = z;
                found = true;
            }
        }

        return found;
    }

    Position ToWorld(Position const& ship, float x, float y, float z)
    {
        Position world = ship;
        world.RelocateOffset(Position(x, y, z, 0.0f));
        return world;
    }

    // The player walks this ship's deck (not at the helm, a seat or a cannon).
    bool OnShip(Player* player, ObjectGuid ship)
    {
        return !player->GetVehicle() && player->GetTransGUID() == ship;
    }

    struct DeckBoarderAI : public ScriptedAI
    {
        DeckBoarderAI(Creature* creature, Creature* ship, Player* target, Position const& local)
            : ScriptedAI(creature), ship(ship->GetGUID()), target(target->GetGUID()), shipAt(ship->GetPosition()),
              local(local) { }

        ObjectGuid ship, target;
        Position shipAt; // where the ship was stopped
        Position local;  // the boarder's ship-local position
        uint32 thinkTimer = 1000;

        // No chase movement and no walk home: both would path over the sea floor.
        void AttackStart(Unit* /*who*/) override { }
        void MoveInLineOfSight(Unit* /*who*/) override { }
        void EnterEvadeMode(EvadeReason /*why*/) override { }

        void UpdateAI(uint32 diff) override
        {
            if (!me->IsAlive())
                return;

            Player* player = ObjectAccessor::GetPlayer(*me, target);
            Creature* hull = ObjectAccessor::GetCreature(*me, ship);
            if (!player || !hull || !OnShip(player, ship) || hull->GetExactDist(&shipAt) > 1.0f)
            {
                me->DespawnOrUnsummon(1ms);
                return;
            }

            if (!player->IsAlive())
                return;

            if (me->GetVictim() != player && me->Attack(player, true))
                me->AddThreat(player, 1.0f);

            if (me->GetVictim() && me->IsWithinMeleeRange(player))
                DoMeleeAttackIfReady();

            if (thinkTimer > diff)
            {
                thinkTimer -= diff;
                return;
            }
            thinkTimer = ThinkMs;

            // Follow the boarder's own spline, so a step starts from where the client shows it.
            Position const& goal = player->m_movementInfo.transport.pos;
            float dx = goal.GetPositionX() - local.GetPositionX();
            float dy = goal.GetPositionY() - local.GetPositionY();
            float distance = std::hypot(dx, dy);
            if (distance <= MeleeStop)
            {
                me->SetFacingToObject(player);
                return;
            }

            float step = std::min(me->GetSpeed(MOVE_RUN) * ThinkMs / 1000.0f, distance - MeleeStop * 0.8f);
            float bearing = std::atan2(dy, dx);
            // Straight at the player, else try to slip round whatever is in the way.
            for (float turn : { 0.0f, 0.7f, -0.7f, 1.4f, -1.4f })
            {
                float x = local.GetPositionX() + step * std::cos(bearing + turn);
                float y = local.GetPositionY() + step * std::sin(bearing + turn);
                float z;
                if (!DeckHeight(hull->GetEntry(), x, y, local.GetPositionZ(), z))
                    continue;

                local.Relocate(x, y, z);
                Position world = ToWorld(*hull, x, y, z);
                Movement::MoveSplineInit walk(me);
                walk.MoveTo(world.GetPositionX(), world.GetPositionY(), world.GetPositionZ(), false);
                walk.SetVelocity(me->GetSpeed(MOVE_RUN));
                walk.Launch();
                return;
            }

            LOG_INFO("module.seamless", "boarder stuck on hull {} at {} {} {}", hull->GetEntry(),
                local.GetPositionX(), local.GetPositionY(), local.GetPositionZ());
        }
    };

    // A spot a few yards from the player with an unbroken deck between them.
    bool FindSpawn(uint32 hull, Position const& from, Position& spot)
    {
        for (float distance : { 8.0f, 6.0f, 4.0f, 3.0f })
            for (uint8 i = 0; i < 12; ++i)
            {
                float angle = i * float(M_PI) / 6.0f;
                float z = from.GetPositionZ();
                bool clear = true;
                for (float along = 0.5f; clear && along <= distance; along += 0.5f)
                    clear = DeckHeight(hull, from.GetPositionX() + along * std::cos(angle),
                        from.GetPositionY() + along * std::sin(angle), z, z);

                if (clear)
                {
                    spot.Relocate(from.GetPositionX() + distance * std::cos(angle),
                        from.GetPositionY() + distance * std::sin(angle), z);
                    return true;
                }
            }

        return false;
    }

    void Clear(Player* player)
    {
        auto* data = player->CustomData.GetDefault<BoarderData>("DeckBoarder");
        if (Creature* old = ObjectAccessor::GetCreature(*player, data->boarder))
            old->DespawnOrUnsummon();
        data->boarder.Clear();
    }
}

class DeckBoarderCommandScript : public CommandScript
{
public:
    DeckBoarderCommandScript() : CommandScript("DeckBoarderCommandScript") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable boarderTable =
        {
            { "test",  HandleTest,  SEC_GAMEMASTER, Console::No },
            { "clear", HandleClear, SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable commandTable =
        {
            { "boarder", boarderTable }
        };

        return commandTable;
    }

    static bool HandleTest(ChatHandler* handler, Optional<uint32> entry)
    {
        Player* player = handler->GetSession()->GetPlayer();
        Creature* ship = SeamlessOwnShip(player);
        if (!ship || !ship->IsAlive() || !OnShip(player, ship->GetGUID()))
        {
            handler->SendErrorMessage("Stand on your own ship's deck, away from the helm.");
            return false;
        }

        if (ship->isMoving() || !ship->movespline->Finalized())
        {
            handler->SendErrorMessage("Stop the ship first.");
            return false;
        }

        if (player->IsGameMaster())
        {
            handler->SendErrorMessage("Turn GM mode off (.gm off) or it cannot attack you.");
            return false;
        }

        Position spot;
        if (!FindSpawn(ship->GetEntry(), player->m_movementInfo.transport.pos, spot))
        {
            handler->SendErrorMessage("No clear stretch of deck near you on this hull.");
            return false;
        }

        Clear(player);
        Position world = ToWorld(*ship, spot.GetPositionX(), spot.GetPositionY(), spot.GetPositionZ());
        world.SetOrientation(world.GetAngle(player));
        TempSummon* boarder = player->SummonCreature(entry.value_or(DefaultBoarderEntry), world,
            TEMPSUMMON_TIMED_DESPAWN, 5 * MINUTE * IN_MILLISECONDS);
        if (!boarder)
        {
            handler->SendErrorMessage("No creature with that entry.");
            return false;
        }

        // A fair sparring partner at any level: about twenty swings to beat you, and half your health.
        boarder->SetLevel(player->GetLevel());
        boarder->SetFaction(FACTION_MONSTER);
        boarder->SetMaxHealth(player->GetMaxHealth() / 2);
        boarder->SetHealth(boarder->GetMaxHealth());
        float hit = player->GetMaxHealth() * 0.05f;
        boarder->SetBaseWeaponDamage(BASE_ATTACK, MINDAMAGE, hit);
        boarder->SetBaseWeaponDamage(BASE_ATTACK, MAXDAMAGE, hit);
        boarder->UpdateDamagePhysical(BASE_ATTACK);
        boarder->SetReactState(REACT_PASSIVE);
        boarder->AIM_Initialize(new DeckBoarderAI(boarder, ship, player, spot));
        player->CustomData.GetDefault<BoarderData>("DeckBoarder")->boarder = boarder->GetGUID();

        LOG_INFO("module.seamless", "boarder {} for {} on hull {} at local {} {} {}", boarder->GetEntry(),
            player->GetName(), ship->GetEntry(), spot.GetPositionX(), spot.GetPositionY(), spot.GetPositionZ());
        handler->PSendSysMessage("A boarder is on your deck.");
        return true;
    }

    static bool HandleClear(ChatHandler* handler)
    {
        Clear(handler->GetSession()->GetPlayer());
        return true;
    }
};

void AddDeckBoarderScripts()
{
    new DeckBoarderCommandScript();
}
