#include "bh_network_bot_weapon_sim.h"
#include "../Game/Entities/bh_entities.h"
#include "../Math/bh_round.h"
#include "../Math/bh_fp.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { PROJECTILES = 256, PLAYERS = 8 };
struct BHNetworkBotProjectile
{
    BHVec3 position, velocity, previous_target;
    BHWorldGeometry *world;
    BHEntity *source, *ignore, *target;
    unsigned long target_generation;
    unsigned int owner, weapon;
    float life;
    int active;
};

static float stored(double value)
{
    float result;
    bh_round_float(&result, value);
    return result;
}

/* A private stream keeps presentation-side random calls out of authoritative
   simulation. It uses the game's 15-bit CRT random distribution. */
static unsigned int random_value(BHNetworkBotWeaponSim *sim)
{
    sim->random = sim->random * UINT32_C(214013) + UINT32_C(2531011);
    return (sim->random >> 16) & 32767;
}

static double length_squared(const BHVec3 *v)
{
    return ((double)v->x * v->x + (double)v->y * v->y) + (double)v->z * v->z;
}

static BHVec3 offset(BHVec3 position, const BHVec3 *direction, double scale)
{
    for (unsigned int i = 0; i < 3; ++i)
        bh_vec3_set_component(&position, i, stored((double)bh_vec3_component(&position, i) +
                                                  bh_vec3_component(direction, i) * scale));
    return position;
}

static int query_position(BHEntity *entity, BHVec3 *position)
{
    if (!entity || !entity->query)
        return 0;
    BHEntityPositionPacket packet = {.event = 3, .position = entity->position};
    entity->query(entity, &packet);
    *position = packet.position;
    return isfinite(position->x) && isfinite(position->y) && isfinite(position->z);
}

static void hit(BHNetworkBotWeaponSim *sim, unsigned int owner, const BHWorldHit *object, float damage)
{
    ++sim->hits;
    sim->apply_hit(sim->user, owner, object, damage);
}

int bh_network_bot_weapon_sim_init(BHNetworkBotWeaponSim *sim, BHWorldSegmentContext *world,
                                    BHNetworkBotWeaponHit apply_hit, void *user, uint32_t seed)
{
    memset(sim, 0, sizeof(*sim));
    if (!world || !apply_hit || !(sim->projectiles = calloc(PROJECTILES, sizeof(*sim->projectiles))))
        return 0;
    sim->world = world;
    sim->apply_hit = apply_hit;
    sim->user = user;
    sim->random = seed;
    return 1;
}

void bh_network_bot_weapon_sim_close(BHNetworkBotWeaponSim *sim)
{
    free(sim->projectiles);
    memset(sim, 0, sizeof(*sim));
}

void bh_network_bot_weapon_sim_forget(BHNetworkBotWeaponSim *sim, unsigned int slot, BHEntity *entity)
{
    if (slot < PLAYERS)
        sim->muzzle_phase[slot] = 0;
    for (unsigned int i = 0; sim->projectiles && i < PROJECTILES; ++i)
    {
        BHNetworkBotProjectile *shot = sim->projectiles + i;
        if (shot->owner == slot || (entity && shot->source == entity))
            shot->active = 0;
        if (entity && shot->target == entity)
            shot->target = NULL;
        if (entity && shot->ignore == entity)
            shot->ignore = NULL;
    }
}

int bh_network_bot_weapon_sim_fire(BHNetworkBotWeaponSim *sim, unsigned int owner, unsigned int weapon,
                                    BHEntity *source, BHEntity *target, const BHEntity *pose)
{
    sim->error = 0;
    if (!sim->projectiles || owner >= PLAYERS || weapon > 2 || !source || !pose || !pose->world ||
        !bh_math_environment_supported())
    {
        sim->error = 1;
        return 0;
    }
    BHVec3 muzzle, velocity;
    if (!weapon)
    {
        for (unsigned int i = 0; i < 3; ++i)
            bh_vec3_set_component(&muzzle, i, stored(((double)bh_vec3_component(&pose->position, i) +
                bh_vec3_component(pose->basis + 2, i) * 1.2) + bh_vec3_component(pose->basis + 1, i) * .5));
        BHVec3 direction = pose->basis[2];
        for (unsigned int i = 0; i < 3; ++i)
            bh_vec3_set_component(&direction, i, stored((double)bh_vec3_component(&direction, i) +
                                       ((double)random_value(sim) - 16384) * .000001220703125));
        bh_vec3_normalize(&direction);
        BHVec3 end = offset(muzzle, &direction, 125);
        BHWorldGeometry *world = pose->world;
        BHWorldHit self = {.kind = BH_WORLD_HIT_ACTOR, .object.actor = source};
        BHWorldSegmentHit contact = {0};
        int result = bh_world_segment_run(sim->world, &self, &world, &muzzle, &end, 3, &contact);
        if (result < 0)
        {
            sim->error = 2;
            return 0;
        }
        ++sim->shots;
        if (result && !(contact.object.kind == BH_WORLD_HIT_GEOMETRY && (contact.material_flags & 4)))
            hit(sim, owner, &contact.object, contact.object.kind == BH_WORLD_HIT_GEOMETRY ? .3f : .15f);
        return 1;
    }
    BHNetworkBotProjectile *shot = NULL;
    for (unsigned int i = 0; i < PROJECTILES; ++i)
        if (!sim->projectiles[i].active)
        {
            shot = sim->projectiles + i;
            break;
        }
    /* The original fixed projectile pool also drops a shot when full. */
    if (!shot)
        return 1;
    muzzle = offset(pose->position, pose->basis + 1, .5);
    if (weapon == 1)
        muzzle = offset(muzzle, pose->basis, (sim->muzzle_phase[owner]++ & 1) ? 1 : -1);
    velocity = offset(pose->velocity, pose->basis + 2, weapon == 1 ? 150 : 120);
    for (unsigned int i = 0; i < 3; ++i)
        bh_vec3_set_component(&velocity, i, stored((double)bh_vec3_component(&velocity, i) +
                                       ((double)random_value(sim) - 16384) * (1.0 / 8192)));
    *shot = (BHNetworkBotProjectile){.position = muzzle, .velocity = velocity, .world = pose->world,
        .source = source, .ignore = source, .owner = owner, .weapon = weapon, .life = 2, .active = 1};
    if (weapon == 2 && query_position(target, &shot->previous_target))
    {
        shot->target = target;
        shot->target_generation = target->generation;
    }
    ++sim->shots;
    return 1;
}

static void guide(BHNetworkBotProjectile *shot)
{
    BHVec3 target, delta, direction;
    if (!shot->target || shot->target->generation != shot->target_generation ||
        !query_position(shot->target, &target))
        return;
    double dx = (double)target.x - shot->position.x;
    double dy = (double)target.y - shot->position.y;
    double dz = (double)target.z - shot->position.z;
    delta = (BHVec3){stored(dx), stored(dy), stored(dz)};
    double factor = sqrt((dx * delta.x + dy * delta.y) + dz * delta.z) * (1.0 / 15);
    for (unsigned int i = 0; i < 3; ++i)
        bh_vec3_set_component(&delta, i, stored(((double)bh_vec3_component(&target, i) -
            bh_vec3_component(&shot->previous_target, i)) * factor + bh_vec3_component(&delta, i)));
    shot->previous_target = target;
    if (!bh_vec3_normalize_to(&shot->velocity, &direction) || !bh_vec3_normalize(&delta))
        return;
    double dot = ((double)direction.x * delta.x + (double)direction.y * delta.y) + (double)direction.z * delta.z;
    if (dot > -.4)
        for (unsigned int i = 0; i < 3; ++i)
            bh_vec3_set_component(&shot->velocity, i, stored((double)bh_vec3_component(&shot->velocity, i) +
                (bh_vec3_component(&delta, i) - dot * bh_vec3_component(&direction, i)) * 15));
}

int bh_network_bot_weapon_sim_tick(BHNetworkBotWeaponSim *sim)
{
    sim->error = 0;
    if (!sim->projectiles || !bh_math_environment_supported())
    {
        sim->error = 1;
        return 0;
    }
    for (unsigned int i = 0; i < PROJECTILES; ++i)
    {
        BHNetworkBotProjectile *shot = sim->projectiles + i;
        if (!shot->active)
            continue;
        double remaining = (double)shot->life - 1.0 / 30;
        shot->life = stored(remaining);
        if (!(remaining > 0))
        {
            shot->active = 0;
            ++sim->expired;
            continue;
        }
        if (shot->weapon == 2)
            guide(shot);
        BHVec3 old = shot->position, velocity = shot->velocity;
        BHVec3 end = offset(old, &velocity, 1.0 / 30);
        BHWorldHit self = {.kind = BH_WORLD_HIT_ACTOR, .object.actor = shot->ignore};
        BHWorldSegmentHit contact = {0};
        int result = bh_world_segment_run(sim->world, shot->ignore ? &self : NULL,
                                          &shot->world, &old, &end, -1, &contact);
        if (result < 0)
        {
            sim->error = 2;
            return 0;
        }
        if (!result)
        {
            BHWorldSegmentRoom *room = shot->world ? bh_world_segment_room(sim->world, shot->world) : NULL;
            unsigned long count = 0;
            for (BHEntity *entity = room && room->actors_owner ? *room->actors_owner : NULL; entity;)
            {
                if (++count > sim->world->max_room_actors)
                {
                    sim->error = 2;
                    return 0;
                }
                BHEntity *next = entity->actor.room_next;
                BHVec3 position;
                if (entity != shot->ignore && query_position(entity, &position))
                {
                    double dx = (double)position.x - old.x, dy = (double)position.y - old.y,
                           dz = (double)position.z - old.z;
                    BHVec3 delta = {stored(dx), stored(dy), stored(dz)};
                    double distance = shot->weapon == 1 ? length_squared(&delta) :
                        (dx * delta.x + dy * delta.y) + dz * delta.z;
                    double scale = bh_room_actor_collision_scale(entity);
                    if (distance < 9 * scale * scale)
                    {
                        BHWorldHit object = {.kind = BH_WORLD_HIT_ACTOR, .object.actor = entity};
                        shot->active = 0;
                        hit(sim, shot->owner, &object, shot->weapon == 1 ? .25f : .2f);
                        break;
                    }
                }
                entity = next;
            }
            if (shot->active)
                shot->position = end;
            continue;
        }
        int geometry = contact.object.kind == BH_WORLD_HIT_GEOMETRY;
        if (geometry && (contact.material_flags & 4))
        {
            shot->active = 0;
            continue;
        }
        if (shot->weapon == 1)
        {
            double speed = sqrt(length_squared(&velocity));
            double dot = ((double)velocity.x * contact.normal.x + (double)velocity.y * contact.normal.y) +
                         (double)velocity.z * contact.normal.z;
            float stored_dot = stored(dot);
            float incidence = speed > 0 ? stored(dot / speed) : 1;
            incidence = fabsf(incidence);
            if ((double)incidence < random_value(sim) * (1.0 / 24000))
            {
                shot->ignore = NULL;
                shot->position = contact.point;
                for (unsigned int k = 0; k < 3; ++k)
                {
                    float reflected = stored((double)bh_vec3_component(&contact.normal, k) * (stored_dot * -2.0) +
                                              bh_vec3_component(&velocity, k));
                    bh_vec3_set_component(&shot->velocity, k, stored((double)reflected * .75));
                }
                shot->life = stored((double)shot->life * .75);
                ++sim->bounces;
                hit(sim, shot->owner, &contact.object, stored((double)incidence * .25));
                continue;
            }
        }
        shot->active = 0;
        hit(sim, shot->owner, &contact.object, shot->weapon == 1 ? .3f : geometry ? .25f : .08f);
    }
    return 1;
}
