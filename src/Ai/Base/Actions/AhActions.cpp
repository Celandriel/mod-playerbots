/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "AhActions.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>

#include "BotAHUtil.h"
#include "BudgetValues.h"
#include "Event.h"
#include "ItemPackets.h"
#include "ItemUsageValue.h"
#include "Log.h"
#include "Mail.h"
#include "PlayerbotOperations.h"
#include "PlayerbotUtils.h"
#include "PlayerbotWorldThreadProcessor.h"
#include "Playerbots.h"
#include "StatsWeightCalculator.h"

bool IsItemSellableOnAh(PlayerbotAI* botAI, Item* item)
{
    if (!item || !item->CanBeTraded() || item->GetUInt32Value(ITEM_FIELD_DURATION))
        return false;

    ItemTemplate const* proto = item->GetTemplate();
    if (!proto || proto->HasFlag(ITEM_FLAG_CONJURED) || !BotAuctionUtils::IsAuctionableGear(proto))
        return false;

    if (proto->Bonding == BIND_WHEN_PICKED_UP || proto->Bonding == BIND_QUEST_ITEM)
        return false;

    uint32 const entry = item->GetEntry();
    if (sPlayerbotAIConfig.IsInAuctionHouseExcludedItemList(entry) || !sBotAHUtil.GetPolicy(entry).sellable)
        return false;

    // Expensive check last.
    return botAI->GetAiObjectContext()->GetValue<ItemUsage>("item usage", entry)->Get() == ITEM_USAGE_AH;
}

bool HasCollectableAuctionMail(Player* bot)
{
    bool const hasBagSpace = bot->GetFreeInventorySpace() > 0;
    time_t const now = time(nullptr);
    for (Mail const* mail : bot->GetMails())
    {
        if (mail->messageType != MAIL_AUCTION || mail->state == MAIL_STATE_DELETED || mail->deliver_time > now)
            continue;

        if (mail->money || (hasBagSpace && mail->HasItems()))
            return true;
    }

    return false;
}

bool AhSellAction::PostAuctionSell(Item* item, ItemTemplate const* proto, ObjectGuid const& auctioneerGuid,
    uint32 auctioneerFaction, PlayerbotAuctionItemPolicy const& policy, uint32 itemCount, uint32 unitPrice,
    PlayerbotAuctionMarketSnapshot const& marketSnapshot)
{
    if (policy.undercutChance && urand(1, 100) <= policy.undercutChance)
    {
        uint32 minPct = std::max<uint32>(100, sPlayerbotAIConfig.AuctionHouseUndercutMinPct);
        uint32 maxPct = std::max<uint32>(minPct, sPlayerbotAIConfig.AuctionHouseUndercutMaxPct);
        uint32 anchorUnitPrice = marketSnapshot.HasData() ? marketSnapshot.minUnitBuyout : unitPrice;
        unitPrice = BotAuctionUtils::RoundAuctionPrice(
            double(anchorUnitPrice) * 100.0 / urand(minPct, maxPct));
    }

    uint32 startBid = std::max<uint32>(sPlayerbotAIConfig.AuctionHouseMinBidPrice,
        BotAuctionUtils::RoundAuctionPrice(double(itemCount) * unitPrice * policy.minBidPct / 100.0));
    uint32 minBuyoutPct = std::max<uint32>(100, policy.buyoutMinPct);
    uint32 maxBuyoutPct = std::max<uint32>(minBuyoutPct, policy.buyoutMaxPct);
    uint32 buyout = BotAuctionUtils::RoundAuctionPrice(double(startBid) * urand(minBuyoutPct, maxBuyoutPct) / 100.0);
    if (buyout <= startBid)
        buyout = startBid + 1;

    uint32 etime = uint32(12 * HOUR / MINUTE);

    WorldPacket packet(CMSG_AUCTION_SELL_ITEM);
    packet << auctioneerGuid;
    packet << uint32(1);
    packet << item->GetGUID();
    packet << itemCount;
    packet << startBid;
    packet << buyout;
    packet << etime;

    auto op = std::make_unique<AuctionPacketOperation>(
        bot->GetGUID(), auctioneerGuid, std::move(packet));

    if (!PlayerbotWorldThreadProcessor::instance().QueueOperation(std::move(op)))
        return false;

    // Invalidate cache so the next pricing pass re-queries and includes this
    // freshly posted listing.
    sBotAHUtil.InvalidateMarketSnapshot(proto->ItemId, auctioneerFaction);
    return true;
}

bool AhSellAction::QueueMarketQuery(ItemTemplate const* proto, ObjectGuid const& auctioneerGuid)
{
    WorldPacket queryPacket(CMSG_AUCTION_LIST_ITEMS);
    queryPacket << auctioneerGuid;
    queryPacket << uint32(0);                    // listfrom (page 0)
    queryPacket << std::string(proto->Name1);    // name filter
    queryPacket << uint8(0);                     // levelMin
    queryPacket << uint8(0);                     // levelMax
    queryPacket << uint32(0xFFFFFFFF);           // inventoryType (any)
    queryPacket << uint32(0xFFFFFFFF);           // itemClass (any)
    queryPacket << uint32(0xFFFFFFFF);           // itemSubClass (any)
    queryPacket << uint32(0xFFFFFFFF);           // quality (any)
    queryPacket << uint8(0);                     // usable only = false
    queryPacket << uint8(0);                     // getAll = false
    queryPacket << uint8(0);                     // no sort keys

    auto queryOp = std::make_unique<AuctionPacketOperation>(
        bot->GetGUID(), auctioneerGuid, std::move(queryPacket));
    return PlayerbotWorldThreadProcessor::instance().QueueOperation(std::move(queryOp));
}

Item* AhSellAction::FindSellableItem(uint32 entry, uint32& sellableCount)
{
    sellableCount = 0;

    // Bags only: GetItemByEntry also returns equipped items.
    for (Item* item : botAI->GetInventoryItems())
    {
        if (!item || item->GetEntry() != entry || !IsItemSellableOnAh(botAI, item))
            continue;

        uint32 const totalCount = bot->GetItemCount(entry, true);
        uint32 const keepCount = ItemUsageValue(botAI).GetMaterialReserve(item->GetTemplate());
        if (totalCount <= keepCount)
            return nullptr;

        sellableCount = totalCount - keepCount;
        return item;
    }

    return nullptr;
}

bool AhSellAction::Execute(Event /*event*/)
{
    if (!sPlayerbotAIConfig.EnableAuctionHouseBotting)
        return false;

    auto& sellList = AI_VALUE(AhListMap&, "ah sell list");
    if (sellList.empty())
        return false;

    GuidVector npcs = AI_VALUE(GuidVector, "nearest npcs");
    Creature* auctioneer = ai::npc::FindNpcByFlag(bot, UNIT_NPC_FLAG_AUCTIONEER, npcs);
    if (!auctioneer)
        return false;

    ObjectGuid auctioneerGuid = auctioneer->GetGUID();
    uint32 auctioneerFaction = auctioneer->GetFaction();
    time_t const now = time(nullptr);

    uint32 readyItem = 0;
    uint32 idleItem = 0;
    bool searchInFlight = false;

    for (auto& [itemEntry, state] : sellList)
    {
        if (state.status == AhStatus::Cooldown && now >= state.retryAfter)
            state = AhItemState{};

        switch (state.status)
        {
            case AhStatus::Watch:
                // Post one item at a time, because the core does not name the item when a post fails.
                if (now - state.changedAt <= AH_RESPONSE_TIMEOUT_SECONDS)
                    return false;

                state.StartCooldown(now, AH_SELL_COOLDOWN_SECONDS);
                break;
            case AhStatus::PendingCheck:
                // An empty result makes the item post at the template price.
                if (now - state.changedAt > AH_RESPONSE_TIMEOUT_SECONDS)
                {
                    sBotAHUtil.StoreMarketSnapshot(itemEntry, auctioneerFaction, PlayerbotAuctionMarketSnapshot{});
                    state.status = AhStatus::Complete;
                    state.changedAt = now;
                }
                else
                    searchInFlight = true;
                break;
            case AhStatus::Complete:
                if (!readyItem)
                    readyItem = itemEntry;
                break;
            case AhStatus::Idle:
                if (!idleItem)
                    idleItem = itemEntry;
                break;
            default:
                break;
        }
    }

    if (!readyItem && searchInFlight)
        return false;

    uint32 const entry = readyItem ? readyItem : idleItem;
    if (!entry)
        return false;

    uint32 sellableCount = 0;
    Item* item = FindSellableItem(entry, sellableCount);
    if (!item)
    {
        sellList.erase(entry);
        return false;
    }

    AhItemState& state = sellList[entry];
    ItemTemplate const* proto = item->GetTemplate();
    PlayerbotAuctionItemPolicy policy = sBotAHUtil.GetPolicy(entry);

    // Roll once per post, not once per tick.
    if (state.status == AhStatus::Idle && urand(1, 100) > policy.chanceToSell)
    {
        state.StartCooldown(now, AH_SELL_COOLDOWN_SECONDS);
        return false;
    }

    uint32 unitPrice = 0;
    PlayerbotAuctionMarketSnapshot marketSnapshot;
    BotAuctionUtils::AuctionPriceStatus priceStatus =
        sBotAHUtil.GetAuctionPrice(bot, proto, auctioneerFaction, unitPrice, &marketSnapshot);

    if (priceStatus == BotAuctionUtils::AuctionPriceStatus::NoData)
    {
        if (!QueueMarketQuery(proto, auctioneerGuid))
        {
            state.StartCooldown(now, AH_SELL_COOLDOWN_SECONDS);
            return false;
        }

        state.status = AhStatus::PendingCheck;
        state.changedAt = now;
        return true;
    }

    uint32 const itemCount = std::min(BotAuctionUtils::GetAuctionStackCount(item, policy), sellableCount);
    if (!itemCount ||
        !PostAuctionSell(item, proto, auctioneerGuid, auctioneerFaction, policy, itemCount, unitPrice, marketSnapshot))
    {
        state.StartCooldown(now, AH_SELL_COOLDOWN_SECONDS);
        return false;
    }

    // AhCommandResultAction changes the state when the core answers.
    state.status = AhStatus::Watch;
    state.changedAt = now;
    return true;
}

// FindEquipSlot can return the other slot of a ring, trinket or weapon pair.
static uint8 GetFirstSlotOfPair(uint8 slot)
{
    switch (slot)
    {
        case EQUIPMENT_SLOT_FINGER2:
            return EQUIPMENT_SLOT_FINGER1;
        case EQUIPMENT_SLOT_TRINKET2:
            return EQUIPMENT_SLOT_TRINKET1;
        case EQUIPMENT_SLOT_OFFHAND:
            return EQUIPMENT_SLOT_MAINHAND;
        default:
            return slot;
    }
}

void AhSearchResultAction::ParseAuctionPacket(WorldPacket& p, uint32 gearBudget, uint32 auctioneerFaction,
                                              uint8 targetSlot, std::vector<AhItem>& buyCandidates)
{
    uint32 count;
    p >> count;

    // An empty response does not name its item. The timeout in AhSellAction handles it.
    if (!count)
        return;

    auto& sellList = AI_VALUE(AhListMap&, "ah sell list");
    buyCandidates.reserve(std::min<uint32>(count, MAX_AUCTIONS_PER_PAGE));

    // Per-item aggregation for cache write-through.
    struct Aggregate { uint32 minUnit = 0; uint64 totalUnit = 0; uint32 sampleCount = 0; };
    std::unordered_map<uint32, Aggregate> perItem;

    for (uint32 i = 0; i < count; ++i)
    {
        uint32 auctionId, itemEntry;
        p >> auctionId >> itemEntry;

        // Skip enchant data (MAX_INSPECTED_ENCHANTMENT_SLOT * 3 uint32s)
        for (uint8 j = 0; j < MAX_INSPECTED_ENCHANTMENT_SLOT; ++j)
        {
            uint32 enchantId, enchantDuration, enchantCharges;
            p >> enchantId >> enchantDuration >> enchantCharges;
        }

        int32 randomPropertyId;
        uint32 suffixFactor, itemCount;
        int32 spellCharges;
        uint32 flags;
        ObjectGuid ownerGuid;
        uint32 startbid, minOutbid, buyout, timeLeft;
        ObjectGuid bidderGuid;
        uint32 currentBid;

        p >> randomPropertyId >> suffixFactor >> itemCount >> spellCharges >> flags;
        p >> ownerGuid >> startbid >> minOutbid >> buyout >> timeLeft;
        p >> bidderGuid >> currentBid;

        if (buyout && itemCount)
        {
            uint32 unitBuyout = std::max<uint32>(1, buyout / itemCount);
            Aggregate& aggregate = perItem[itemEntry];
            if (!aggregate.minUnit || unitBuyout < aggregate.minUnit)
                aggregate.minUnit = unitBuyout;

            aggregate.totalUnit += unitBuyout;
            ++aggregate.sampleCount;
        }

        if (targetSlot == NULL_SLOT || ownerGuid == bot->GetGUID() || bidderGuid == bot->GetGUID())
            continue;

        // minOutbid is the increment over the current bid, not a price.
        uint32 const bidPrice = currentBid ? currentBid + minOutbid : startbid;
        bool const canBuyout = buyout && buyout <= gearBudget;
        if (!canBuyout && (!bidPrice || bidPrice > gearBudget))
            continue;

        ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemEntry);
        if (!proto || bot->CanUseItem(proto) != EQUIP_ERR_OK)
            continue;

        uint8 const itemSlot = botAI->FindEquipSlot(proto, NULL_SLOT, true);
        if (GetFirstSlotOfPair(itemSlot) != GetFirstSlotOfPair(targetSlot))
            continue;

        buyCandidates.push_back({auctionId, itemEntry, randomPropertyId, canBuyout ? buyout : bidPrice, canBuyout});
    }

    // Write-through to cache.
    time_t now = time(nullptr);
    for (auto const& keyValue : perItem)
    {
        PlayerbotAuctionMarketSnapshot snapshot;
        snapshot.minUnitBuyout = keyValue.second.minUnit;
        snapshot.avgUnitBuyout = keyValue.second.sampleCount
            ? uint32(keyValue.second.totalUnit / keyValue.second.sampleCount) : 0;
        snapshot.sampleCount = keyValue.second.sampleCount;
        sBotAHUtil.StoreMarketSnapshot(keyValue.first, auctioneerFaction, snapshot);

        auto stateItr = sellList.find(keyValue.first);
        if (stateItr != sellList.end() && stateItr->second.status == AhStatus::PendingCheck)
        {
            stateItr->second.status = AhStatus::Complete;
            stateItr->second.changedAt = now;
        }
    }
}

AhItem const* AhSearchResultAction::PickBestUpgrade(std::vector<AhItem> const& buyCandidates)
{
    StatsWeightCalculator calculator(bot);
    calculator.SetItemSetBonus(false);
    calculator.SetOverflowPenalty(false);

    std::vector<std::pair<float, AhItem const*>> scored;
    scored.reserve(buyCandidates.size());
    for (AhItem const& candidate : buyCandidates)
    {
        float const score = calculator.CalculateItem(candidate.itemEntry, candidate.randomPropertyId);
        if (score > 0.0f)
            scored.emplace_back(score, &candidate);
    }

    std::sort(scored.begin(), scored.end(),
              [](auto const& left, auto const& right)
              {
                  if (left.first != right.first)
                      return left.first > right.first;
                  return left.second->price < right.second->price;
              });

    // The comparison with the equipped item is expensive, so check only the best candidates.
    constexpr std::size_t maxUpgradeChecks = 5;
    for (std::size_t i = 0; i < std::min(scored.size(), maxUpgradeChecks); ++i)
    {
        AhItem const* candidate = scored[i].second;
        std::string const qualifier =
            std::to_string(candidate->itemEntry) + "," + std::to_string(candidate->randomPropertyId);
        ItemUsage const usage = AI_VALUE2(ItemUsage, "item upgrade", qualifier);
        if (usage == ITEM_USAGE_EQUIP || usage == ITEM_USAGE_REPLACE)
            return candidate;
    }

    return nullptr;
}

bool AhSearchResultAction::PostAuctionBid(AhItem const& candidate, ObjectGuid auctioneerGuid, uint32 auctioneerFaction)
{
    WorldPacket bidPacket(CMSG_AUCTION_PLACE_BID);
    bidPacket << auctioneerGuid;
    bidPacket << candidate.auctionId;
    bidPacket << candidate.price;

    auto op = std::make_unique<AuctionPacketOperation>(
        bot->GetGUID(), auctioneerGuid, std::move(bidPacket));
    if (!PlayerbotWorldThreadProcessor::instance().QueueOperation(std::move(op)))
        return false;

    sBotAHUtil.InvalidateMarketSnapshot(candidate.itemEntry, auctioneerFaction);

    LOG_DEBUG("playerbots", "[AH Buy] Bot {} {} item {} for {}", bot->GetName(),
              candidate.isBuyout ? "buys out" : "bids on", candidate.itemEntry, candidate.price);
    return true;
}

bool AhSearchResultAction::Execute(Event event)
{
    if (!sPlayerbotAIConfig.EnableAuctionHouseBotting)
        return false;

    WorldPacket p(event.getPacket());
    if (p.empty())
        return false;

    p.rpos(0);

    GuidVector npcs = AI_VALUE(GuidVector, "nearest npcs");
    Creature* auctioneer = ai::npc::FindNpcByFlag(bot, UNIT_NPC_FLAG_AUCTIONEER, npcs);
    if (!auctioneer)
        return false;

    // Only one slot search runs at a time, so this response belongs to the pending slot.
    auto& buyList = AI_VALUE(AhListMap&, "ah buy list");
    auto pendingItr = std::find_if(buyList.begin(), buyList.end(), [](auto const& slotState)
                                   { return slotState.second.status == AhStatus::PendingCheck; });
    uint8 const targetSlot = pendingItr != buyList.end() ? static_cast<uint8>(pendingItr->first) : NULL_SLOT;

    uint32 const gearBudget = AI_VALUE2(uint32, "free money for", uint32(NeedMoneyFor::gear));
    std::vector<AhItem> buyCandidates;
    ParseAuctionPacket(p, gearBudget, auctioneer->GetFaction(), targetSlot, buyCandidates);

    if (targetSlot == NULL_SLOT)
        return false;

    time_t const now = time(nullptr);
    AhItemState& state = pendingItr->second;
    AhItem const* best = PickBestUpgrade(buyCandidates);
    if (!best || !PostAuctionBid(*best, auctioneer->GetGUID(), auctioneer->GetFaction()))
    {
        state.StartCooldown(now, AH_BUY_SLOT_COOLDOWN_SECONDS);
        return true;
    }

    state.status = AhStatus::Watch;
    state.auctionId = best->auctionId;
    state.changedAt = now;
    state.retryAfter = now + AH_RESPONSE_TIMEOUT_SECONDS;
    return true;
}

bool AhCommandResultAction::Execute(Event event)
{
    if (!sPlayerbotAIConfig.EnableAuctionHouseBotting)
        return false;

    WorldPacket p(event.getPacket());
    if (p.size() < 12)
        return false;
    p.rpos(0);

    uint32 auctionId, action, errorCode;
    p >> auctionId >> action >> errorCode;

    time_t const now = time(nullptr);

    if (action == AUCTION_SELL_ITEM)
    {
        for (auto& [itemEntry, state] : AI_VALUE(AhListMap&, "ah sell list"))
        {
            if (state.status != AhStatus::Watch)
                continue;

            // The bot can have more stacks of the item, so do not start a cooldown after a successful post.
            if (errorCode == ERR_AUCTION_OK)
                state = AhItemState{};
            else
                state.StartCooldown(now, AH_SELL_COOLDOWN_SECONDS);

            LOG_DEBUG("playerbots", "[AH Cmd] Bot {} post of item {} finished (err={})", bot->GetName(), itemEntry,
                      errorCode);
            return true;
        }
        return false;
    }

    if (action != AUCTION_PLACE_BID)
        return false;

    for (auto& [slot, state] : AI_VALUE(AhListMap&, "ah buy list"))
    {
        // The core reports a failed bid with auction id 0, so match the unconfirmed bid instead.
        if (state.status != AhStatus::Watch || !state.retryAfter)
            continue;

        if (errorCode == ERR_AUCTION_OK)
            state.retryAfter = 0;
        else
            state.StartCooldown(now, AH_BUY_SLOT_COOLDOWN_SECONDS);

        LOG_DEBUG("playerbots", "[AH Cmd] Bot {} bid for slot {} finished (err={})", bot->GetName(), slot, errorCode);
        return true;
    }

    return false;
}

// ============================================================================
// AhBidderNotificationAction — SMSG_AUCTION_BIDDER_NOTIFICATION
// ============================================================================
// Packet layout (AuctionHouseHandler.cpp:88):
//   uint32 location       (AH faction bucket)
//   uint32 auctionId
//   ObjectGuid bidder     (new top bidder; == bot on win, != bot on outbid)
//   uint32 bidSum
//   uint32 diff           (0 on win, non-zero on outbid — we use bidder GUID instead)
//   uint32 item_template

bool AhBidderNotificationAction::Execute(Event event)
{
    if (!sPlayerbotAIConfig.EnableAuctionHouseBotting)
        return false;

    WorldPacket p(event.getPacket());
    if (p.empty())
        return false;
    p.rpos(0);

    uint32 location, auctionId;
    ObjectGuid bidder;
    p >> location >> auctionId >> bidder;

    auto& buyList = AI_VALUE(AhListMap&, "ah buy list");
    for (auto& kv : buyList)
    {
        if (kv.second.status != AhStatus::Watch || kv.second.auctionId != auctionId)
            continue;

        if (bidder == bot->GetGUID())
        {
            // The item comes by mail. Wait before the next search for this slot.
            kv.second.StartCooldown(time(nullptr), AH_BUY_SLOT_COOLDOWN_SECONDS);

            LOG_DEBUG("playerbots", "[AH Bidder] Bot {} won auctionId={} slot={}",
                      bot->GetName(), auctionId, kv.first);
        }
        else
        {
            kv.second.status = AhStatus::Idle;
            kv.second.auctionId = 0;
            kv.second.changedAt = time(nullptr);
            kv.second.retryAfter = 0;

            LOG_DEBUG("playerbots", "[AH Bidder] Bot {} outbid on auctionId={} slot={}; reset to Idle",
                      bot->GetName(), auctionId, kv.first);
        }
        return true;
    }

    return false;
}
