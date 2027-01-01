#include "AllCreatureScript.h"
#include "Chat.h"
#include "ConditionMgr.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "DigitalInventory.h"
#include "GameTime.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerScript.h"
#include "ScriptedGossip.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "WorldPacket.h"
#include "WorldScript.h"
#include "WorldSession.h"

#include <algorithm>
#include <charconv>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{
constexpr uint32 RewardsVendor = 179538;
constexpr uint32 GadgetVendor = 179539;
constexpr uint32 Bedlam = 1297307;
constexpr uint32 Bonzo = 1297308;
constexpr uint32 ShopSender = 0x41534850;
constexpr uint32 ShopAction = 1;
constexpr size_t PageSize = 12;
constexpr std::string_view Prefix = "AETHSHOP\t";
constexpr Milliseconds SessionLength = std::chrono::minutes(5);
constexpr Milliseconds RequestInterval{180};

struct Entry
{
    uint32 item;
    uint32 price;
    uint32 currency;
    uint32 preview;
    uint32 spell;
    uint32 ilvl;
    uint32 reqLevel;
    uint8 tab;
    uint8 side;
    uint8 quality;
    std::string name;
    std::string searchName;
};

struct Session
{
    ObjectGuid vendor;
    uint32 token;
    uint32 lastRequest = 0;
    Milliseconds expires;
    Milliseconds nextRequest{0};
    std::vector<uint32> offered;
};

std::vector<Entry> Catalog;
std::unordered_map<uint32, size_t> ByItem;
std::unordered_map<ObjectGuid, Session> Sessions;
uint32 NextToken = 0;

std::string Fold(std::string_view value)
{
    std::string result(value);
    for (char& ch : result)
        if (ch >= 'A' && ch <= 'Z')
            ch += 'a' - 'A';
    return result;
}

std::string WireName(std::string name)
{
    for (char& ch : name)
        if (static_cast<unsigned char>(ch) < 32 || ch == '|')
            ch = ' ';
    if (name.size() > 140)
    {
        size_t end = 140;
        while ((static_cast<unsigned char>(name[end]) & 0xC0) == 0x80)
            --end;
        name.resize(end);
    }
    return name;
}

template <typename... Args>
void Send(Player* player, Acore::FormatStringView format, Args&&... args)
{
    std::string full(Prefix);
    full += Acore::StringFormat(format, std::forward<Args>(args)...);
    WorldPacket packet;
    ChatHandler::BuildChatPacket(packet, CHAT_MSG_WHISPER, LANG_ADDON, player, player, full);
    player->GetSession()->SendPacket(&packet);
}

bool Number(std::string_view field, uint32& value)
{
    if (field.empty())
        return false;
    auto const result = std::from_chars(field.data(), field.data() + field.size(), value);
    return result.ec == std::errc{} && result.ptr == field.data() + field.size();
}

std::vector<std::string_view> Split(std::string_view value)
{
    std::vector<std::string_view> fields;
    for (;;)
    {
        size_t const pos = value.find('\t');
        fields.push_back(value.substr(0, pos));
        if (pos == value.npos)
            return fields;
        value.remove_prefix(pos + 1);
    }
}

bool VendorEntry(uint32 entry)
{
    return entry == RewardsVendor || entry == GadgetVendor;
}

Creature* CheckVendor(Player* player, ObjectGuid guid)
{
    if (!player->IsInWorld() || !player->IsAlive() || player->IsInCombat() ||
        player->IsBeingTeleported() || player->GetTradeData())
        return nullptr;
    Creature* vendor = player->GetNPCIfCanInteractWith(guid, UNIT_NPC_FLAG_VENDOR);
    if (!vendor || !VendorEntry(vendor->GetEntry()))
        return nullptr;
    auto const conditions = sConditionMgr->GetConditionsForNotGroupedEntry(
        CONDITION_SOURCE_TYPE_GOSSIP_HELLO, vendor->GetEntry());
    return sConditionMgr->IsObjectMeetToConditions(player, vendor, conditions) ? vendor : nullptr;
}

bool Allowed(Player const* player, Entry const& row, uint32 vendor)
{
    if ((row.tab == 1 ? RewardsVendor : GadgetVendor) != vendor)
        return false;
    TeamId const team = player->GetTeamId(true);
    return row.side == 0 || (row.side == 1 && team == TEAM_ALLIANCE) ||
        (row.side == 2 && team == TEAM_HORDE);
}

void Balance(Player* player, Session const& session)
{
    Send(player, "BAL\t{}\t{}\t{}", session.token, player->GetItemCount(Bonzo), player->GetItemCount(Bedlam));
}

void Browse(Player* player, Session& session, uint32 vendor, uint32 request,
    uint32 tab, uint32 page, uint32 quality, std::string_view filter, uint32 usableOnly, uint32 sortMode)
{
    std::string const search = Fold(filter);
    std::vector<Entry const*> matches;
    for (Entry const& row : Catalog)
        if (row.tab == tab && Allowed(player, row, vendor) && (!quality || row.quality + 1 == quality) &&
            (!usableOnly || row.reqLevel <= player->GetLevel()) &&
            row.searchName.find(search) != std::string::npos)
            matches.push_back(&row);

    // Catalog is already sorted by name then item; stable_sort keeps that as the tie-break.
    if (sortMode)
        std::stable_sort(matches.begin(), matches.end(), [sortMode](Entry const* a, Entry const* b)
        {
            switch (sortMode)
            {
                case 1: return a->ilvl > b->ilvl;
                case 2: return a->ilvl < b->ilvl;
                case 3: return a->price < b->price;
                case 4: return a->price > b->price;
                case 5: return a->quality > b->quality;
                case 6: return a->reqLevel < b->reqLevel;
                default: return false;
            }
        });

    size_t const last = matches.empty() ? 0 : (matches.size() - 1) / PageSize;
    size_t const actualPage = std::min<size_t>(page, last);
    size_t const first = actualPage * PageSize;
    size_t const end = std::min(first + PageSize, matches.size());
    session.offered.clear();
    Send(player, "PAGE\t{}\t{}\t{}\t{}\t{}\t{}", session.token, request, tab, actualPage, matches.size(), end - first);
    for (size_t i = first; i < end; ++i)
    {
        Entry const& row = *matches[i];
        session.offered.push_back(row.item);
        Send(player, "ROW\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}", session.token, request, row.item,
            row.currency, row.price, row.quality, row.ilvl, row.preview, row.spell, row.name);
    }
    Send(player, "END\t{}\t{}", session.token, request);
    Balance(player, session);
}

char const* Buy(Player* player, Session& session, uint32 vendor, uint32 item)
{
    auto const found = ByItem.find(item);
    if (found == ByItem.end() ||
        std::find(session.offered.begin(), session.offered.end(), item) == session.offered.end())
        return "unlisted";
    Entry const& row = Catalog[found->second];
    if (!Allowed(player, row, vendor))
        return "unlisted";
    if (row.spell && (player->HasSpell(row.spell) || player->HasItemCount(item, 1, true)))
        return "known";
    if (player->GetDigitalInventory().Failed())
        return "storage";
    if (!player->HasItemCount(row.currency, row.price))
        return "funds";

    ItemPosCountVec destination;
    if (player->CanStoreNewItem(NULL_BAG, NULL_SLOT, destination, item, 1) != EQUIP_ERR_OK)
        return "bags";

    // A full bag fails above, even if payment would empty a stack. Grant first so a failed item allocation
    // cannot consume payment. Both operations run in the same world-thread handler, outside an active trade.
    Item* purchase = player->StoreNewItem(destination, item, true);
    if (!purchase)
        return "storage";
    player->DestroyItemCount(row.currency, row.price, true);
    auto transaction = CharacterDatabase.BeginTransaction();
    player->SaveInventoryAndGoldToDB(transaction);
    CharacterDatabase.CommitTransaction(transaction);
    player->SendNewItem(purchase, 1, true, false);
    return "ok";
}

class ShopWorld final : public WorldScript
{
public:
    ShopWorld() : WorldScript("AetheriaManastormShopWorld", {WORLDHOOK_ON_STARTUP}) { }

    void OnStartup() override
    {
        if (!sObjectMgr->GetItemTemplate(Bonzo) || !sObjectMgr->GetItemTemplate(Bedlam))
            return;
        QueryResult result = WorldDatabase.Query(
            "SELECT item, tab, side, currency, price FROM aetheria_manastorm_shop ORDER BY item");
        if (!result)
        {
            LOG_INFO("server.loading", "Aetheria shop: catalog absent or empty, shop disabled");
            return;
        }
        size_t skipped = 0;
        do
        {
            Field* f = result->Fetch();
            Entry row{};
            row.item = f[0].Get<uint32>();
            row.tab = f[1].Get<uint8>();
            row.side = f[2].Get<uint8>();
            row.currency = f[3].Get<uint32>();
            row.price = f[4].Get<uint32>();
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(row.item);
            if (!proto || row.tab < 1 || row.tab > 6 || row.side > 2 || !row.price ||
                (row.currency != Bonzo && row.currency != Bedlam) || row.item == Bonzo || row.item == Bedlam ||
                (row.tab == 1 ? (proto->Class != ITEM_CLASS_MISC || proto->SubClass != 5) :
                    (proto->Class != ITEM_CLASS_ARMOR || row.currency != Bonzo)))
            {
                ++skipped;
                continue;
            }
            if (row.tab == 1)
            {
                if (proto->Spells[0].SpellId != 483 && proto->Spells[0].SpellId != 55884)
                {
                    ++skipped;
                    continue;
                }
                row.spell = proto->Spells[1].SpellId > 0 ? static_cast<uint32>(proto->Spells[1].SpellId) : 0;
                SpellInfo const* info = row.spell ? sSpellMgr->GetSpellInfo(row.spell) : nullptr;
                if (!info)
                {
                    ++skipped;
                    continue;
                }
                for (auto const& effect : info->GetEffects())
                    if (effect.ApplyAuraName == SPELL_AURA_MOUNTED && effect.MiscValue > 0 &&
                        sObjectMgr->GetCreatureTemplate(effect.MiscValue))
                    {
                        row.preview = effect.MiscValue;
                        break;
                    }
                if (!row.preview)
                {
                    ++skipped;
                    continue;
                }
            }
            row.quality = proto->Quality;
            row.ilvl = proto->ItemLevel;
            row.reqLevel = proto->RequiredLevel;
            row.name = WireName(proto->Name1);
            row.searchName = Fold(row.name);
            Catalog.push_back(std::move(row));
        } while (result->NextRow());

        std::sort(Catalog.begin(), Catalog.end(), [](Entry const& a, Entry const& b)
        {
            if (a.searchName != b.searchName)
                return a.searchName < b.searchName;
            return a.item < b.item;
        });
        for (size_t i = 0; i < Catalog.size(); ++i)
            ByItem.emplace(Catalog[i].item, i);
        LOG_INFO("server.loading", "Aetheria shop: loaded {} catalog rows, skipped {}", Catalog.size(), skipped);
    }
};

class ShopGossip final : public AllCreatureScript
{
public:
    ShopGossip() : AllCreatureScript("AetheriaManastormShopGossip") { }

    bool CanCreatureGossipHello(Player* player, Creature* vendor) override
    {
        if (Catalog.empty() || !VendorEntry(vendor->GetEntry()) ||
            !vendor->HasNpcFlag(UNIT_NPC_FLAG_GOSSIP))
            return false;

        player->PrepareGossipMenu(vendor, vendor->GetGossipMenuId(), true);
        AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "Browse the Manastorm collection.", ShopSender, ShopAction);
        player->SendPreparedGossip(vendor);
        return true;
    }

    bool CanCreatureGossipSelect(Player* player, Creature* vendor, uint32 sender, uint32 action) override
    {
        if (!VendorEntry(vendor->GetEntry()) || sender != ShopSender || action != ShopAction)
            return false;
        if (Catalog.empty() || !CheckVendor(player, vendor->GetGUID()))
            return true;
        if (++NextToken == 0)
            ++NextToken;
        auto const now = GameTime::GetGameTimeMS();
        Session& session = Sessions.insert_or_assign(player->GetGUID(),
            Session{vendor->GetGUID(), NextToken, 0, now + SessionLength, now, {}}).first->second;
        CloseGossipMenuFor(player);
        Send(player, "OPEN\t{}\t{}", session.token, vendor->GetEntry() == RewardsVendor ? 1 : 2);
        Balance(player, session);
        return true;
    }
};

class ShopChat final : public PlayerScript
{
public:
    ShopChat() : PlayerScript("AetheriaManastormShopChat",
        {PLAYERHOOK_CAN_PLAYER_USE_PRIVATE_CHAT, PLAYERHOOK_ON_LOGOUT}) { }

    void OnPlayerLogout(Player* player) override
    {
        Sessions.erase(player->GetGUID());
    }

    bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 lang, std::string& msg, Player* receiver) override
    {
        if (type != CHAT_MSG_WHISPER || lang != LANG_ADDON || receiver != player || !msg.starts_with(Prefix))
            return true;

        std::string_view payload(msg);
        payload.remove_prefix(Prefix.size());
        if (payload.size() > 120)
            return false;
        auto const fields = Split(payload);
        uint32 token = 0, request = 0;
        if (fields.size() < 3 || !Number(fields[1], token) || !Number(fields[2], request))
            return false;
        auto it = Sessions.find(player->GetGUID());
        if (it == Sessions.end() || token != it->second.token || request <= it->second.lastRequest)
            return false;
        if (fields[0] == "CLOSE" && fields.size() == 3)
        {
            Sessions.erase(it);
            return false;
        }
        Session& session = it->second;
        auto const now = GameTime::GetGameTimeMS();
        if (now < session.nextRequest)
        {
            Send(player, "ERR\t{}\t{}\tbusy", token, request);
            return false;
        }
        session.nextRequest = now + RequestInterval;
        session.lastRequest = request;
        Creature* vendor = now < session.expires ? CheckVendor(player, session.vendor) : nullptr;
        if (!vendor)
        {
            Sessions.erase(it);
            Send(player, "ERR\t{}\t{}\tclosed", token, request);
            return false;
        }

        uint32 item = 0, tab = 0, page = 0, quality = 0, usable = 0, sortMode = 0;
        if (fields[0] == "LIST" && (fields.size() == 7 || fields.size() == 9) && Number(fields[3], tab) &&
            Number(fields[4], page) && Number(fields[5], quality) && fields[6].size() <= 48 &&
            tab >= 1 && tab <= 6 && quality <= 8 &&
            (fields.size() == 7 || (Number(fields[7], usable) && Number(fields[8], sortMode) &&
                usable <= 1 && sortMode <= 6)))
            Browse(player, session, vendor->GetEntry(), request, tab, page, quality, fields[6], usable, sortMode);
        else if (fields[0] == "BUY" && fields.size() == 4 && Number(fields[3], item))
        {
            char const* outcome = Buy(player, session, vendor->GetEntry(), item);
            Send(player, "RESULT\t{}\t{}\t{}", token, request, outcome);
            Balance(player, session);
        }
        return false;
    }
};
}

void Addmod_aetheria_manastorm_shopScripts()
{
    new ShopWorld();
    new ShopGossip();
    new ShopChat();
}
