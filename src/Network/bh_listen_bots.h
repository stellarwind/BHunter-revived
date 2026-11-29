#ifndef BH_LISTEN_BOTS_H
#define BH_LISTEN_BOTS_H
#include "../Game/Actors/bh_remote_messages.h"
#include "bh_bot_controller.h"
#include "bh_network_bot_weapon_sim.h"
typedef struct BHListenBots
{
    BHBotController ai;
    BHNetworkBotWeaponSim weapons;
    BHEntityCallback remote_query[BH_NETWORK_PLAYERS];
    BHRemoteMessages *messages;
    const BHPlayerCameraStart *starts;
    uint32_t random;
    unsigned int count;
    const char *error;
    unsigned int error_slot;
} BHListenBots;
int bh_listen_bots_start(BHListenBots *, unsigned int, BHRemoteMessages *,
                              const BHPlayerCameraStart *, const BHActorPursuitRouteContext *);
int bh_listen_bots_tick(BHListenBots *, BHNetworkRoster, void *);
void bh_listen_bots_close(BHListenBots *);
void bh_listen_bots_roster(BHListenBots *, unsigned int slot);
#endif
