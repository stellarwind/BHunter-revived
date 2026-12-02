#include "bh_listen_bots.h"
#include "../Game/Actors/bh_remote_query.h"
#include <string.h>
#include <time.h>

static int publish_pose(BHListenBots *bots, BHMultiplayerBot *bot, unsigned short tick, int send)
{
    BHRemotePackets *packets = bots->messages->packets;
    const BHEntity *ship = bot->ship;
    long index = bh_navigation_find(packets->navigation, ship->world);
    unsigned char packet[64], flags = bh_bot_pose_flags(bot);
    unsigned long size;
    BHPacketWriter writer;
    return index >= 0 && bh_packet_begin(&writer, packet, sizeof(packet), 4, tick) &&
           bh_packet_write_player_pose(&writer, (unsigned short)bot->slot, ship->world, (unsigned short)index,
                                       &ship->position, &ship->euler, flags,
                                       flags & (BH_REMOTE_POSE_WRECK | BH_REMOTE_POSE_HIDDEN) ? NULL : ship->player.propulsion.channels + 1) &&
           bh_packet_finish(&writer, &size) &&
           (!send || bh_network_send_bot(packets->network, bot->slot, packet, size) == 0) &&
           bh_remote_host_message(bots->messages, packet, size, sizeof(packet));
}

static void damage(void *user, unsigned int slot, unsigned int attacker, uint16_t tick, float severity)
{
    BHListenBots *bots = user;
    BHRemotePackets *packets = bots->messages->packets;
    if (slot < BH_NETWORK_PLAYERS && (int16_t)((unsigned short)*packets->simulation_tick - tick) < 31)
        bh_bot_hurt(bots->ai.slots + slot, severity, attacker);
}

static void bot_query(BHEntity *entity, void *packet)
{
    BHRemotePackets *packets = entity->bindings.remote_packets;
    unsigned int slot = (unsigned short)entity->remote.slot;
    if (!packet || !packets || !packets->network || slot >= BH_NETWORK_PLAYERS)
        return;
    BHListenBots *bots = packets->network->bot_user;
    if (!bots || packets->remote[slot] != entity)
        return;
    BHRemoteQueryPacket *query = packet;
    if (query->words[0] == 0 && packets->network->players[slot].bot)
    {
        BHEntity *attacker = query->damage.attacker;
        unsigned int owner;
        for (owner = 0; owner < BH_NETWORK_PLAYERS; ++owner)
            if (attacker && packets->remote[owner] == attacker)
                break;
        if (attacker == packets->local)
            owner = (unsigned int)*packets->local_slot;
        damage(bots, slot, owner, (unsigned short)*packets->simulation_tick, query->damage.severity);
        return;
    }
    if (bots->remote_query[slot])
        bots->remote_query[slot](entity, packet);
}

static void weapon_hit(void *user, unsigned int owner, const BHWorldHit *hit, float amount)
{
    BHListenBots *bots = user;
    BHRemotePackets *packets = bots->messages->packets;
    BHEntity *source = packets->remote[owner], *target = NULL;
    if (!source)
        return;
    if (hit->kind == BH_WORLD_HIT_ACTOR)
        target = hit->object.actor;
    else if (hit->kind == BH_WORLD_HIT_GEOMETRY)
    {
        const BHHomingWorldResponse *binding = bh_homing_world_response(
            &packets->tick->fire->pulse->effects, hit->object.geometry);
        if (binding)
            target = binding->receiver;
    }
    /* Existing player/prop queries route damage to the correct owner. Visual
       shot playback supplies contact effects; it does not own bot damage. */
    if (target && target->query)
    {
        BHRemoteQueryPacket packet = {.damage = {.event = 0, .severity = amount, .attacker = source}};
        target->query(target, &packet);
    }
}

void bh_listen_bots_roster(BHListenBots *bots, unsigned int slot)
{
    if (bots->messages)
    {
        BHEntity *entity = bots->messages->packets->remote[slot];
        bh_network_bot_weapon_sim_forget(&bots->weapons, slot, entity);
        if (entity && entity->query == bot_query)
            entity->query = bots->remote_query[slot];
        bots->remote_query[slot] = NULL;
    }
}

int bh_listen_bots_start(BHListenBots *bots, unsigned int count, BHRemoteMessages *messages,
                              const BHPlayerCameraStart *starts, const BHActorPursuitRouteContext *pursuit)
{
    if (!count || count >= BH_NETWORK_PLAYERS || !bh_bot_controller_init(&bots->ai, pursuit))
        return 0;
    bots->count = count;
    bots->messages = messages;
    bots->ai.collision = messages->packets->tick->world;
    bots->starts = starts;
    bots->random = (uint32_t)time(NULL) ^ (uint32_t)(uintptr_t)bots;
    if (!bh_network_bot_weapon_sim_init(&bots->weapons, messages->packets->tick->world,
                                         weapon_hit, bots, bots->random))
        return 0;
    messages->packets->network->bot_damage = damage;
    messages->packets->network->bot_user = bots;
    return 1;
}

void bh_listen_bots_close(BHListenBots *bots)
{
    if (bots->messages)
    {
        for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
            bh_listen_bots_roster(bots, i);
        bots->messages->packets->network->bot_damage = NULL;
        bots->messages->packets->network->bot_user = NULL;
    }
    bh_network_bot_weapon_sim_close(&bots->weapons);
    bh_bot_controller_close(&bots->ai);
}

static void candidates(BHListenBots *bots, unsigned short tick, BHBotCandidate out[BH_NETWORK_PLAYERS])
{
    BHRemotePackets *packets = bots->messages->packets;
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
    {
        const BHNetworkPlayer *player = packets->network->players + i;
        if (!player->active)
            continue;
        BHEntity *entity;
        BHWorldGeometry *world;
        BHVec3 position;
        if (player->bot)
        {
            BHMultiplayerBot *bot = bots->ai.slots + i;
            if (!bot->ship || bh_bot_pose_flags(bot))
                continue;
            entity = bot->ship;
            world = entity->world;
            position = entity->position;
        }
        else if ((long)i == *packets->local_slot)
        {
            entity = packets->local;
            if (!entity || entity->player.disabled_frames || entity->player.shield_time > 0)
                continue;
            world = entity->world;
            position = entity->position;
        }
        else
        {
            entity = packets->remote[i];
            if (!entity || (entity->remote.pose_flags &
                (BH_REMOTE_POSE_SHIELD | BH_REMOTE_POSE_WRECK | BH_REMOTE_POSE_HIDDEN)) ||
                !bh_remote_predict_position(entity, tick, &position))
                continue;
            world = entity->remote.newest.world;
        }
        out[i] = (BHBotCandidate){entity, world, position, entity->velocity, entity->acceleration};
        if (!player->bot && entity->query)
        {
            struct { long event; BHVec3 position, velocity, acceleration; } motion = {.event = 16};
            entity->query(entity, &motion);
            out[i].position = motion.position;
            out[i].velocity = motion.velocity;
            out[i].acceleration = motion.acceleration;
        }
    }
}

static int report_death(BHListenBots *bots, BHMultiplayerBot *bot, unsigned short tick)
{
    BHRemotePackets *packets = bots->messages->packets;
    unsigned char packet[64], report[2] = {(unsigned char)bot->slot, 255};
    BHPacketWriter writer;
    unsigned long size;
    unsigned int killer = bot->killer;
    if (killer < BH_NETWORK_PLAYERS && killer != bot->slot && packets->network->players[killer].active)
        report[1] = (unsigned char)killer;
    memset(packets->remote[bot->slot]->remote.firing, 0, sizeof(packets->remote[bot->slot]->remote.firing));
    if (!bh_packet_begin(&writer, packet, sizeof(packet), 11, tick) ||
        !bh_packet_append(&writer, report, sizeof(report)) || !bh_packet_finish(&writer, &size) ||
        !bh_remote_host_message(bots->messages, packet, size, sizeof(packet)))
        return 0;
    return 1;
}

static int death_effect(BHListenBots *bots, const BHMultiplayerBot *bot, unsigned short tick, unsigned char stage)
{
    BHRemotePackets *packets = bots->messages->packets;
    unsigned char packet[64];
    unsigned long size;
    BHPacketWriter writer;
    long index = bh_navigation_find(packets->navigation, bot->ship->world);
    return index >= 0 && bh_packet_begin(&writer, packet, sizeof(packet), BH_NETWORK_DEATH_EFFECT, tick) &&
        bh_packet_write_position(&writer, bot->ship->world, (unsigned short)index, &bot->ship->position) == 1 &&
        bh_packet_append(&writer, &stage, 1) && bh_packet_finish(&writer, &size) &&
        bh_remote_host_message(bots->messages, packet, size, sizeof(packet)) &&
        bh_network_send(bots->messages->transport, 0, packet, size, 1) == 0;
}

int bh_listen_bots_tick(BHListenBots *bots, BHNetworkRoster roster, void *user)
{
    BHRemotePackets *packets = bots->messages->packets;
    BHNetworkGame *game = packets->network;
    unsigned short tick = (unsigned short)*packets->simulation_tick;
    unsigned int count = 0;
    for (unsigned int i = 1; i < BH_NETWORK_PLAYERS; ++i)
    {
        count += game->players[i].active && game->players[i].bot;
        if ((!game->players[i].active || !game->players[i].bot) && bots->ai.slots[i].brain)
            bh_bot_remove(&bots->ai, i);
    }
    for (unsigned int i = 1; i < BH_NETWORK_PLAYERS; ++i)
    {
        BHNetworkPlayer *player = game->players + i;
        if (!player->active && count < bots->count)
        {
            memset(player, 0, sizeof(*player));
            bh_bot_name(game, &bots->random, player->name);
            player->car = (unsigned char)(bh_bot_random(&bots->random) % BH_NETWORK_CARS);
            player->id = i + 1;
            if (!bh_bot_spawn(&bots->ai, i, bots->starts, &bots->random))
                return 0;
            player->active = player->bot = 1;
            roster(i, user);
            ++count;
        }
    }
    BHBotCandidate targets[BH_NETWORK_PLAYERS] = {0};
    candidates(bots, tick, targets);
    for (unsigned int i = 1; i < BH_NETWORK_PLAYERS; ++i)
    {
        if (!game->players[i].active || !game->players[i].bot)
            continue;
        bots->error_slot = i;
        bots->error = "tick original actor AI";
        BHMultiplayerBot *bot = bots->ai.slots + i;
        if (!bot->brain && !bh_bot_spawn(&bots->ai, i, bots->starts, &bots->random))
            return 0;
        if (!packets->remote[i])
            roster(i, user);
        BHEntity *body = packets->remote[i];
        if (!body)
            return 0;
        if (body->query != bot_query)
        {
            bots->remote_query[i] = body->query;
            body->query = bot_query;
        }
        unsigned char previous = bh_bot_pose_flags(bot);
        bot->collision_entity = body;
        int event = bh_bot_tick(&bots->ai, i, targets);
        if (event < 0 || !packets->remote[i])
            return 0;
        bots->error = "report bot malfunction score";
        if ((event == BH_BOT_TICK_MALFUNCTION || event == BH_BOT_TICK_DIED) && !report_death(bots, bot, tick))
            return 0;
        if (event == BH_BOT_TICK_RESPAWN && !bh_bot_spawn(&bots->ai, i, bots->starts, &bots->random))
            return 0;
        bots->error = "publish player pose";
        if (!publish_pose(bots, bot, tick, bh_bot_pose_due(bot, tick, previous, event)))
            return 0;
        bots->error = "publish bot death effect";
        if ((event == BH_BOT_TICK_WRECK || event == BH_BOT_TICK_HIDDEN) &&
            !death_effect(bots, bot, tick, event == BH_BOT_TICK_WRECK ? BH_NETWORK_DEATH_FIRST : BH_NETWORK_DEATH_FINAL))
            return 0;
    }
    bots->error = "simulate bot weapons";
    if (!bh_network_bot_weapon_sim_tick(&bots->weapons))
        return 0;
    for (unsigned int i = 1; i < BH_NETWORK_PLAYERS; ++i)
    {
        BHMultiplayerBot *bot = bots->ai.slots + i;
        if (game->players[i].active && game->players[i].bot && bot->firing)
        {
            bots->error_slot = i;
            bots->error = "fire player weapon";
            unsigned char packet[32];
            unsigned long size;
            unsigned int target = bot->target_slot;
            BHEntity *target_entity = (long)target == *packets->local_slot ? packets->local :
                target < BH_NETWORK_PLAYERS ? packets->remote[target] : NULL;
            if (!bh_network_bot_weapon_sim_fire(&bots->weapons, i, bot->shot[3], packets->remote[i], target_entity, bot->ship) ||
                !bh_packet_build_player_shot(packet, sizeof(packet), tick, bot->shot, &size) ||
                !bh_remote_shot_packet(packets, packet, size, sizeof(packet)) ||
                bh_network_send_bot(game, i, packet, size) < 0)
                return 0;
        }
    }
    return 1;
}
