#ifndef BH_NETWORK_BOT_ACTOR_SIMULATION_H
#define BH_NETWORK_BOT_ACTOR_SIMULATION_H
#include "../Game/Actors/bh_actor_pursuit_route.h"
#include "../Physics/bh_physics_response.h"
#include "../World/bh_world_segment.h"

/* Bot-only decision state. Geometry and the navigation graph are borrowed;
   room list heads are private, keeping AI brains out of collision/render lists.
   The original route promotion and target-control mathematics remain shared. */
typedef struct BHNetworkBotActorSimulation
{
    BHActorRouteContext route;
    BHActorPursuitRouteContext pursuit;
    BHEntityPool *pool;
    int attack_error;
} BHNetworkBotActorSimulation;

enum { BH_NETWORK_BOT_NO_SHOT = 3 };
int bh_network_bot_actor_simulation_init(BHNetworkBotActorSimulation *, const BHActorPursuitRouteContext *, BHEntityPool *);
void bh_network_bot_actor_simulation_close(BHNetworkBotActorSimulation *);
int bh_network_bot_actor_simulation_attach(BHNetworkBotActorSimulation *, BHEntity *);
void bh_network_bot_actor_simulation_detach(BHNetworkBotActorSimulation *, BHEntity *);
/* weapon receives the multiplayer primary type, or BH_NETWORK_BOT_NO_SHOT. */
int bh_network_bot_actor_simulation_attack(BHNetworkBotActorSimulation *, BHEntity *, unsigned int *weapon);
int bh_network_bot_actor_simulation_advance(BHNetworkBotActorSimulation *, BHEntity *);
/* Authoritative malfunction physics; poses use the normal player channel.
   The lightweight swept hull borrows existing world collision queries. */
void bh_network_bot_bounce_begin(BHPhysicsState *, const BHEntity *);
int bh_network_bot_bounce_tick(BHPhysicsState *, BHWorldSegmentContext *, BHEntity *self, BHEntity *pose);
#endif
