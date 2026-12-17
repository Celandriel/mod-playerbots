/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#pragma once

#include "Creature.h"
#include "ObjectGuid.h"
#include "Player.h"

namespace ai::npc
{
    inline Creature* FindNpcByFlag(Player* bot, uint32 npcFlag, GuidVector const& candidates)
    {
        if (!bot)
            return nullptr;

        for (ObjectGuid const& guid : candidates)
        {
            if (Creature* creature = bot->GetNPCIfCanInteractWith(guid, npcFlag))
                return creature;
        }

        return nullptr;
    }
}
