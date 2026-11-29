#include "bh_network_bot_actor_simulation.h"
#include "../Game/Entities/bh_field_access.h"
#include "../Game/Weapons/bh_target_steering.h"
#include "../Camera/bh_camera_curve.h"
#include "../World/Routes/bh_route_choice.h"
#include "../World/Routes/bh_route_guided.h"
#include "../World/Routes/bh_route_curve_length.h"
#include "../Math/bh_round.h"
#include "../Math/bh_fp.h"
#include "../Math/bh_rotation.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

void bh_network_bot_bounce_begin(BHPhysicsState *state, const BHEntity *pose)
{
    memset(state, 0, sizeof(*state));
    for (unsigned int i = 0; i < 3; ++i)
        for (unsigned int j = 0; j < 3; ++j)
            state->pose.m[i][j] = bh_vec3_component(pose->basis + j, i);
    state->pose.m[0][3] = pose->position.x;
    state->pose.m[1][3] = pose->position.y;
    state->pose.m[2][3] = pose->position.z;
    state->last_clear = state->pose;
    state->velocity = pose->velocity;
    state->angular_velocity = pose->angular_velocity;
    state->euler = pose->euler;
    state->acceleration.y = 9.82f;
}

/* Nine rays cover a small car hull, including rotation, rather than requiring
   rendered vehicle models and mesh-pair workspaces on a dedicated server.
   At most two hull sweeps per malfunction tick; no allocations or effects. */
static int bounce_sweep(BHWorldSegmentContext *world, BHEntity *self, BHWorldGeometry *room,
                         const BHMat34 *start, const BHMat34 *end, BHWorldSegmentHit *out)
{
    BHWorldHit exclude = {.kind = BH_WORLD_HIT_ACTOR, .object.actor = self};
    int found = 0;
    for (unsigned int i = 0; i < 9; ++i)
    {
        BHVec3 offset = {0}, a, b;
        if (i)
            offset = (BHVec3){((i - 1) & 1) ? .7f : -.7f,
                              ((i - 1) & 2) ? .5f : -.5f,
                              ((i - 1) & 4) ? 1.5f : -1.5f};
        bh_mat34_transform_point(start, &offset, &a);
        bh_mat34_transform_point(end, &offset, &b);
        double dx = (double)b.x - a.x, dy = (double)b.y - a.y, dz = (double)b.z - a.z;
        if (dx * dx + dy * dy + dz * dz < 1e-12)
            continue;
        BHWorldSegmentHit hit = {0};
        BHWorldGeometry *cached = room;
        int result = bh_world_segment_run(world, &exclude, &cached, &a, &b, 1, &hit);
        if (result < 0)
            return -1;
        if (result && !isfinite(hit.fraction))
        {
            /* A ray lying on a collision face can report a coplanar 0/0
               intersection. Stop at the starting contact instead of feeding
               NaNs into the slide or contact response. */
            hit.fraction = 0;
            hit.point = a;
        }
        if (result && (!found || hit.fraction < out->fraction))
        {
            *out = hit;
            found = 1;
        }
    }
    return found;
}

static void bounce_move(BHMat34 *pose, const BHVec3 *movement, const BHVec3 *angles, float fraction)
{
    pose->m[0][3] += movement->x * fraction;
    pose->m[1][3] += movement->y * fraction;
    pose->m[2][3] += movement->z * fraction;
    bh_mat34_rotate_x(angles->x * fraction, pose);
    bh_mat34_rotate_y(angles->y * fraction, pose);
    bh_mat34_rotate_z(angles->z * fraction, pose);
}

/* Player event-2 response, without audio, damage feedback or presentation.
   Barletta mass/inertia and the original impulse/torque coefficients. */
static void bounce_contact(BHPhysicsState *state, const BHPhysicsContactPacket *contact)
{
    BHVec3 normal, arm = {contact->point.x - state->pose.m[0][3],
                          contact->point.y - state->pose.m[1][3],
                          contact->point.z - state->pose.m[2][3]}, local, torque;
    for (unsigned int i = 0; i < 3; ++i)
    {
        bh_vec3_set_component(&normal, i, state->pose.m[0][i] * contact->normal.x +
            state->pose.m[1][i] * contact->normal.y + state->pose.m[2][i] * contact->normal.z);
        bh_vec3_set_component(&local, i, state->pose.m[0][i] * arm.x +
            state->pose.m[1][i] * arm.y + state->pose.m[2][i] * arm.z);
    }
    bh_vec3_normalize(&local);
    bh_vec3_cross(&local, &normal, &torque);
    const BHVec3 inertia = {1416.666626f, 1666.666626f, 416.666656f};
    for (unsigned int i = 0; i < 3; ++i)
    {
        bh_vec3_set_component(&state->acceleration, i, bh_vec3_component(&state->acceleration, i) -
            bh_vec3_component(&contact->normal, i) * contact->impulse * 900);
        bh_vec3_set_component(&state->angular_acceleration, i,
            bh_vec3_component(&state->angular_acceleration, i) -
            bh_vec3_component(&torque, i) * contact->impulse * 1000 * 270 / bh_vec3_component(&inertia, i) * .5f);
        bh_vec3_set_component(&state->angular_velocity, i, bh_vec3_component(&state->angular_velocity, i) * .85f);
    }
}

int bh_network_bot_bounce_tick(BHPhysicsState *state, BHWorldSegmentContext *world,
                               BHEntity *self, BHEntity *pose)
{
    const float dt = 1.0f / 30;
    BHMat34 previous = state->pose, proposed;
    BHVec3 movement, angles;
    float margin;
    if (!world || !bh_physics_prepare(state, dt, 2, &movement, &angles, &margin))
        return 0;
    proposed = previous;
    bounce_move(&proposed, &movement, &angles, 1);
    BHWorldSegmentHit contact = {0};
    int hit = bounce_sweep(world, self, pose->world, &previous, &proposed, &contact);
    if (hit < 0)
        return 0;
    state->pose = previous;
    bounce_move(&state->pose, &movement, &angles, hit ? fmaxf(0, contact.fraction - .001f) : 1);
    if (hit)
    {
        BHSweepHit sweep = {.fraction = contact.fraction, .motion = movement, .surface_present = 1};
        sweep.surface.normal = contact.normal;
        sweep.surface.contact.point = contact.point;
        sweep.surface.flags = contact.material_flags;
        BHVec3 slide;
        if (!bh_physics_slide(&movement, &sweep, .9f, &slide))
            return 0;
        proposed = state->pose;
        bounce_move(&proposed, &slide, &(BHVec3){0}, 1);
        BHWorldSegmentHit slide_hit = {0};
        int blocked = bounce_sweep(world, self, pose->world, &state->pose, &proposed, &slide_hit);
        if (blocked < 0)
            return 0;
        bounce_move(&state->pose, &slide, &(BHVec3){0}, blocked ? fmaxf(0, slide_hit.fraction - .001f) : 1);
        BHPhysicsResponse response;
        if (!bh_physics_contact_response(&sweep, blocked ? slide_hit.fraction : 1, dt, 1000,
                contact.object.kind == BH_WORLD_HIT_ACTOR ? 1000 : -1, &state->acceleration, &response))
            return 0;
        if (response.emit_first)
            bounce_contact(state, &response.first);
    }
    if (!bh_physics_finish(state, &previous, dt, !hit))
        return 0;
    pose->position = (BHVec3){state->pose.m[0][3], state->pose.m[1][3], state->pose.m[2][3]};
    pose->velocity = state->velocity;
    pose->angular_velocity = state->angular_velocity;
    pose->euler = state->euler;
    for (unsigned int i = 0; i < 3; ++i)
        pose->basis[i] = (BHVec3){state->pose.m[0][i], state->pose.m[1][i], state->pose.m[2][i]};
    /* The AI brain keeps its private route membership until recovery. */
    BHWorldGeometry *room = bh_world_locate(world->first, world->world_count, pose->world, &pose->position, 0);
    if (room)
        pose->world = room;
    return 1;
}

int bh_network_bot_actor_simulation_init(BHNetworkBotActorSimulation *sim,
                                         const BHActorPursuitRouteContext *source, BHEntityPool *pool)
{
    memset(sim, 0, sizeof(*sim));
    if (!source || !source->route || !source->navigation || !source->route->rooms ||
        !source->route->room_count || !pool || !pool->capacity)
        return 0;
    BHPickupRoom *rooms = calloc(source->route->room_count, sizeof(*rooms));
    if (!rooms)
        return 0;
    for (unsigned long i = 0; i < source->route->room_count; ++i)
        rooms[i].world = source->route->rooms[i].world;
    sim->pool = pool;
    sim->route = *source->route;
    sim->route.rooms = rooms;
    sim->route.actor_limit = pool->capacity;
    sim->pursuit = *source;
    sim->pursuit.route = &sim->route;
    sim->pursuit.player = NULL;
    sim->pursuit.city_ids = NULL;
    return 1;
}

void bh_network_bot_actor_simulation_close(BHNetworkBotActorSimulation *sim)
{
    free(sim->route.rooms);
    memset(sim, 0, sizeof(*sim));
}

int bh_network_bot_actor_simulation_attach(BHNetworkBotActorSimulation *sim, BHEntity *actor)
{
    BHPickupRoom *room = bh_actor_route_room(&sim->route, actor->actor.current);
    if (!room)
        return 0;
    actor->actor.room_previous = NULL;
    actor->actor.room_next = room->actors;
    if (room->actors)
        room->actors->actor.room_previous = actor;
    room->actors = actor;
    return 1;
}

void bh_network_bot_actor_simulation_detach(BHNetworkBotActorSimulation *sim, BHEntity *actor)
{
    BHPickupRoom *room = bh_actor_route_room(&sim->route, actor->actor.current);
    BHEntity *previous = actor->actor.room_previous, *next = actor->actor.room_next;
    /* An actor whose construction failed before attach has no membership. */
    if (!room || (previous ? previous->actor.room_next != actor : room->actors != actor))
        return;
    if (previous)
        previous->actor.room_next = next;
    else
        room->actors = next;
    if (next)
        next->actor.room_previous = previous;
    actor->actor.room_previous = actor->actor.room_next = NULL;
}

static float rf(double value)
{
    float result;
    bh_round_float(&result, value);
    return result;
}

static double attack_product(double a, double b)
{
    return a * b;
}

typedef struct Motion { long event; BHVec3 position, velocity, acceleration; } Motion;
static int motion(BHNetworkBotActorSimulation *sim, BHEntity *actor, BHEntity *target, Motion *out)
{
    unsigned long generation = actor->generation;
    if (!target || !target->query)
    {
        sim->attack_error = 2;
        return 0;
    }
    out->event = 16;
    target->query(target, out);
    if (!bh_entity_is_active(sim->pool, actor) || actor->generation != generation)
    {
        sim->attack_error = 3;
        return 0;
    }
    return 1;
}

static void curve(BHActorRouteState *state, float phase, BHVec3 *out)
{
    bh_camera_curve(phase, out, state->controls, state->controls + 1, state->controls + 2, state->controls + 3);
}

static void offset(BHEntity *actor, BHVec3 *position)
{
    for (unsigned int i = 0; i < 3; ++i)
        bh_vec3_set_component(position, i, rf((double)bh_vec3_component(position, i) +
                                             bh_vec3_component(&actor->actor.offset, i)));
}

/* Decision/steering prefix of 00437ae0, with primary emissions returned to the
   networking controller instead of constructing original weapon entities. */
int bh_network_bot_actor_simulation_attack(BHNetworkBotActorSimulation *sim, BHEntity *entity, unsigned int *weapon)
{
    BHEntity *target;
    BHActorRouteState state;
    Motion m;
    BHVec3 predicted, change, p, q, direction, difference;
    float t, pursuit, distance;
    short frame, cooldown, primary;
    unsigned short next;
    unsigned long i;
    long total;
    int forced, have_motion = 0;
    double dot, inv, distance_exact, delta[3];
    *weapon = BH_NETWORK_BOT_NO_SHOT;
    sim->attack_error = 0;
    if (!entity || !bh_entity_is_active(sim->pool, entity) || !bh_math_environment_supported())
    {
        sim->attack_error = 1;
        return 0;
    }
    target = (BHEntity *)bh_field_i32(&entity->actor.target);
    bh_actor_route_read(entity, &state);
    if (!target)
        return 1;
    if (state.duration == 0)
    {
        sim->attack_error = 2;
        return 0;
    }
    t = rf((double)state.phase / state.duration);
    pursuit = bh_field_f32(&entity->actor.pursuit);
    forced = bh_field_i32(&entity->actor.forced_pursuit) != 0;
    if (forced)
    {
        if (!motion(sim, entity, target, &m))
            return 0;
        have_motion = 1;
        for (i = 0; i < 3; ++i)
        {
            double v = (double)((float *)&m.velocity)[i] - ((float *)&m.acceleration)[i] * (-.5);
            ((float *)&predicted)[i] = rf((double)((float *)&m.position)[i] - v * (-.5));
        }
        bh_world_clamp_point(state.current, &predicted);
        for (i = 0; i < 3; ++i)
        {
            double delta = (double)((float *)&predicted)[i] - ((float *)&state.controls[3])[i];
            double adjustment;
            /* 00437c3e spills Z difference; X/Y remain in x87. X/Y
               endpoint sums retain adjustment, Z reloads its float copy. */
            if (i == 2)
                delta = rf(delta);
            adjustment = (double)pursuit * delta * .03;
            ((float *)&change)[i] = rf(adjustment);
            ((float *)&state.controls[3])[i] =
                rf((i == 2 ? (double)((float *)&change)[i] : adjustment) + ((float *)&state.controls[3])[i]);
            ((float *)&state.controls[2])[i] = rf((double)((float *)&change)[i] + ((float *)&state.controls[2])[i]);
        }
        bh_world_clamp_point(state.current, state.controls + 3);
        bh_world_clamp_point(state.current, state.controls + 2);
        bh_actor_route_write(entity, &state);
    }
    frame = bh_field_i16(&entity->actor.attack_frame);
    if (frame < 0)
    {
        bh_field_store_u16(&entity->actor.attack_frame, frame + 1);
        return 1;
    }
    if (!frame)
    {
        short protected_player = target == sim->pursuit.player ? target->player.disabled_frames : 0;
        if (protected_player)
            return 1;
        if (!have_motion && !motion(sim, entity, target, &m))
            return 0;
        curve(&state, t, &p);
        offset(entity, &p);
        /* FST retains each difference for its product and the range
           comparison; only the later square root reloads distance. */
        for (i = 0; i < 3; ++i)
        {
            delta[i] = (double)((float *)&m.position)[i] - ((float *)&p)[i];
            ((float *)&difference)[i] = rf(delta[i]);
        }
        distance_exact = (delta[0] * difference.x + delta[1] * difference.y) + delta[2] * difference.z;
        distance = rf(distance_exact);
        if (_isnan(distance_exact) || distance_exact <= 40000)
        {
            curve(&state, rf((double)t - (-1.0 / 30.0)), &q);
            for (i = 0; i < 3; ++i)
                ((float *)&direction)[i] = rf((double)((float *)&q)[i] - ((float *)&p)[i]);
            bh_vec3_normalize(&direction);
            inv = 1.0 / sqrt(distance);
            dot = (attack_product(inv, difference.x) * direction.x + attack_product(inv, difference.y) * direction.y) +
                  attack_product(inv, difference.z) * direction.z;
            /* Original TEST AH,41 accepts unordered too: coincident
               target/actor positions must retain that firing decision. */
            if (_isnan(dot) || .98 - (double)pursuit * .03 <= dot)
                bh_field_store_u16(&entity->actor.attack_frame, 1);
        }
        return 1;
    }
    next = (unsigned short)(frame + 1);
    bh_field_store_u16(&entity->actor.attack_frame, next);
    total = bh_field_i32(&entity->actor.burst_frames);
    if ((short)next == total)
    {
        cooldown = bh_field_i16(&entity->actor.attack_cooldown);
        bh_field_store_u16(&entity->actor.attack_frame, -(long)cooldown);
        return 1;
    }
    if (next & 1)
        return 1;
    primary = bh_field_i16(&entity->actor.primary_weapon);
    if (primary != 1 || !(next & 2))
        *weapon = primary == 2 ? 0 : primary + 1;
    return 1;
}

static int fail(BHActorPursuitRouteContext *ctx, BHActorRouteError error)
{
    ctx->route->error = error;
    return 0;
}

static float stored(double value) { return rf(value); }

static int reset_duration(BHNetworkBotActorSimulation *sim, BHEntity *entity, BHActorRouteState *state)
{
    float length = bh_route_curve_length(state->controls);
    state->phase = 0;
    double duration = ((double)length + length) / ((double)state->speed * state->speed_scale);
    state->duration = stored(duration);
    double ticks = duration * 30;
    if (!isfinite(ticks) || ticks < -9223372036854775808.0 || ticks >= 9223372036854775808.0)
        return fail(&sim->pursuit, BH_ACTOR_ROUTE_NUMERICAL);
    state->duration_ticks = (unsigned short)(__int64)ticks;
    state->tick = bh_actor_route_now(&sim->route);
    return bh_actor_route_write(entity, state);
}

/* Route decisions from 00438ff0. Bots always have kind 6; their controller
   selects targets. Engine sounds and story surveillance announcements have no
   role here. Original curve construction and target controls remain shared. */
int bh_network_bot_actor_simulation_advance(BHNetworkBotActorSimulation *sim, BHEntity *entity)
{
    BHActorPursuitRouteContext *ctx = &sim->pursuit;
    BHActorRouteState state;
    BHWorldGeometry *room, *target_world = NULL, *preferred = NULL;
    BHEntity *target;
    long incoming = -1, outgoing, index, target_index, junction, forced;
    unsigned long i;
    float pursuit;
    double factor;
    if (!entity || !ctx->route->live_tick || !ctx->navigation || !bh_math_environment_supported())
        return fail(ctx, BH_ACTOR_ROUTE_ARGUMENT);
    bh_actor_route_read(entity, &state);
    room = state.next;
    target = entity->actor.target;
    forced = bh_field_i32(&entity->actor.forced_pursuit);
    if (forced)
    {
        state.controls[0] = state.controls[3];
        for (i = 0; i < 3; ++i)
            ((float *)&state.controls[1])[i] =
                stored(((double)((float *)&state.controls[3])[i] - ((float *)&state.controls[2])[i]) +
                       ((float *)&state.controls[0])[i]);
        bh_world_clamp_point(state.current, state.controls);
        bh_world_clamp_point(state.current, state.controls + 1);
        memcpy(state.controls + 3, &entity->actor.saved_end, 12);
        memcpy(state.controls + 2, &entity->actor.saved_tangent, 12);
        if (!reset_duration(sim, entity, &state))
            return 0;
        forced = 0;
        memcpy(&entity->actor.forced_pursuit, &forced, 4);
        ctx->route->error = BH_ACTOR_ROUTE_OK;
        return 1;
    }
    if (!room || !room->model || room->navigation.count != room->model->portal_count || room->navigation.count > 6)
        return fail(ctx, BH_ACTOR_ROUTE_TOPOLOGY);
    index = bh_navigation_find(ctx->navigation, room);
    if (index < 0)
        return fail(ctx, BH_ACTOR_ROUTE_TOPOLOGY);
    for (i = 0; i < room->navigation.count; ++i)
        if ((BHWorldGeometry *)room->navigation.portals[i].neighbor == state.current || incoming < 0)
            incoming = (long)i;
    pursuit = bh_field_f32(&entity->actor.pursuit);
    if (room->query_flags & 8)
    {
        if (!bh_route_guided_exit(entity, room, incoming, &outgoing))
            return fail(ctx, BH_ACTOR_ROUTE_TOPOLOGY);
    }
    else if (!target || (unsigned long)index >= ctx->navigation->junction_count)
    {
        if (!bh_route_choose_exit(entity, room, 0, incoming, &outgoing))
            return fail(ctx, BH_ACTOR_ROUTE_TOPOLOGY);
    }
    else
    {
        memcpy(&target_world, &target->world, 4);
        if (rand() > 0xccc)
        {
            if (target_world)
                for (i = 0; i < room->navigation.count && !preferred; ++i)
                    if ((pursuit >= .5 || (long)i != incoming) &&
                        (BHWorldGeometry *)room->navigation.portals[i].neighbor == target_world)
                        preferred = target_world;
            if (!preferred)
            {
                target_index = target_world ? bh_navigation_find(ctx->navigation, target_world) : index;
                if (target_index < 0)
                    return fail(ctx, BH_ACTOR_ROUTE_TOPOLOGY);
                if ((unsigned long)target_index >= ctx->navigation->junction_count)
                {
                    const BHNavigationNode *node = ctx->navigation->nodes + target_index;
                    junction = node->junction_first_port;
                    if (junction == index)
                        junction = node->junction_second_port;
                    else if (node->junction_second_port != index)
                    {
                        if (rand() < 0x4000 && node->junction_second_port >= 0)
                            junction = node->junction_second_port;
                        else
                            junction = node->junction_first_port;
                    }
                    if (junction < 0)
                        junction = index;
                    target_index = junction;
                }
                if ((unsigned long)target_index >= ctx->navigation->junction_count)
                    return fail(ctx, BH_ACTOR_ROUTE_TOPOLOGY);
                if (!ctx->navigation->routes.cells ||
                    ctx->navigation->routes.node_count != ctx->navigation->junction_count)
                    return fail(ctx, BH_ACTOR_ROUTE_TOPOLOGY);
                outgoing =
                    ctx->navigation->routes.cells[target_index * ctx->navigation->junction_count + index].exit_slot;
                if (outgoing >= 0 && (pursuit >= .5 || outgoing != incoming) &&
                    (unsigned long)outgoing < room->navigation.count)
                    preferred = (BHWorldGeometry *)room->navigation.portals[outgoing].neighbor;
            }
        }
        if (!bh_route_choose_exit(entity, room, preferred, incoming, &outgoing))
            return fail(ctx, BH_ACTOR_ROUTE_TOPOLOGY);
    }
    /* CRT random bias here is distinct from the actor-local generator used by route selection. */
    factor = 1.0 - state.jitter;
    state.u = stored(factor * state.u - ((double)state.jitter * rand()) * (-1.0 / 32768.0));
    state.v = stored(factor * state.v - ((double)rand() * state.jitter) * (-1.0 / 32768.0));
    memcpy(&entity->actor.u, &state.u, 4);
    memcpy(&entity->actor.v, &state.v, 4);
    if (!bh_actor_route_promote(ctx->route, entity, incoming, outgoing))
        return 0;
    bh_actor_route_read(entity, &state);
    target = (BHEntity *)bh_field_i32(&entity->actor.target);
    if (target)
    {
        short protected_player = 0;
        memcpy(&target_world, &target->world, 4);
        if (target == ctx->player)
            protected_player = target->player.disabled_frames;
        if (target_world == state.current && (!protected_player || target != ctx->player))
        {
            return bh_actor_pursuit_target_controls(ctx, entity);
        }
    }
    ctx->route->error = BH_ACTOR_ROUTE_OK;
    return 1;
}
