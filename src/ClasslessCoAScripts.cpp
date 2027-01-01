/*
 * mod-classless-wildcard
 * Copyright (C) 2026 Dustin Hendrickson
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 */

#include "ClasslessMgr.h"
#include "Config.h"
#include "DatabaseEnv.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SpellInfo.h"

#include <algorithm>
#include <unordered_map>

namespace
{
    // Conquest of Azeroth authored some spells' numbers for level 1 and grows
    // them along one curve (AscensionScalingBase.cpp); cw_coa_spell_scaling
    // names the effects that do. Without it those spells hit for their
    // level 1 value at every level.
    double CoALevelCurve(uint8 level)
    {
        return 0.0267291844060354 + 0.0048541098014737 * level + 0.0001859597762293 * level * level;
    }

    // a pet's spells scale with its owner
    Player const* LevelOwner(Unit const* caster)
    {
        if (!caster)
            return nullptr;

        Player const* player = caster->ToPlayer();
        if (!player)
            if (Unit const* owner = caster->GetOwner())
                player = owner->ToPlayer();

        return player && sClasslessMgr->IsParticipant(const_cast<Player*>(player)) ? player : nullptr;
    }

    // Post-60 power schedule of the CoA kit spells. The CoA kits were authored for levels 1-60, so from level 61 the effects listed in
    // cw_coa_post60_scaling are multiplied by this factor (1.0 at 60; designed from the stock class spells at the same level, see
    // handoffs/2026-11-17-claude-coa-1-80-audit.md). ClasslessWildcard.CoA.Post60Strength (0-2, default 1) scales the part above 1.0.
    // Self-contained on purpose: this file loads its own table and option, so no shared header changes and a rebuild touches one file.
    std::unordered_map<uint32, uint8> s_coaPost60;
    float s_coaPost60Strength = 1.0f;

    void LoadCoAPost60()
    {
        s_coaPost60.clear();
        if (!WorldDatabase.Query("SELECT 1 FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'cw_coa_post60_scaling'"))
            return;
        if (QueryResult result = WorldDatabase.Query("SELECT spell, effect_mask FROM cw_coa_post60_scaling"))
            do
            {
                Field* f = result->Fetch();
                s_coaPost60[f[0].Get<uint32>()] = f[1].Get<uint8>();
            } while (result->NextRow());
    }

    uint8 CoAPost60Mask(uint32 spellId)
    {
        auto itr = s_coaPost60.find(spellId);
        return itr != s_coaPost60.end() ? itr->second : 0;
    }

    double CoAPost60Factor(uint8 level)
    {
        static float const points[][2] = { { 60.0f, 1.00f }, { 65.0f, 1.01f }, { 70.0f, 1.05f }, { 75.0f, 1.28f }, { 80.0f, 1.40f } };
        if (level <= 60)
            return 1.0;
        float factor = points[4][1];
        for (int i = 0; i < 4; ++i)
            if (level <= points[i + 1][0])
            {
                factor = points[i][1] + (points[i + 1][1] - points[i][1]) * (float(level) - points[i][0]) / (points[i + 1][0] - points[i][0]);
                break;
            }
        return 1.0 + double(factor - 1.0f) * double(s_coaPost60Strength);
    }
}

class cw_coa_post60_loader : public WorldScript
{
public:
    cw_coa_post60_loader() : WorldScript("cw_coa_post60_loader", { WORLDHOOK_ON_AFTER_CONFIG_LOAD, WORLDHOOK_ON_STARTUP }) { }

    void OnAfterConfigLoad(bool /*reload*/) override
    {
        s_coaPost60Strength = std::max(0.0f, std::min(2.0f, sConfigMgr->GetOption<float>("ClasslessWildcard.CoA.Post60Strength", 1.0f)));
    }

    void OnStartup() override
    {
        LoadCoAPost60();
    }
};

class cw_coa_scaling : public UnitScript
{
public:
    cw_coa_scaling() : UnitScript("cw_coa_scaling", true, { UNITHOOK_MODIFY_SPELL_EFFECT_BASE_VALUE }) { }

    void ModifySpellEffectBaseValue(Unit const* caster, SpellInfo const* spellInfo, uint8 effectIndex,
                                    float& value) override
    {
        if (!spellInfo || value == 0.0f || effectIndex >= MAX_SPELL_EFFECTS)
            return;
        bool const curve = (sClasslessMgr->CoAScalingMask(spellInfo->Id) & (1 << effectIndex)) != 0;
        bool const post60 = (CoAPost60Mask(spellInfo->Id) & (1 << effectIndex)) != 0;
        if (!curve && !post60)
            return;
        if (Player const* player = LevelOwner(caster))
        {
            if (curve)
                value = float(double(value) * CoALevelCurve(player->GetLevel()));
            else if (player->GetLevel() > 60)
                value = float(double(value) * CoAPost60Factor(player->GetLevel()));
        }
    }
};

void AddClasslessCoAScripts()
{
    new cw_coa_post60_loader();
    new cw_coa_scaling();
}
