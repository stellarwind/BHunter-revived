/* Map-authoring helper: find open route rooms and validate authored bot starts. */
#include "../src/server/bh_server_bot_world.h"
#include "../src/Assets/bh_vfile.h"
#include "../src/Physics/bh_collision_query.h"
#include "../src/Graphics/Models/bh_geometry_radius.h"
#include "../src/Math/bh_fp.h"
#include "../src/Math/bh_rotation.h"
#include "../src/Game/Weapons/bh_target_steering.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BHServerBotWorld world;
static BHCollisionModel vanos;
static float hull_radius;

static float human_distance(const BHVec3 *point)
{
    double nearest = HUGE_VAL;
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
        nearest = fmin(nearest, bh_bot_distance_squared(point, &world.starts[i].position));
    return (float)sqrt(nearest);
}

static float clearance(BHWorldGeometry *room, const BHVec3 *point)
{
    float nearest = 60;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            for (int z = -1; z <= 1; ++z)
            {
                if (!x && !y && !z)
                    continue;
                float scale = 60 / sqrtf((float)(x * x + y * y + z * z));
                BHVec3 end = {point->x + x * scale, point->y + y * scale, point->z + z * scale};
                BHWorldSegmentHit hit = {0};
                BHWorldGeometry *cached = room;
                int result = bh_world_segment_run(&world.collision, NULL, &cached, point, &end, 0, &hit);
                if (result < 0 || (result && (!isfinite(hit.fraction) || hit.fraction < 0)))
                    return 0;
                if (result)
                    nearest = fminf(nearest, hit.fraction * 60);
            }
    return nearest;
}

static float heading(const BHWorldGeometry *room, const BHVec3 *point)
{
    BHVec3 target = *point;
    double nearest = HUGE_VAL;
    for (unsigned long i = 0; i < room->navigation.count; ++i)
    {
        BHVec3 center;
        const BHPortal *portal = room->navigation.portals + i;
        if (!portal->neighbor || !bh_portal_center(portal, &center))
            continue;
        double distance = bh_bot_distance_squared(point, &center);
        if (distance < nearest)
        {
            nearest = distance;
            target = center;
        }
    }
    return atan2f(target.x - point->x, target.z - point->z) * (180 / BH_PI_F);
}

/* Check the actual Vanos mesh against every nearby collidable placement,
   including props outside the navigation graph. No small generic hull. */
static int hull_clear(const BHVec3 *point, float yaw)
{
    BHMat34 pose = {.m = {{1, 0, 0, point->x}, {0, 1, 0, point->y}, {0, 0, 1, point->z}}};
    bh_mat34_rotate_y(yaw * (BH_PI_F / 180), &pose);
    for (unsigned long i = 0; i < world.wire.node_count; ++i)
    {
        BHWorldGeometry *room = world.worlds + i;
        if (!(room->model->flags & 2) || point->x + hull_radius < room->minimum.x ||
            point->x - hull_radius > room->maximum.x || point->y + hull_radius < room->minimum.y ||
            point->y - hull_radius > room->maximum.y || point->z + hull_radius < room->minimum.z ||
            point->z - hull_radius > room->maximum.z)
            continue;
        BHCollisionQuery query = {0};
        BHCollisionHit hit;
        BHMat34 relative;
        bh_mat34_multiply(&room->inverse, &pose, &relative);
        if (!bh_collision_query_init(&query, &vanos.geometry, room->model->geometry))
            return 0;
        int result = bh_collision_query_run(&query, 0, 0, &relative, &room->transform, &hit);
        bh_collision_query_dispose(&query);
        if (result != 0)
            return 0;
    }
    return 1;
}

static void candidates(const BHLevelRecords *records)
{
    fprintf(stderr, "Route rooms: %lu\n", world.graph.node_count);
    for (unsigned long i = 0; i < world.graph.node_count; ++i)
    {
        BHWorldGeometry *room = world.graph.nodes[i].placement;
        float width = room->maximum.x - room->minimum.x, height = room->maximum.y - room->minimum.y;
        float depth = room->maximum.z - room->minimum.z;
        if (!room->navigation.count || width < 2 * (hull_radius + 6) || depth < 2 * (hull_radius + 6) ||
            height < 2 * (hull_radius + 6))
            continue;
        for (unsigned int x = 1; x <= 3; ++x)
            for (unsigned int z = 1; z <= 3; ++z)
                for (unsigned int y = 1; y <= 7; ++y)
            {
                BHVec3 point = {room->minimum.x + width * x * .25f, room->minimum.y + height * y * .125f,
                                room->minimum.z + depth * z * .25f};
                float human = human_distance(&point);
                if (human < 50)
                    continue;
                float space = clearance(room, &point), yaw = heading(room, &point);
                if (space < hull_radius + 6 || !hull_clear(&point, yaw))
                    continue;
                unsigned long index = (unsigned long)(room - world.worlds);
                printf("POINT %.6f %.6f %.6f %.6f %.6f %lu %.6f %.16s\n", point.x, point.y, point.z,
                    yaw, space, index, human, records->placements[index].model);
            }
    }
}

static int verify(int expected_count, uint32_t random, unsigned int frames)
{
    unsigned long tick = 0;
    BHActorRouteContext route = {.rooms = world.rooms, .room_count = world.wire.node_count,
        .actor_limit = BH_NETWORK_PLAYERS, .live_tick = &tick};
    BHActorPursuitRouteContext pursuit = {.route = &route, .navigation = &world.graph};
    BHBotController ai;
    if (!bh_bot_controller_init(&ai, &pursuit))
        return expected_count < 0;
    int ok = expected_count >= 0 && ai.custom_start_count == (unsigned int)expected_count;
    ai.collision = &world.collision;
    for (unsigned int slot = 0; slot < BH_NETWORK_PLAYERS - 1 && ok; ++slot)
    {
        if (!bh_bot_spawn(&ai, slot, world.starts, &random))
        {
            ok = 0;
            break;
        }
        const BHMultiplayerBot *bot = ai.slots + slot;
        if (!expected_count)
        {
            BHVec3 expected = world.starts[slot].position;
            bh_world_clamp_point(bot->ship->world, &expected);
            ok = bot->spawn_index == BH_NETWORK_PLAYERS && bh_bot_distance_squared(&expected, &bot->ship->position) < .0001;
            continue;
        }
        float space = clearance(bot->ship->world, &bot->ship->position);
        ok = space >= hull_radius + 6 && hull_clear(&bot->ship->position, bot->ship->euler.x * (180 / BH_PI_F)) &&
            human_distance(&bot->ship->position) >= 50 &&
            bh_bot_distance_squared(&bot->ship->position, &ai.custom_starts[bot->spawn_index].position) < .0001;
        for (unsigned int other = 0; other < slot; ++other)
            ok = ok && bot->spawn_index != ai.slots[other].spawn_index &&
                bh_bot_distance_squared(&bot->ship->position, &ai.slots[other].ship->position) >= 80 * 80;
        printf("SPAWN %u index=%u clearance=%.3f human_distance=%.3f valid=%d\n", slot,
            bot->spawn_index, space, human_distance(&bot->ship->position), ok);
    }
    for (unsigned int slot = 0; slot < BH_NETWORK_PLAYERS - 1 && expected_count > 0 && ok; ++slot)
    {
        unsigned int index = ai.slots[slot].spawn_index;
        ok = bh_bot_spawn(&ai, slot, world.starts, &random) && ai.slots[slot].spawn_index == index;
    }
    BHBotCandidate targets[BH_NETWORK_PLAYERS] = {0};
    BHVec3 initial[BH_NETWORK_PLAYERS - 1];
    BHVec3 movement_anchor[BH_NETWORK_PLAYERS - 1];
    double travelled[BH_NETWORK_PLAYERS - 1] = {0};
    unsigned int idle[BH_NETWORK_PLAYERS - 1] = {0}, max_idle[BH_NETWORK_PLAYERS - 1] = {0};
    unsigned int departed[BH_NETWORK_PLAYERS - 1] = {0};
    for (unsigned int slot = 0; slot < BH_NETWORK_PLAYERS - 1 && ok; ++slot)
        initial[slot] = movement_anchor[slot] = ai.slots[slot].ship->position;
    for (unsigned int frame = 0; frame < frames && expected_count > 0 && ok; ++frame)
    {
        ++tick;
        for (unsigned int slot = 0; slot < BH_NETWORK_PLAYERS - 1 && ok; ++slot)
        {
            int event = bh_bot_tick(&ai, slot, targets);
            ok = event >= 0;
            if (event == BH_BOT_TICK_RESPAWN)
                ok = bh_bot_spawn(&ai, slot, world.starts, &random);
            const BHVec3 *position = &ai.slots[slot].ship->position;
            ok = ok && isfinite(position->x) && isfinite(position->y) && isfinite(position->z);
            travelled[slot] = fmax(travelled[slot], bh_bot_distance_squared(position, initial + slot));
            if (!departed[slot] && travelled[slot] > 25 * 25)
                departed[slot] = frame + 1;
            if (bh_bot_distance_squared(position, movement_anchor + slot) > 1)
            {
                movement_anchor[slot] = *position;
                idle[slot] = 0;
            }
            else
                ++idle[slot];
            if (idle[slot] > max_idle[slot])
                max_idle[slot] = idle[slot];
        }
    }
    for (unsigned int slot = 0; slot < BH_NETWORK_PLAYERS - 1 && expected_count > 0 && ok; ++slot)
    {
        ok = departed[slot] && departed[slot] <= 300 && max_idle[slot] <= 150;
        printf("MOTION slot=%u departed_tick=%u max_idle_ticks=%u range=%.3f valid=%d\n",
            slot, departed[slot], max_idle[slot], sqrt(travelled[slot]), ok);
    }
    if (ok)
        printf("Verified %d custom starts, seven bots, reusable starts, %u AI ticks%s.\n", expected_count,
            expected_count > 0 ? frames : 0, expected_count > 0 ? "" : ", original human-start fallback");
    bh_bot_controller_close(&ai);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc < 3 || argc > 6)
        return 2;
    BHMathEnvironment math;
    BHLevelRecords records = {0};
    uint64_t fingerprint;
    if (!bh_math_environment_enter(&math) || !bh_vfile_mount(argv[1]) ||
        !bh_vfile_mount_level(argv[2], &fingerprint) || !bh_level_records_load(&records, 1) ||
        !bh_server_bot_world_load(&world, &records, 1) || !bh_collision_model_init(&vanos, NULL) ||
        !bh_collision_model_load(&vanos, "vanos.bsp", "bsp\\", BH_BSP_PREFIX_FIRST))
    {
        fprintf(stderr, "Could not load map and collision data.\n");
        return 1;
    }
    hull_radius = (float)bh_geometry_radius(&vanos.bsp);
    fprintf(stderr, "Vanos collision radius %.6f; minimum open-space clearance %.6f\n", hull_radius, hull_radius + 6);
    int ok = 1;
    uint32_t seed = argc > 4 ? (uint32_t)strtoul(argv[4], NULL, 10) : 12345;
    unsigned int frames = argc > 5 ? (unsigned int)strtoul(argv[5], NULL, 10) : 900;
    if (argc >= 4 && !strcmp(argv[3], "--verify"))
        ok = verify(BH_NETWORK_PLAYERS - 1, seed, frames);
    else if (argc >= 4 && !strcmp(argv[3], "--fallback"))
        ok = verify(0, seed, frames);
    else if (argc >= 4 && !strcmp(argv[3], "--expect-invalid"))
        ok = verify(-1, seed, frames);
    else
        candidates(&records);
    bh_collision_model_dispose(&vanos);
    bh_server_bot_world_close(&world);
    bh_level_records_dispose(&records);
    bh_vfile_shutdown();
    bh_math_environment_leave(&math);
    return !ok;
}
