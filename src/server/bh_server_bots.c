#include "bh_server_bots.h"
#include "bh_server_bot_world.h"
#include "../Network/bh_network_bot_weapon_sim.h"
#include "../Game/Actors/bh_remote_prediction.h"
#include "../Game/Weapons/bh_target_steering.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct BHServerBots
{
    BHServerSession *session;
    BHServerBotWorld world;
    BHBotController ai;
    BHActorRouteContext route;
    BHActorPursuitRouteContext pursuit;
    BHEntity players[BH_NETWORK_PLAYERS];
    BHNetworkBotWeaponSim weapons;
    unsigned long tick;
    uint32_t seed;
    unsigned int count;
};

static BHVec3 subtract(BHVec3 a, BHVec3 b)
{
    return (BHVec3){a.x - b.x, a.y - b.y, a.z - b.z};
}

static BHVec3 advance(BHVec3 a, BHVec3 direction, float scale)
{
    return (BHVec3){a.x + direction.x * scale, a.y + direction.y * scale, a.z + direction.z * scale};
}

static void motion_query(BHEntity *entity, void *packet)
{
    struct { long event; BHVec3 position, velocity, acceleration; } *motion = packet;
    if (motion->event != 3 && motion->event != 16)
        return;
    motion->position = entity->position;
    if (motion->event == 16)
    {
        motion->velocity = entity->velocity;
        motion->acceleration = entity->acceleration;
    }
}

static void clear_player(BHServerBots *owner, unsigned int slot)
{
    BHEntity *entity = owner->players + slot;
    bh_network_bot_weapon_sim_forget(&owner->weapons, slot, entity);
    memset(entity, 0, sizeof(*entity));
    entity->query = motion_query;
    entity->remote.slot = (short)slot;
}

/* A valid gameplay pose confirms the client has finished loading the world. */
static int has_ready_human(const BHServerBots *owner)
{
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
    {
        const BHNetworkPlayer *player = owner->session->game.players + i;
        if (player->active && !player->bot && owner->players[i].remote.newest.world)
            return 1;
    }
    return 0;
}

static void roster(unsigned int slot, void *user)
{
    BHServerBots *owner = user;
    clear_player(owner, slot);
    if (!owner->session->game.players[slot].bot || !owner->session->game.players[slot].active)
        bh_bot_remove(&owner->ai, slot);
    if (owner->session->bots_playing && !has_ready_human(owner))
    {
        owner->session->bots_playing = 0;
        for (unsigned long i = 0; i < owner->world.wire.node_count; ++i)
            owner->world.rooms[i].actors = NULL;
        for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
            if (owner->session->game.players[i].bot)
            {
                clear_player(owner, i);
                bh_bot_remove(&owner->ai, i);
            }
        bh_server_session_reset_bot_scores(owner->session);
    }
}

static void message(void *packet, unsigned long size, void *user)
{
    BHServerBots *owner = user;
    unsigned char *bytes = packet;
    BHWorldGeometry *world = NULL;
    BHPacketStats stats = {0};
    BHPacketReader reader = {.data = bytes, .size = size, .cursor = 10, .stats = &stats};
    BHVec3 position;
    unsigned short tick;
    BHEntity *entity;
    int16_t elapsed;
    if (bytes[0] != 4 || size < BH_NETWORK_POSE_BYTES || bytes[8] >= BH_NETWORK_PLAYERS)
        return;
    entity = owner->players + bytes[8];
    tick = bh_packet_read_u16(bytes + 2);
    elapsed = (int16_t)(tick - entity->remote.newest.tick);
    if (entity->remote.newest.world && elapsed <= 0)
        return;
    if (bh_packet_read_position(&reader, &owner->world.wire, &world, &position) != 1)
        return;
    if (entity->remote.newest.world && elapsed > 0 && elapsed < 30)
        entity->velocity = advance((BHVec3){0}, subtract(position, entity->position), 30.0f / elapsed);
    else
        entity->velocity = (BHVec3){0};
    entity->position = position;
    entity->remote.newest.tick = tick;
    entity->remote.newest.world = entity->world = world;
    entity->remote.pose_flags = bytes[21];
}

static int position_packet(BHServerBots *owner, BHPacketWriter *writer, const BHEntity *entity)
{
    const BHWorldGeometry *world = entity->remote.newest.world;
    return world && bh_packet_write_position(writer, world, (unsigned short)(world - owner->world.worlds),
                                               &entity->position) == 1;
}

static int send_pose(BHServerBots *owner, const BHMultiplayerBot *bot)
{
    const BHEntity *ship = bot->ship;
    unsigned char packet[64], flags = bh_bot_pose_flags(bot);
    unsigned short slot = (unsigned short)bot->slot;
    BHPacketWriter writer;
    unsigned long size;
    return bh_packet_begin(&writer, packet, sizeof(packet), 4, (unsigned short)owner->tick) &&
           bh_packet_write_player_pose(&writer, slot, ship->world, (unsigned short)(ship->world - owner->world.worlds),
                                        &ship->position, &ship->euler, flags,
                                        flags & (BH_REMOTE_POSE_WRECK | BH_REMOTE_POSE_HIDDEN) ? NULL : ship->player.propulsion.channels + 1) &&
           bh_packet_finish(&writer, &size) && bh_network_send_bot(&owner->session->game, slot, packet, size) == 0;
}

static int death_effect(BHServerBots *owner, unsigned int slot, const BHVec3 *position, unsigned char stage)
{
    unsigned char packet[64];
    BHNetworkTransport transport = {&owner->session->game};
    BHPacketWriter writer;
    const BHEntity *ship = owner->ai.slots[slot].ship;
    return bh_packet_begin(&writer, packet, sizeof(packet), BH_NETWORK_DEATH_EFFECT, (unsigned short)owner->tick) &&
           bh_packet_write_position(&writer, ship->world, (unsigned short)(ship->world - owner->world.worlds), position) == 1 &&
           bh_packet_append(&writer, &stage, 1) &&
           bh_network_packet_send(&transport, &writer, 0, 1) == 0;
}

static void damage(void *user, unsigned int slot, unsigned int attacker, uint16_t tick, float severity)
{
    BHServerBots *owner = user;
    BHMultiplayerBot *bot = owner->ai.slots + slot;
    if (!bot->ship || !bot->ship->world || (int16_t)(owner->tick - tick) >= 31)
        return;
    bh_bot_hurt(bot, severity, attacker);
}

static void hit_player(BHServerBots *owner, unsigned int slot, unsigned int attacker, float severity)
{
    BHNetworkGame *game = &owner->session->game;
    BHNetworkTransport transport = {game};
    BHPacketWriter writer;
    unsigned char packet[64], amount = (unsigned char)(severity * 128);
    unsigned short source = (unsigned short)attacker;
    if (game->players[slot].bot)
        damage(owner, slot, attacker, (unsigned short)owner->tick, severity);
    else if (bh_packet_begin(&writer, packet, sizeof(packet), 7, (unsigned short)owner->tick) &&
             position_packet(owner, &writer, owner->players + slot) &&
             bh_packet_append(&writer, &source, sizeof(source)) && bh_packet_append(&writer, &amount, 1))
        bh_network_packet_send(&transport, &writer, game->players[slot].id, 1);
}

static void weapon_hit(void *user, unsigned int owner_slot, const BHWorldHit *hit, float amount)
{
    BHServerBots *owner = user;
    if (hit->kind == BH_WORLD_HIT_ACTOR)
    {
        unsigned int slot = (unsigned short)hit->object.actor->remote.slot;
        if (slot < BH_NETWORK_PLAYERS && amount > 0)
            hit_player(owner, slot, owner_slot, amount);
    }
}

static int attack(BHServerBots *owner, BHMultiplayerBot *bot)
{
    if (!bot->firing)
        return 1;
    unsigned char packet[32];
    unsigned long size;
    if (!bh_packet_build_player_shot(packet, sizeof(packet), (unsigned short)owner->tick, bot->shot, &size) ||
        bh_network_send_bot(&owner->session->game, bot->slot, packet, size) < 0)
        return 0;
    unsigned int target = bot->target_slot;
    return bh_network_bot_weapon_sim_fire(&owner->weapons, bot->slot, bot->shot[3],
        owner->players + bot->slot, target < BH_NETWORK_PLAYERS ? owner->players + target : NULL, bot->ship);
}

static int spawn(BHServerBots *owner, unsigned int slot)
{
    return bh_bot_spawn(&owner->ai, slot, owner->world.starts, &owner->seed);
}

static int step(void *user)
{
    BHServerBots *owner = user;
    BHNetworkGame *game = &owner->session->game;
    unsigned short tick = owner->session->tick;
    unsigned int count = 0;
    owner->tick = tick;
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
        count += game->players[i].active && game->players[i].bot;
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
    {
        BHNetworkPlayer *player = game->players + i;
        if (!player->active && count < owner->count)
        {
            memset(player, 0, sizeof(*player));
            bh_bot_name(game, &owner->seed, player->name);
            player->id = i + 1;
            player->car = (unsigned char)(bh_bot_random(&owner->seed) % BH_NETWORK_CARS);
            player->active = player->bot = 1;
            bh_server_session_roster(i, owner->session);
            ++count;
        }
    }
    if (!has_ready_human(owner))
        return 1;
    owner->session->bots_playing = 1;
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
        if (game->players[i].active && game->players[i].bot && !owner->ai.slots[i].ship && !spawn(owner, i))
            return 0;
    BHBotCandidate targets[BH_NETWORK_PLAYERS] = {0};
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
    {
        const BHNetworkPlayer *player = game->players + i;
        BHEntity *entity = owner->players + i;
        if (!player->active)
            continue;
        if (player->bot)
        {
            BHMultiplayerBot *bot = owner->ai.slots + i;
            if (bh_bot_pose_flags(bot))
                continue;
            targets[i] = (BHBotCandidate){bot->ship, bot->ship->world, bot->ship->position, bot->ship->velocity};
        }
        else if (entity->remote.newest.world && !(entity->remote.pose_flags &
                 (BH_REMOTE_POSE_SHIELD | BH_REMOTE_POSE_WRECK | BH_REMOTE_POSE_HIDDEN)) &&
                 (int16_t)(tick - entity->remote.newest.tick) < 30)
            targets[i] = (BHBotCandidate){entity, entity->world, entity->position, entity->velocity};
    }
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
    {
        BHNetworkPlayer *player = game->players + i;
        BHMultiplayerBot *bot = owner->ai.slots + i;
        BHEntity *entity = owner->players + i;
        unsigned char previous = (unsigned char)entity->remote.pose_flags;
        if (!player->active || !player->bot)
            continue;
        bot->collision_entity = entity;
        int event = bh_bot_tick(&owner->ai, i, targets);
        if (event < 0)
        {
            fprintf(stderr, "Bot %u: original AI failed (route %d, attack %d).\n",
                    i, owner->ai.actors.route.error, owner->ai.actors.attack_error);
            return 0;
        }
        if (event == BH_BOT_TICK_MALFUNCTION || event == BH_BOT_TICK_DIED)
        {
            bh_server_session_death(owner->session, i, bot->killer == i ? BH_NETWORK_PLAYERS : bot->killer);
        }
        if (event == BH_BOT_TICK_RESPAWN && !spawn(owner, i))
            return 0;
        entity->velocity = bot->ship->velocity;
        entity->position = bot->ship->position;
        entity->world = entity->remote.newest.world = bot->ship->world;
        entity->remote.pose_flags = bh_bot_pose_flags(bot);
        if (bh_bot_pose_due(bot, tick, previous, event) &&
            !send_pose(owner, bot))
            return 0;
        if ((event == BH_BOT_TICK_WRECK || event == BH_BOT_TICK_HIDDEN) &&
            !death_effect(owner, i, &bot->ship->position,
                event == BH_BOT_TICK_WRECK ? BH_NETWORK_DEATH_FIRST : BH_NETWORK_DEATH_FINAL))
            return 0;
    }
    for (unsigned long i = 0; i < owner->world.wire.node_count; ++i)
        owner->world.rooms[i].actors = NULL;
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
    {
        BHEntity *entity = owner->players + i;
        BHWorldGeometry *world = entity->remote.newest.world;
        if (game->players[i].active && world && !(entity->remote.pose_flags & BH_REMOTE_POSE_HIDDEN))
        {
            BHPickupRoom *room = owner->world.rooms + (world - owner->world.worlds);
            entity->actor.room_next = room->actors;
            room->actors = entity;
        }
    }
    if (!bh_network_bot_weapon_sim_tick(&owner->weapons))
        return 0;
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
        if (game->players[i].active && game->players[i].bot && !attack(owner, owner->ai.slots + i))
            return 0;
    return 1;
}

BHServerBots *bh_server_bots_load(BHServerSession *session, const BHLevelRecords *records,
                        unsigned int count, int custom)
{
    BHServerBots *owner = calloc(1, sizeof(*owner));
    if (!owner)
        return NULL;
    if (!bh_server_bot_world_load(&owner->world, records, custom))
    {
        bh_server_bots_close(owner);
        return NULL;
    }
    owner->session = session;
    owner->count = count;
    owner->seed = (uint32_t)time(NULL) ^ (uint32_t)session->game.level.fingerprint;
    if (!bh_network_bot_weapon_sim_init(&owner->weapons, &owner->world.collision, weapon_hit, owner, owner->seed))
    {
        bh_server_bots_close(owner);
        return NULL;
    }
    owner->route = (BHActorRouteContext){.rooms = owner->world.rooms, .room_count = owner->world.wire.node_count,
                                         .actor_limit = BH_NETWORK_PLAYERS, .live_tick = &owner->tick};
    owner->pursuit = (BHActorPursuitRouteContext){.route = &owner->route, .navigation = &owner->world.graph};
    if (!bh_bot_controller_init(&owner->ai, &owner->pursuit))
    {
        bh_server_bots_close(owner);
        return NULL;
    }
    owner->ai.collision = &owner->world.collision;
    session->bots = owner;
    session->bot_tick = step;
    session->bot_roster = roster;
    session->bot_message = message;
    session->game.bot_damage = damage;
    session->game.bot_user = owner;
    return owner;
}

void bh_server_bots_close(BHServerBots *owner)
{
    if (!owner)
        return;
    bh_network_bot_weapon_sim_close(&owner->weapons);
    bh_bot_controller_close(&owner->ai);
    bh_server_bot_world_close(&owner->world);
    free(owner);
}
