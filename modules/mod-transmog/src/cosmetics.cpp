/* Esteria backpack appearance tokens and the Cosmetics collection's server transport. */
#include "Transmogrification.h"
#include "CollectionsCatalog.h"
#include "DatabaseEnv.h"
#include "ObjectMgr.h"
#include "SpellMgr.h"
#include "StringConvert.h"
#include "Tokenize.h"
#include "WorldPacket.h"
#include "WorldSession.h"

#include <chrono>
#include <map>
#include <mutex>
#include <unordered_map>

namespace
{
    constexpr char PREFIX[] = "ESTCOS\t";
    std::map<uint32, uint32> appearances; // source cloak -> consumable token, immutable after startup
    struct RequestWindow
    {
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        unsigned count = 0;
    };
    std::mutex requestLock;
    std::recursive_mutex learningLock;
    std::unordered_map<ObjectGuid, RequestWindow> requests;

    void Send(Player* player, std::string const& body)
    {
        WorldPacket packet;
        ChatHandler::BuildChatPacket(packet, CHAT_MSG_WHISPER, LANG_ADDON, player, player, PREFIX + body);
        player->SendDirectMessage(&packet);
    }

    bool Knows(Player* player, uint32 source)
    {
        std::lock_guard<std::recursive_mutex> guard(learningLock);
        auto found = sTransmogrification->collectionCache.find(player->GetSession()->GetAccountId());
        return found != sTransmogrification->collectionCache.end() && found->second.contains(source);
    }

    uint32 Selected(Player* player)
    {
        Item* cloak = player->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_BACK);
        uint32 source = cloak ? sTransmogrification->GetFakeEntry(cloak->GetGUID()) : 0;
        return appearances.contains(source) ? source : 0;
    }

    void SendCollection(Player* player)
    {
        Send(player, "reset");
        std::string chunk;
        for (auto const& [source, token] : appearances)
        {
            if (!Knows(player, source))
                continue;
            std::string id = std::to_string(source);
            if (chunk.size() + id.size() + 1 > 180)
            {
                Send(player, "known\t" + chunk);
                chunk.clear();
            }
            chunk += (chunk.empty() ? "" : ",") + id;
        }
        if (!chunk.empty())
            Send(player, "known\t" + chunk);
        auto sendKnown = [&](auto const& ids, char const* label, auto owns)
        {
            std::string values;
            for (uint32 id : ids)
            {
                if (!owns(id))
                    continue;
                std::string value = std::to_string(id);
                if (values.size() + value.size() + 1 > 180)
                {
                    Send(player, std::string(label) + "\t" + values);
                    values.clear();
                }
                values += (values.empty() ? "" : ",") + value;
            }
            if (!values.empty())
                Send(player, std::string(label) + "\t" + values);
        };
        sendKnown(EsteriaCollections::Weapons, "weapons", [&](uint32 id) { return Knows(player, id); });
        sendKnown(EsteriaCollections::Mounts, "mounts", [&](uint32 id) { return player->HasSpell(id); });
        for (uint32 entry : EsteriaCollections::Hearths)
        {
            Item* item = player->GetItemByEntry(entry);
            bool digital = false;
            if (!item)
                for (Item* stored : player->GetDigitalInventory().Items())
                    if (stored->GetEntry() == entry)
                    {
                        item = stored;
                        digital = true;
                        break;
                    }
            if (item)
                Send(player, "hearth\t" + std::to_string(entry) + "\t" +
                    std::to_string(item->GetGUID().GetCounter()) + "\t" + (digital ? "1" : "0"));
        }
        for (uint8 slot : { uint8(EQUIPMENT_SLOT_MAINHAND), uint8(EQUIPMENT_SLOT_OFFHAND) })
        {
            Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
            uint32 entry = item ? sTransmogrification->GetFakeEntry(item->GetGUID()) : 0;
            Send(player, "weaponselected\t" + std::to_string(slot) + "," + std::to_string(entry));
        }
        Send(player, "selected\t" + std::to_string(Selected(player)));
        Send(player, "done");
    }

    bool AllowRequest(Player* player)
    {
        auto now = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> guard(requestLock);
        auto& window = requests[player->GetGUID()];
        if (now - window.start >= std::chrono::seconds(1))
        {
            window.start = now;
            window.count = 0;
        }
        return ++window.count <= 8;
    }

    class CosmeticsPlayer final : public PlayerScript
    {
    public:
        CosmeticsPlayer() : PlayerScript("EsteriaCosmeticsPlayer", {
            PLAYERHOOK_CAN_PLAYER_USE_PRIVATE_CHAT, PLAYERHOOK_ON_LOGOUT }) { }

        bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 language, std::string& message,
            Player* receiver) override
        {
            if (language != LANG_ADDON || type != CHAT_MSG_WHISPER || receiver != player ||
                message.compare(0, sizeof(PREFIX) - 1, PREFIX))
                return true;
            if (message.size() > 64 || !AllowRequest(player))
                return false;
            auto fields = Acore::Tokenize(std::string_view(message).substr(sizeof(PREFIX) - 1), '\t', true);
            if (fields.size() == 1 && fields[0] == "sync")
                SendCollection(player);
            else if (fields.size() == 2 && fields[0] == "apply")
                Send(player, "err\tBackpack appearances are not available on this server yet.");
            return false;
        }

        void OnPlayerLogout(Player* player) override
        {
            std::lock_guard<std::mutex> guard(requestLock);
            requests.erase(player->GetGUID());
        }
    };


}

void AddSC_esteria_cosmetics()
{
    new CosmeticsPlayer();
}

