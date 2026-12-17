/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef _PLAYERBOT_AHACTIONS_H
#define _PLAYERBOT_AHACTIONS_H

#include <ctime>
#include <unordered_map>
#include <vector>

#include "Action.h"
#include "Common.h"

struct PlayerbotAuctionItemPolicy;
struct PlayerbotAuctionMarketSnapshot;

class Item;
class ObjectGuid;
class Player;
class PlayerbotAI;

struct ItemTemplate;

// Per-item/slot state in the sell/buy action loop.
enum class AhStatus : uint8
{
    Idle,
    PendingCheck,  // a search is in flight
    Watch,         // sell: a post is in flight; buy: a bid is in flight or active
    Complete,      // sell: the price is known, ready to post
    Cooldown,      // no action before retryAfter
};

struct AhItemState
{
    AhStatus status = AhStatus::Idle;
    time_t changedAt = 0;
    time_t retryAfter = 0;  // Cooldown: end of the cooldown. Buy-side Watch: response deadline, 0 = bid confirmed.
    uint32 auctionId = 0;

    void StartCooldown(time_t now, time_t duration)
    {
        status = AhStatus::Cooldown;
        changedAt = now;
        retryAfter = now + duration;
        auctionId = 0;
    }

    [[nodiscard]] bool IsCoolingDown(time_t now) const { return status == AhStatus::Cooldown && now < retryAfter; }
};

constexpr time_t AH_RESPONSE_TIMEOUT_SECONDS = 3;          // longest wait for a search, post or bid response
constexpr time_t AH_LOST_SEARCH_BACKOFF_SECONDS = MINUTE;  // buy slot, after a lost search response
constexpr time_t AH_SELL_COOLDOWN_SECONDS = HOUR;          // sell item, after a rejected post or a failed sell roll
constexpr time_t AH_BUY_SLOT_COOLDOWN_SECONDS = HOUR;      // buy slot, after a purchase or a fruitless search

struct AhItem
{
    uint32 auctionId;
    uint32 itemEntry;
    int32 randomPropertyId;
    uint32 price;
    bool isBuyout;
};

using AhListMap = std::unordered_map<uint32, AhItemState>;

bool IsItemSellableOnAh(PlayerbotAI* botAI, Item* item);

bool HasCollectableAuctionMail(Player* bot);

class AhSellAction : public Action
{
public:
    AhSellAction(PlayerbotAI* botAI) : Action(botAI, "ah sell") {}

    bool Execute(Event event) override;

private:
    bool PostAuctionSell(Item* item, ItemTemplate const* proto, ObjectGuid const& auctioneerGuid,
        uint32 auctioneerFaction, PlayerbotAuctionItemPolicy const& policy, uint32 itemCount, uint32 unitPrice,
        PlayerbotAuctionMarketSnapshot const& marketSnapshot);
    bool QueueMarketQuery(ItemTemplate const* proto, ObjectGuid const& auctioneerGuid);
    // sellableCount is the number of units above the material reserve.
    Item* FindSellableItem(uint32 entry, uint32& sellableCount);
};

class AhSearchResultAction : public Action
{
public:
    AhSearchResultAction(PlayerbotAI* botAI) : Action(botAI, "ah search result") {}

    bool Execute(Event event) override;

private:
    // If targetSlot is NULL_SLOT, the function only stores the prices.
    void ParseAuctionPacket(WorldPacket& p, uint32 gearBudget, uint32 auctioneerFaction, uint8 targetSlot,
                            std::vector<AhItem>& buyCandidates);
    AhItem const* PickBestUpgrade(std::vector<AhItem> const& buyCandidates);
    bool PostAuctionBid(AhItem const& candidate, ObjectGuid auctioneerGuid, uint32 auctioneerFaction);
};

class AhCommandResultAction : public Action
{
public:
    AhCommandResultAction(PlayerbotAI* botAI) : Action(botAI, "ah command result") {}

    bool Execute(Event event) override;
};

class AhBidderNotificationAction : public Action
{
public:
    AhBidderNotificationAction(PlayerbotAI* botAI) : Action(botAI, "ah bidder notification") {}

    bool Execute(Event event) override;
};

#endif
