#include "Game/bh_game_app.h"
#include "Platform/bh_platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Network/bh_network_game.h"

static int parse_port(const char *number, unsigned long *port)
{
    if (!*number || number[strspn(number, "0123456789")])
        return 0;
    unsigned long value = strtoul(number, NULL, 10);
    if (!value || value > 65535)
        return 0;
    *port = value;
    return 1;
}

int main(int argc, char **argv)
{
    const char *assets = 0, *settings = 0, *level = NULL;
    int i, result, profile = 0, network = 0, vehicle = -1, bots = -1;
    unsigned long port = BH_NETWORK_PORT;
    int explicit_port = 0;
    const char *address = NULL;
    char join_host[16];
    for (i = 1; i < argc; ++i)
    {
#ifdef DEBUGGING
        if (!strcmp(argv[i], "--profile"))
        {
            profile = 1;
            continue;
        }
#endif
        if (!strcmp(argv[i], "--host") && !network)
            network = 1;
        else if (!strcmp(argv[i], "--join") && !network && i + 1 < argc)
        {
            address = argv[++i];
            network = 1;
        }
        else if (!strcmp(argv[i], "--port") && i + 1 < argc)
        {
            const char *number = argv[++i];
            if (!parse_port(number, &port))
                return 2;
            explicit_port = 1;
        }
        else if (!strcmp(argv[i], "--vehicle") && vehicle < 0 && i + 1 < argc)
        {
            const char *number = argv[++i];
            if (number[0] < '0' || number[0] >= '0' + BH_NETWORK_CARS || number[1])
            {
                fprintf(stderr, "Invalid --vehicle value.\n");
                return 2;
            }
            vehicle = number[0] - '0';
        }
        else if (!strcmp(argv[i], "--bots") && bots < 0 && i + 1 < argc)
        {
            const char *number = argv[++i];
            char *end;
            unsigned long count = strtoul(number, &end, 10);
            if (*number < '0' || *number > '9' || *end || count >= BH_NETWORK_PLAYERS)
            {
                fprintf(stderr, "--bots expects a count from 0 to %d.\n", BH_NETWORK_PLAYERS - 1);
                return 2;
            }
            bots = (int)count;
        }
        else if (!strcmp(argv[i], "--asset-dir") && i + 1 < argc)
            assets = argv[++i];
        else if (!strcmp(argv[i], "--settings-dir") && i + 1 < argc)
            settings = argv[++i];
        else if (!strcmp(argv[i], "--level") && !level && i + 1 < argc)
        {
            level = argv[++i];
            if (!bh_level_name_valid(level))
            {
                fprintf(stderr, "--level takes a package name such as crossroads (without .bhlevel).\n");
                return 2;
            }
        }
        else
            return 2;
    }
    if (address)
    {
        const char *separator = strchr(address, ':');
        if (separator)
        {
            size_t length = (size_t)(separator - address);
            unsigned long inline_port;
            if (!length || length >= sizeof(join_host) || !parse_port(separator + 1, &inline_port))
            {
                fprintf(stderr, "--join expects IPv4[:port], with a port from 1 to 65535.\n");
                return 2;
            }
            memcpy(join_host, address, length);
            join_host[length] = 0;
            address = join_host;
            if (!explicit_port)
                port = inline_port;
        }
    }
    if (address && level)
    {
        fprintf(stderr, "--join uses the host's level and cannot be combined with --level.\n");
        return 2;
    }
    if (vehicle >= 0 && !network)
    {
        fprintf(stderr, "--vehicle requires --host or --join.\n");
        return 2;
    }
    if (bots >= 0 && (!network || address))
    {
        fprintf(stderr, "--bots requires --host.\n");
        return 2;
    }
    if (!bh_sdl_paths(assets, settings))
        return 2;
    result = bh_game_app_run("GAME_DATA", bh_sdl_settings_file("source-preview.cfg"), profile,
                             address, network ? (unsigned short)port : 0, level, vehicle, bots < 0 ? 0 : bots);
    if (result)
        bh_sdl_error_dialog();
    return result;
}
