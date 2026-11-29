#ifndef BH_NETWORK_BOT_WEAPON_SIM_H
#define BH_NETWORK_BOT_WEAPON_SIM_H
#include "../World/bh_world_segment.h"
#include <stdint.h>

typedef struct BHNetworkBotProjectile BHNetworkBotProjectile;
typedef void (*BHNetworkBotWeaponHit)(void *, unsigned int owner, const BHWorldHit *, float damage);
typedef struct BHNetworkBotWeaponSim
{
    BHNetworkBotProjectile *projectiles;
    BHWorldSegmentContext *world;
    BHNetworkBotWeaponHit apply_hit;
    void *user;
    uint32_t random;
    unsigned short muzzle_phase[8];
    unsigned long shots, hits, bounces, expired;
    int error;
} BHNetworkBotWeaponSim;

/* Bot-only copies of the three multiplayer primary weapon rules. No graphics,
   audio, original weapon contexts or transport are owned by this simulator.
   Hit callbacks must keep the simulator alive until the call returns. */
int bh_network_bot_weapon_sim_init(BHNetworkBotWeaponSim *, BHWorldSegmentContext *,
                                    BHNetworkBotWeaponHit, void *user, uint32_t seed);
void bh_network_bot_weapon_sim_close(BHNetworkBotWeaponSim *);
void bh_network_bot_weapon_sim_forget(BHNetworkBotWeaponSim *, unsigned int slot, BHEntity *entity);
int bh_network_bot_weapon_sim_fire(BHNetworkBotWeaponSim *, unsigned int owner, unsigned int weapon,
                                    BHEntity *source, BHEntity *target, const BHEntity *pose);
int bh_network_bot_weapon_sim_tick(BHNetworkBotWeaponSim *);
#endif
