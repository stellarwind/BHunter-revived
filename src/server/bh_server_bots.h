#ifndef BH_SERVER_BOTS_H
#define BH_SERVER_BOTS_H
#include "bh_server_session.h"
typedef struct BHServerBots BHServerBots;
BHServerBots *bh_server_bots_load(BHServerSession *, const BHLevelRecords *, unsigned int count, int custom);
void bh_server_bots_close(BHServerBots *);
#endif
