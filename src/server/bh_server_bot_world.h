#ifndef BH_SERVER_BOT_WORLD_H
#define BH_SERVER_BOT_WORLD_H

#include "../Assets/bh_level_records.h"
#include "../Network/bh_bot_controller.h"
#include "../World/bh_world_segment.h"

typedef struct BHServerBotModel BHServerBotModel;
typedef struct BHServerBotWorld
{
    BHServerBotModel *models;
    unsigned int model_count;
    BHWorldGeometry *worlds;
    BHPickupRoom *rooms;
    BHNavigation graph, wire;
    BHWorldSegmentRoom *collision_rooms;
    BHWorldSegmentContext collision;
    BHPlayerCameraStart starts[BH_NETWORK_PLAYERS];
} BHServerBotWorld;

int bh_server_bot_world_load(BHServerBotWorld *, const BHLevelRecords *, int custom);
void bh_server_bot_world_close(BHServerBotWorld *);

#endif
