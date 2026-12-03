#include "bh_bot_controller.h"
#include "../Camera/bh_camera_curve.h"
#include "../Game/Weapons/bh_target_steering.h"
#include "../Math/bh_rotation.h"
#include "../World/Routes/bh_route_query.h"
#include "../Assets/bh_vfile.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Same 30 Hz death stages as bh_player_tick; bot ownership stays here. */
enum { DEATH_WRECK_FRAME = 75, DEATH_HIDE_FRAME = 95, DEATH_RESPAWN_FRAME = 200 };
static const float ROUTE_TURN_STEP = BH_PI_F / 30; /* 180 degrees/second. */
static const double ROUTE_ALIGNMENT_DOT = .8660254037844386; /* cos(pi / 6): within 30 degrees. */
static const double ROUTE_CRUISE_DOT = .984807753012208; /* cos(pi / 18): full speed within 10 degrees. */

uint32_t bh_bot_random(uint32_t *seed)
{
    *seed = *seed * UINT32_C(1664525) + UINT32_C(1013904223);
    return *seed >> 8;
}

void bh_bot_name(const BHNetworkGame *game, uint32_t *seed, char name[32])
{
    static const char *const first[] = {
        "Neon", "Chrome", "Razor", "Jet", "Ghost", "Null", "Grid", "Nitro", "Hex", "Grim", "Vice", "Volt"
    };
    static const char *const last[] = {
        "Jack", "Vex", "Flux", "Stray", "Fang", "Wraith", "Rat", "Hawk", "Shade", "Burn", "Crash", "Splice"
    };
    unsigned int combinations = sizeof(first) / sizeof(*first) * (sizeof(last) / sizeof(*last));
    unsigned int pick = bh_bot_random(seed) % combinations, slot;
    do
    {
        snprintf(name, 32, "%s %s", first[pick / (sizeof(last) / sizeof(*last))], last[pick % (sizeof(last) / sizeof(*last))]);
        pick = (pick + 1) % combinations;
        for (slot = 0; slot < BH_NETWORK_PLAYERS; ++slot)
            if (game->players[slot].active && !strcmp(name, game->players[slot].name))
                break;
    } while (slot < BH_NETWORK_PLAYERS);
}

double bh_bot_distance_squared(const BHVec3 *a, const BHVec3 *b)
{
    double x = (double)a->x - b->x, y = (double)a->y - b->y, z = (double)a->z - b->z;
    return x * x + y * y + z * z;
}


/* The snapshot maps a multiplayer target onto the existing BH route graph.
   Players can fly outside that graph; the original pursuit owner requires a
   graph room. Its actual position and motion are retained for aiming. */
static BHWorldGeometry *route_room(const BHNavigation *nav, const BHVec3 *position)
{
    BHWorldGeometry *best = NULL;
    double distance = HUGE_VAL;
    for (unsigned long i = 0; i < nav->node_count; ++i)
    {
        BHWorldGeometry *room = nav->nodes[i].placement;
        BHVec3 point = *position;
        if (!room->navigation.count)
            continue;
        bh_world_clamp_point(room, &point);
        double score = bh_bot_distance_squared(&point, position);
        if (score < distance)
        {
            distance = score;
            best = room;
        }
        if (!score)
            break;
    }
    return best;
}

static void motion_query(BHEntity *entity, void *packet)
{
    struct { long event; BHVec3 position, velocity, acceleration; } *motion = packet;
    if (motion->event == 3 || motion->event == 16)
    {
        motion->position = entity->position;
        if (motion->event == 16)
        {
            motion->velocity = entity->velocity;
            motion->acceleration = entity->acceleration;
        }
    }
}

static void record_shot(BHMultiplayerBot *bot, unsigned int weapon)
{
    bot->shot[0] = (unsigned char)bot->slot;
    bot->shot[1] = 1;
    bot->shot[2] = weapon == 2 ? 4 : 2;
    bot->shot[3] = (unsigned char)weapon;
    bot->shot[4] = (unsigned char)bot->target_slot;
    bot->firing = 1;
}

/* Optional package metadata, separate from the recovered level.lev records.
   Version 1: header "BH_BOT_SPAWNS 1", then x y z yaw_degrees per line.
   Missing/empty lists retain the original human-start fallback. */
static int load_custom_starts(BHBotController *ai)
{
    BHVFile *file = bh_vfile_open_level("bot-spawns.txt");
    char line[257], extra;
    int version;
    if (!file)
        return bh_vfile_error() == BH_VFILE_NOT_FOUND;
    int ok = bh_vfile_gets(line, 256, file) &&
        sscanf(line, "BH_BOT_SPAWNS %d %c", &version, &extra) == 1 && version == 1;
    while (ok && bh_vfile_gets(line, 256, file))
    {
        char *text = line;
        while (isspace((unsigned char)*text))
            ++text;
        if (!*text || *text == '#')
            continue;
        BHPlayerCameraStart start = {0};
        float yaw;
        if (ai->custom_start_count == BH_NETWORK_PLAYERS - 1 ||
            sscanf(text, "%f %f %f %f %c", &start.position.x, &start.position.y, &start.position.z, &yaw, &extra) != 4 ||
            !isfinite(start.position.x) || !isfinite(start.position.y) || !isfinite(start.position.z) || !isfinite(yaw))
        {
            ok = 0;
            break;
        }
        BHWorldGeometry *world = route_room(ai->actors.pursuit.navigation, &start.position);
        BHVec3 clamped = start.position;
        if (!world)
        {
            ok = 0;
            break;
        }
        bh_world_clamp_point(world, &clamped);
        if (bh_bot_distance_squared(&start.position, &clamped) > .0001)
        {
            ok = 0;
            break;
        }
        for (unsigned int i = 0; i < ai->custom_start_count; ++i)
            if (bh_bot_distance_squared(&start.position, &ai->custom_starts[i].position) < .0001)
                ok = 0;
        if (!ok)
            break;
        start.angles.x = remainderf(yaw, 360) * (BH_PI_F / 180);
        ai->custom_starts[ai->custom_start_count++] = start;
    }
    bh_vfile_close(file);
    return ok;
}

int bh_bot_controller_init(BHBotController *ai, const BHActorPursuitRouteContext *source)
{
    memset(ai, 0, sizeof(*ai));
    if (!source || !source->navigation || !source->navigation->node_count ||
        !bh_entities_init(&ai->pool, BH_NETWORK_PLAYERS, NULL))
        return 0;
    if (!bh_network_bot_actor_simulation_init(&ai->actors, source, &ai->pool) || !load_custom_starts(ai))
    {
        bh_bot_controller_close(ai);
        return 0;
    }
    return 1;
}

void bh_bot_remove(BHBotController *ai, unsigned int slot)
{
    if (ai->slots[slot].brain)
    {
        bh_network_bot_actor_simulation_detach(&ai->actors, ai->slots[slot].brain);
        bh_entity_release(&ai->pool, ai->slots[slot].brain);
    }
    memset(ai->slots + slot, 0, sizeof(ai->slots[slot]));
}

void bh_bot_controller_close(BHBotController *ai)
{
    bh_network_bot_actor_simulation_close(&ai->actors);
    if (ai->pool.allocator.release)
        bh_entities_dispose(&ai->pool);
    memset(ai, 0, sizeof(*ai));
}

int bh_bot_spawn(BHBotController *ai, unsigned int slot, const BHPlayerCameraStart *starts, uint32_t *random)
{
    unsigned int spawn_index = BH_NETWORK_PLAYERS;
    if (ai->custom_start_count)
    {
        unsigned int available[BH_NETWORK_PLAYERS - 1], count = 0;
        for (unsigned int i = 0; i < ai->custom_start_count; ++i)
        {
            unsigned int other;
            for (other = 0; other < BH_NETWORK_PLAYERS; ++other)
                if (other != slot && ai->slots[other].ship && ai->slots[other].spawn_index == i)
                    break;
            if (other == BH_NETWORK_PLAYERS)
                available[count++] = i;
        }
        /* Seven authored points cover all seven bot slots. Smaller authored
           lists may reuse their points once every point is assigned. */
        spawn_index = count ? available[bh_bot_random(random) % count] : bh_bot_random(random) % ai->custom_start_count;
    }
    const BHPlayerCameraStart *start = spawn_index < ai->custom_start_count ? ai->custom_starts + spawn_index : starts + slot;
    BHVec3 position = start->position;
    BHWorldGeometry *world = route_room(ai->actors.pursuit.navigation, &position);
    if (!world)
        return 0;
    bh_bot_remove(ai, slot);
    BHMultiplayerBot *bot = ai->slots + slot;
    BHEntity *brain = bh_entity_acquire(&ai->pool);
    if (!brain)
        return 0;
    brain->actor = (BHActorFields){0};
    bot->brain = brain;
    bot->ship = &bot->pose;
    bot->slot = slot;
    bot->spawn_index = spawn_index;
    bot->killer = bot->target_slot = BH_NETWORK_PLAYERS;
    bot->shield_frames = 5 * 30;
    bh_world_clamp_point(world, &position);
    brain->world = world;
    /* Pick once per life; route changes and malfunction recovery retain it. */
    float speed_scale = 1.0f + (bh_bot_random(random) % 26) * .01f;
    BHActorRouteState route = {.current = world, .next = world, .portal_center = position,
        .phase = 1.0f / 30, .duration = 1.0f / 30, .duration_ticks = 1,
        .speed = 50, .speed_scale = speed_scale, .u = .5f, .v = .5f, .jitter = .3f,
        .sound = BH_SOUND_INVALID, .random = bh_bot_random(random),
        .tick = (unsigned short)(bh_actor_route_now(&ai->actors.route) - 1)};
    for (unsigned int i = 0; i < 4; ++i)
        route.controls[i] = position;
    bh_actor_route_write(brain, &route);
    /* Type 11's constructor configuration, with player-protocol primary guns. */
    brain->actor.kind = 6;
    brain->actor.fade = brain->actor.pursuit = 1;
    brain->actor.primary_weapon = (unsigned short)(bh_bot_random(random) % 3);
    brain->actor.attack_cooldown = 20;
    brain->actor.burst_frames = 60 / (brain->actor.primary_weapon == 1 ? 2 : 1);
    if (!bh_network_bot_actor_simulation_attach(&ai->actors, brain))
    {
        bh_bot_remove(ai, slot);
        return 0;
    }
    bot->pose.position = position;
    bot->pose.world = world;
    bot->pose.basis[0] = (BHVec3){1, 0, 0};
    bot->pose.basis[1] = (BHVec3){0, 1, 0};
    bot->pose.basis[2] = (BHVec3){0, 0, 1};
    if (spawn_index < ai->custom_start_count)
    {
        BHMat34 matrix = {.m = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
        bot->pose.euler = start->angles;
        bh_mat34_rotate_y(start->angles.x, &matrix);
        for (unsigned int i = 0; i < 3; ++i)
            bot->pose.basis[i] = (BHVec3){matrix.m[0][i], matrix.m[1][i], matrix.m[2][i]};
    }
    return 1;
}

unsigned char bh_bot_pose_flags(const BHMultiplayerBot *bot)
{
    if (bot->death_frames >= DEATH_HIDE_FRAME)
        return BH_REMOTE_POSE_HIDDEN;
    return (bot->shield_frames ? BH_REMOTE_POSE_SHIELD : 0) |
           (bot->death_frames >= DEATH_WRECK_FRAME ? BH_REMOTE_POSE_WRECK : 0) |
           (bot->malfunction ? BH_REMOTE_POSE_SMOKE : 0);
}

int bh_bot_pose_due(const BHMultiplayerBot *bot, unsigned short tick, unsigned char previous_flags, int event)
{
    enum { POSE_INTERVAL = 3 };
    return bot->firing || event || previous_flags != bh_bot_pose_flags(bot) ||
           tick % POSE_INTERVAL == bot->slot % POSE_INTERVAL;
}

int bh_bot_hurt(BHMultiplayerBot *bot, float severity, unsigned int attacker)
{
    if (!bot->brain || bot->shield_frames || bot->death_frames || bot->malfunction || !isfinite(severity) || severity <= 0)
        return 0;
    bot->brain->actor.damage = fminf(1, bot->brain->actor.damage + severity);
    bot->killer = attacker;
    return 1;
}

/* At 30 Hz, share a six-degree turn budget across yaw, pitch and roll.
   Lerp wrapped differences so crossing +/-pi never takes the long way. */
static void turn_pose(BHMultiplayerBot *bot, const BHVec3 *desired)
{
    BHVec3 delta = {remainderf(desired->x - bot->pose.euler.x, 2 * BH_PI_F),
                    remainderf(desired->y - bot->pose.euler.y, 2 * BH_PI_F),
                    remainderf(desired->z - bot->pose.euler.z, 2 * BH_PI_F)};
    float distance = fabsf(delta.x) + fabsf(delta.y) + fabsf(delta.z);
    float blend = distance > ROUTE_TURN_STEP ? ROUTE_TURN_STEP / distance : 1;
    bot->pose.euler.x = remainderf(bot->pose.euler.x + delta.x * blend, 2 * BH_PI_F);
    bot->pose.euler.y = remainderf(bot->pose.euler.y + delta.y * blend, 2 * BH_PI_F);
    bot->pose.euler.z = remainderf(bot->pose.euler.z + delta.z * blend, 2 * BH_PI_F);
    BHMat34 matrix = {.m = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    bh_mat34_rotate_y(bot->pose.euler.x, &matrix);
    bh_mat34_rotate_x(bot->pose.euler.y, &matrix);
    bh_mat34_rotate_z(bot->pose.euler.z, &matrix);
    for (unsigned int i = 0; i < 3; ++i)
        bot->pose.basis[i] = (BHVec3){matrix.m[0][i], matrix.m[1][i], matrix.m[2][i]};
}

static float project_motion(const BHVec3 *axis, const BHVec3 *motion)
{
    return axis->x * motion->x + axis->y * motion->y + axis->z * motion->z;
}

static float thrust_channel(float value)
{
    return fminf(fmaxf(value, 0), 2);
}

static void motion_propulsion(BHEntity *pose, const BHVec3 *previous_velocity, const BHVec3 previous_basis[3])
{
    /* Visual force demand: one unit per 50 units/second of cruise velocity
       or 100 units/second squared of acceleration (30 Hz velocity delta).
       Rotate the combined demand into ship space. */
    BHVec3 demand = {
        pose->velocity.x / 50 + (pose->velocity.x - previous_velocity->x) * 30 / 100,
        pose->velocity.y / 50 + (pose->velocity.y - previous_velocity->y) * 30 / 100,
        pose->velocity.z / 50 + (pose->velocity.z - previous_velocity->z) * 30 / 100};
    BHVec3 force = {project_motion(pose->basis, &demand), project_motion(pose->basis + 1, &demand),
                    project_motion(pose->basis + 2, &demand)};
    /* Sum old-axis cross new-axis to recover the small world-space turn;
       15 is the 30 Hz tick rate divided by the two contributing axes.
       This also works across Euler wrap and while route movement is held. */
    BHVec3 rotation = {0};
    for (unsigned int i = 0; i < 3; ++i)
    {
        BHVec3 cross;
        bh_vec3_cross(previous_basis + i, pose->basis + i, &cross);
        rotation.x += cross.x * 15;
        rotation.y += cross.y * 15;
        rotation.z += cross.z * 15;
    }
    BHVec3 turn = {project_motion(pose->basis, &rotation), project_motion(pose->basis + 1, &rotation),
                   project_motion(pose->basis + 2, &rotation)};
    memset(pose->player.propulsion.channels, 0, sizeof(pose->player.propulsion.channels));
    for (unsigned int i = 0; i < BH_PLAYER_NOZZLE_COUNT; ++i)
    {
        /* Existing nozzle order: front right/left, rear left/right. Exhaust
           points outward in X/Z and down in Y (twice the channel length).
           Add turn cross lever-arm, then emit opposite the requested force. */
        float side = i == 0 || i == 3 ? 1 : -1;
        float end = i < 2 ? 1 : -1;
        BHVec3 *nozzle = pose->player.propulsion.thrust.nozzles + i;
        nozzle->x = thrust_channel(-side * (force.x + turn.y * end));
        nozzle->y = thrust_channel(-(force.y + turn.z * side - turn.x * end) * .5f);
        nozzle->z = thrust_channel(-end * (force.z - turn.y * side));
    }
}

static void sample_pose(BHMultiplayerBot *bot)
{
    BHVec3 previous_velocity = bot->pose.velocity, previous_basis[3];
    memcpy(previous_basis, bot->pose.basis, sizeof(previous_basis));
    BHActorFields *route = &bot->brain->actor;
    BHVec3 next;
    float next_phase = fminf(route->phase + 1.0f / 30, route->duration);
    bh_camera_curve(next_phase / route->duration, &next, &route->route_start, &route->route_first,
                    &route->route_second, &route->route_end);
    BHVec3 direction = {next.x - bot->pose.position.x, next.y - bot->pose.position.y,
                        next.z - bot->pose.position.z};
    double horizontal = (double)direction.x * direction.x + (double)direction.z * direction.z;
    double length = sqrt(horizontal + (double)direction.y * direction.y);
    BHVec3 desired = {bot->pose.euler.x, bot->pose.euler.y, 0};
    if (length > 1e-6)
    {
        if (horizontal > 1e-12)
            desired.x = atan2f(direction.x, direction.z);
        desired.y = -atan2(direction.y, sqrt(horizontal));
    }
    turn_pose(bot, &desired);
    bot->pose.velocity = (BHVec3){0};
    /* Within 30 degrees of the actual next movement. Keep both position and
       curve time frozen while turning, including the first recovery segment. */
    double dot = ((double)bot->pose.basis[2].x * direction.x +
                  (double)bot->pose.basis[2].y * direction.y) +
                  (double)bot->pose.basis[2].z * direction.z;
    /* Ease down before the alignment limit instead of alternating full-speed
       ticks with stationary turns on tight bends. Advance curve time itself
       so reduced speed stays on the route and never builds up catch-up time. */
    if (length > 1e-6 && dot < ROUTE_CRUISE_DOT * length)
    {
        double alignment = dot / length;
        double blend = fmin(1, fmax(0, (alignment - ROUTE_ALIGNMENT_DOT) /
                                       (ROUTE_CRUISE_DOT - ROUTE_ALIGNMENT_DOT)));
        blend = blend * blend * (3 - 2 * blend);
        next_phase = route->phase + (next_phase - route->phase) * blend;
        bh_camera_curve(next_phase / route->duration, &next, &route->route_start, &route->route_first,
                        &route->route_second, &route->route_end);
        direction = (BHVec3){next.x - bot->pose.position.x, next.y - bot->pose.position.y,
                            next.z - bot->pose.position.z};
        length = sqrt(((double)direction.x * direction.x + (double)direction.z * direction.z) +
                      (double)direction.y * direction.y);
        dot = ((double)bot->pose.basis[2].x * direction.x +
               (double)bot->pose.basis[2].y * direction.y) +
               (double)bot->pose.basis[2].z * direction.z;
    }
    /* Pursuit can reshape the curve at the current phase. A held turn must
       retain the actual pose rather than snap to that newly sampled point. */
    if (next_phase > route->phase && !(length > 1e-6 && dot < ROUTE_ALIGNMENT_DOT * length))
    {
        route->phase = next_phase;
        bot->pose.velocity = (BHVec3){direction.x * 30, direction.y * 30, direction.z * 30};
        bot->pose.position = next;
        bot->pose.world = bot->brain->world;
    }
    motion_propulsion(&bot->pose, &previous_velocity, previous_basis);
}

static int resume_route(BHBotController *ai, BHMultiplayerBot *bot)
{
    const BHNavigation *navigation = ai->actors.pursuit.navigation;
    BHWorldGeometry *room = bot->pose.world;
    const BHVec3 *position = &bot->pose.position;
    /* Bounce retains the last room when lookup misses in a gap. */
    if (!room || !room->navigation.count ||
        !(room->minimum.x <= position->x && position->x <= room->maximum.x &&
          room->minimum.y <= position->y && position->y <= room->maximum.y &&
          room->minimum.z <= position->z && position->z <= room->maximum.z) ||
        bh_navigation_find(navigation, room) < 0)
        room = route_room(navigation, &bot->pose.position);
    if (!room)
        return 0;
    BHEntity *brain = bot->brain;
    bh_network_bot_actor_simulation_detach(&ai->actors, brain);
    brain->actor.current = brain->actor.next = room;
    brain->actor.route_start = brain->actor.route_first =
        brain->actor.route_second = brain->actor.route_end = bot->pose.position;
    /* Attack samples this stationary curve before advance replaces it. */
    brain->actor.phase = brain->actor.duration = 1.0f / 30;
    brain->world = room;
    brain->actor.forced_pursuit = 0;
    bot->pose.velocity = bot->pose.angular_velocity = (BHVec3){0};
    return bh_network_bot_actor_simulation_attach(&ai->actors, brain);
}

int bh_bot_tick(BHBotController *ai, unsigned int slot, const BHBotCandidate candidates[BH_NETWORK_PLAYERS])
{
    BHMultiplayerBot *bot = ai->slots + slot;
    BHEntity *brain = bot->brain;
    bot->firing = 0;
    int event = BH_BOT_TICK_NORMAL;
    if (!brain)
        return -1;
    /* Disabled bots drift under bounce physics rather than engine power. */
    memset(bot->pose.player.propulsion.channels, 0, sizeof(bot->pose.player.propulsion.channels));
    if (bot->death_frames)
    {
        ++bot->death_frames;
        if (bot->death_frames == DEATH_RESPAWN_FRAME)
            return BH_BOT_TICK_RESPAWN;
        if (bot->death_frames < DEATH_HIDE_FRAME)
        {
            if (!bh_network_bot_bounce_tick(&bot->bounce, ai->collision, bot->collision_entity, &bot->pose))
                return BH_BOT_TICK_ERROR;
            if (bot->death_frames > DEATH_WRECK_FRAME)
            {
                /* The player wreck loses momentum after the model swap. */
                for (unsigned int i = 0; i < 3; ++i)
                {
                    bh_vec3_set_component(&bot->bounce.velocity, i, bh_vec3_component(&bot->bounce.velocity, i) * .9f);
                    bh_vec3_set_component(&bot->bounce.acceleration, i, bh_vec3_component(&bot->bounce.acceleration, i) * .9f);
                }
                bot->pose.velocity = bot->bounce.velocity;
            }
        }
        else
            bot->pose.velocity = bot->pose.angular_velocity = (BHVec3){0};
        if (bot->death_frames == DEATH_WRECK_FRAME)
            return BH_BOT_TICK_WRECK;
        if (bot->death_frames == DEATH_HIDE_FRAME)
            return BH_BOT_TICK_HIDDEN;
        return BH_BOT_TICK_NORMAL;
    }
    if (bot->shield_frames)
        --bot->shield_frames;
    /* Barletta: each full damage meter adds .2 wear. Malfunction blocks
       further damage until the meter recovers below .5; the fifth cycle is
       fatal. Recovery and respawn both grant five seconds of shielding. */
    if (!bot->malfunction && brain->actor.damage >= 1)
    {
        ++bot->damage_cycles;
        brain->actor.attack_frame = 0;
        bot->malfunction = 1;
        brain->actor.target = NULL;
        bot->target_slot = BH_NETWORK_PLAYERS;
        bh_network_bot_bounce_begin(&bot->bounce, &bot->pose);
        if (bot->damage_cycles >= 5)
        {
            bot->death_frames = 1;
            return BH_BOT_TICK_DIED;
        }
        event = BH_BOT_TICK_MALFUNCTION;
    }
    else if (bot->malfunction && brain->actor.damage < .5f)
    {
        bot->malfunction = 0;
        bot->shield_frames = 5 * 30;
        brain->actor.damage = 0;
        /* Resume at the physical recovery point, never the suspended curve. */
        return resume_route(ai, bot) ? 0 : -1;
    }
    brain->actor.damage = bot->shield_frames ? 0 : (float)((double)brain->actor.damage * .995);
    if (bot->malfunction)
        return bh_network_bot_bounce_tick(&bot->bounce, ai->collision, bot->collision_entity, &bot->pose) ? event : BH_BOT_TICK_ERROR;
    unsigned int target = BH_NETWORK_PLAYERS;
    double nearest = HUGE_VAL;
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
        if (i != slot && candidates[i].entity && candidates[i].world)
        {
            double distance = bh_bot_distance_squared(&bot->pose.position, &candidates[i].position);
            if (distance < nearest)
            {
                nearest = distance;
                target = i;
            }
        }
    bot->target_slot = target;
    brain->actor.target = NULL;
    if (target < BH_NETWORK_PLAYERS)
    {
        const BHBotCandidate *candidate = candidates + target;
        BHWorldGeometry *world = candidate->world;
        if (bh_navigation_find(ai->actors.pursuit.navigation, world) < 0)
            world = route_room(ai->actors.pursuit.navigation, &candidate->position);
        bot->target_motion.world = world;
        bot->target_motion.position = candidate->position;
        bot->target_motion.velocity = candidate->velocity;
        bot->target_motion.acceleration = candidate->acceleration;
        bot->target_motion.query = motion_query;
        if (world)
            brain->actor.target = &bot->target_motion;
    }
    if (!bot->malfunction)
    {
        unsigned int weapon;
        if (!bh_network_bot_actor_simulation_attack(&ai->actors, brain, &weapon))
            return -1;
        if (weapon != BH_NETWORK_BOT_NO_SHOT)
            record_shot(bot, weapon);
    }
    if (brain->actor.phase >= brain->actor.duration)
    {
        float remaining = brain->actor.phase - brain->actor.duration;
        if (!bh_network_bot_actor_simulation_advance(&ai->actors, brain))
            return -1;
        brain->actor.phase = remaining;
    }
    if (!(brain->actor.duration > 0) || !isfinite(brain->actor.duration))
        return -1;
    sample_pose(bot);
    return 0;
}
