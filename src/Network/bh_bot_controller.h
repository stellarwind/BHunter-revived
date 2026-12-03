#ifndef BH_BOT_CONTROLLER_H
#define BH_BOT_CONTROLLER_H
#include "bh_network_bot_actor_simulation.h"
#include "../Game/Actors/bh_remote_prediction.h"
#include "../Game/Player/bh_player_camera.h"
#include "bh_network_game.h"

typedef struct BHBotCandidate
{
    BHEntity *entity;
    BHWorldGeometry *world;
    BHVec3 position, velocity, acceleration;
} BHBotCandidate;

typedef struct BHMultiplayerBot
{
    BHEntity *brain;
    BHEntity pose, target_motion;
    BHEntity *ship;
    unsigned int slot, target_slot, killer, death_frames, shield_frames;
    unsigned int damage_cycles;
    int malfunction;
    BHPhysicsState bounce;
    BHEntity *collision_entity;
    unsigned char shot[5];
    int firing;
    unsigned int spawn_index; /* Source-owned custom spawn identity, retained for this life. */
} BHMultiplayerBot;

typedef struct BHBotController
{
    BHEntityPool pool;
    BHNetworkBotActorSimulation actors;
    BHWorldSegmentContext *collision;
    BHMultiplayerBot slots[BH_NETWORK_PLAYERS];
    BHPlayerCameraStart custom_starts[BH_NETWORK_PLAYERS - 1];
    unsigned int custom_start_count;
} BHBotController;

uint32_t bh_bot_random(uint32_t *);
void bh_bot_name(const BHNetworkGame *, uint32_t *, char name[32]);
double bh_bot_distance_squared(const BHVec3 *, const BHVec3 *);
int bh_bot_controller_init(BHBotController *, const BHActorPursuitRouteContext *);
void bh_bot_controller_close(BHBotController *);
int bh_bot_spawn(BHBotController *, unsigned int slot, const BHPlayerCameraStart *, uint32_t *);
void bh_bot_remove(BHBotController *, unsigned int slot);
typedef enum BHBotTickResult
{
    BH_BOT_TICK_ERROR = -1,
    BH_BOT_TICK_NORMAL,
    BH_BOT_TICK_DIED,
    BH_BOT_TICK_RESPAWN,
    BH_BOT_TICK_WRECK,
    BH_BOT_TICK_HIDDEN,
    BH_BOT_TICK_MALFUNCTION
} BHBotTickResult;
/* One-shot lifecycle events; presentation uses the existing player protocol. */
int bh_bot_tick(BHBotController *, unsigned int slot, const BHBotCandidate candidates[BH_NETWORK_PLAYERS]);
int bh_bot_hurt(BHMultiplayerBot *, float severity, unsigned int attacker);
unsigned char bh_bot_pose_flags(const BHMultiplayerBot *);
/* Periodic poses are staggered across slots; shots and state transitions send
   immediately in both hosting modes. */
int bh_bot_pose_due(const BHMultiplayerBot *, unsigned short tick, unsigned char previous_flags, int event);
#endif
