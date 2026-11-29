#ifndef BH_GAME_APP_H
#define BH_GAME_APP_H
/* Source-owned application composition; optional framerate capture. */
int bh_game_app_run(const char *data_directory, const char *settings_path, int profile,
                    const char *network_address, unsigned short network_port, const char *level, int vehicle,
                    unsigned int bots);
#endif
