#include "bh_server_bot_world.h"
#include "../Physics/bh_collision_model.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BLOCK_LIMIT = 600, BLOCK_VARIABLES = 8 };

struct BHServerBotModel
{
    char name[17];
    BHGeometryModel model;
    BHCollisionModel collision;
    BHSegmentQuery segment;
    char variables[BLOCK_VARIABLES][32];
    int values[BLOCK_VARIABLES];
    char locations[BLOCK_VARIABLES][32];
    unsigned int location_count;
    unsigned long room_flags_set, room_flags_clear;
};

static int load_model(BHServerBotModel *block)
{
    char script[32], line[513], keyword[33], arg[32];
    size_t length = strlen(block->name);
    long grid = 10;
    unsigned long flags = 6;
    unsigned int depth = 0, variables = 0;
    BHVFile *file = NULL;
    if (length > 4 && !_stricmp(block->name + length - 4, ".bsp"))
    {
        snprintf(script, sizeof(script), "bsp\\%.*s.TXT", (int)length - 4, block->name);
        file = bh_vfile_open(script, "r");
    }
    /* Navigation depends on the static block metadata and location markers.
       Timers and gameplay actions belong to the client script VM. */
    while (file && bh_vfile_gets(line, 512, file))
    {
        int fields = sscanf(line, "%32s %31s", keyword, arg);
        if (fields < 1 || keyword[0] == ';')
            continue;
        if (!_stricmp(keyword, "timer") || !_stricmp(keyword, "timer2") || !_stricmp(keyword, "waitfor"))
            ++depth;
        else if (!_stricmp(keyword, "end") && depth)
            --depth;
        else if (fields == 2 && !_stricmp(keyword, "grid"))
            grid = strtol(arg, NULL, 10);
        else if (fields == 2 && !depth)
        {
            unsigned long room_flag = !_stricmp(keyword, "blockturn") ? 8 :
                                      !_stricmp(keyword, "blockvips") ? 16 : !_stricmp(keyword, "blockprey") ? 32 : 0;
            unsigned long flag = !_stricmp(keyword, "collision") ? 2 : 0;
            if (room_flag && !_stricmp(arg, "off"))
            {
                block->room_flags_set &= ~room_flag;
                block->room_flags_clear |= room_flag;
            }
            else if (room_flag && !_stricmp(arg, "on"))
            {
                block->room_flags_set |= room_flag;
                block->room_flags_clear &= ~room_flag;
            }
            else if (flag && !_stricmp(arg, "off"))
                flags &= ~flag;
            else if (flag && !_stricmp(arg, "on"))
                flags |= flag;
            else if (!_stricmp(keyword, "define") && variables < BLOCK_VARIABLES)
            {
                sscanf(line, "%*s %31s %d", block->variables[variables], block->values + variables);
                ++variables;
            }
            else if (!_stricmp(keyword, "location") && block->location_count < BLOCK_VARIABLES)
                strcpy(block->locations[block->location_count++], arg);
        }
    }
    if (file)
        bh_vfile_close(file);
    return bh_collision_model_init(&block->collision, NULL) &&
           bh_collision_model_load(&block->collision, block->name, "bsp\\", BH_BSP_PREFIX_FIRST) &&
           bh_geometry_model_init(&block->model, &block->collision.geometry, grid, flags) &&
           bh_segment_query_init(&block->segment, &block->collision.geometry);
}

static void set_room_flags(BHServerBotWorld *world, const BHLevelRecords *records, BHServerBotModel **bindings,
                           unsigned int count)
{
    unsigned int at = count;
    /* Script opcode 16 changes the owning room, falling back to the placement
       itself. Owners exist only after geometry construction. Apply initial
       placement scripts in reverse order, matching the client's initial timers
       (each newly created timer is inserted at the entity list head). */
    for (uint32_t i = records->placement_count; i-- > 0;)
        if (bindings[i])
        {
            const BHServerBotModel *model = bindings[i];
            BHWorldGeometry *placement = world->worlds + --at;
            BHWorldGeometry *room = placement->owner ? placement->owner : placement;
            room->query_flags = (room->query_flags & ~model->room_flags_clear) | model->room_flags_set;
        }
}

static void set_starts(BHServerBotWorld *world, const BHLevelRecords *records, BHServerBotModel **bindings)
{
    const BHLevelPlacementOverride **overrides = calloc(records->placement_count, sizeof(*overrides));
    unsigned char found[BH_NETWORK_PLAYERS] = {0};
    if (overrides)
        for (uint32_t i = 0; i < records->override_count; ++i)
            if (records->overrides[i].placement < records->placement_count)
                overrides[records->overrides[i].placement] = records->overrides + i;
    for (uint32_t i = 0; i < records->placement_count; ++i)
    {
        const BHServerBotModel *model = bindings[i];
        const BHLevelPlacement *placement = records->placements + i;
        if (!model)
            continue;
        for (unsigned int j = 0; j < model->location_count; ++j)
        {
            const char *name = model->locations[j];
            char *end;
            long index = strtol(name, &end, 10);
            if (*end)
            {
                index = -1;
                for (unsigned int var = 0; var < BLOCK_VARIABLES; ++var)
                    if (!_stricmp(name, model->variables[var]))
                    {
                        index = overrides && overrides[i] ? overrides[i]->values[var] : model->values[var];
                        break;
                    }
            }
            if (index >= 0 && index < BH_NETWORK_PLAYERS)
            {
                found[index] = 1;
                world->starts[index].position = (BHVec3){placement->coordinates[0], placement->coordinates[1],
                                                         placement->coordinates[2]};
                world->starts[index].angles.x = (placement->coordinates[3] & 3) * 1.5707963267948966;
            }
        }
    }
    free(overrides);
    for (unsigned int i = 0; i < BH_NETWORK_PLAYERS; ++i)
        if (!found[i])
        {
            BHWorldGeometry *room = world->graph.nodes[i * world->graph.node_count / BH_NETWORK_PLAYERS].placement;
            world->starts[i].position = (BHVec3){(room->minimum.x + room->maximum.x) * .5f,
                                                  (room->minimum.y + room->maximum.y) * .5f,
                                                  (room->minimum.z + room->maximum.z) * .5f};
        }
}

static int read_block_list(BHServerBotWorld *world)
{
    char line[513];
    BHVFile *file = bh_vfile_open("bsp\\blocks.txt", "r");
    if (!file)
        return 0;
    while (world->model_count < BLOCK_LIMIT && bh_vfile_gets(line, 512, file))
    {
        size_t length = strcspn(line, "\r\n");
        line[length] = 0;
        if (!_stricmp(line, "end"))
            break;
        if (length && length <= 16 && line[0] != ';')
            strcpy(world->models[world->model_count++].name, line);
    }
    bh_vfile_close(file);
    return world->model_count != 0;
}

int bh_server_bot_world_load(BHServerBotWorld *world, const BHLevelRecords *records, int custom)
{
    unsigned int count = 0;
    BHVFile *cache;
    int ok = 0;
    BHServerBotModel **bindings = calloc(records->placement_count, sizeof(*bindings));
    world->models = calloc(BLOCK_LIMIT, sizeof(*world->models));
    world->worlds = calloc(records->placement_count, sizeof(*world->worlds));
    world->rooms = calloc(records->placement_count, sizeof(*world->rooms));
    world->collision_rooms = calloc(records->placement_count, sizeof(*world->collision_rooms));
    world->wire.nodes = calloc(records->placement_count, sizeof(*world->wire.nodes));
    if (!bindings || !world->models || !world->worlds || !world->rooms || !world->collision_rooms ||
        !world->wire.nodes || !read_block_list(world))
        goto done;

    for (uint32_t i = 0; i < records->placement_count; ++i)
    {
        const BHLevelPlacement *place = records->placements + i;
        BHServerBotModel *model = NULL;
        for (unsigned int j = 0; j < world->model_count; ++j)
            if (!_strnicmp(world->models[j].name, place->model, 16))
            {
                model = world->models + j;
                break;
            }
        if (!model && !custom)
            continue;
        if (!model || (!model->model.geometry && !load_model(model)))
        {
            fprintf(stderr, "Could not load bot collision block %.16s.\n", place->model);
            goto done;
        }
        bindings[i] = model;
        BHWorldGeometry *room = world->worlds + count;
        room->model = &model->model;
        room->position = (BHVec3){place->coordinates[0], place->coordinates[1], place->coordinates[2]};
        room->flags = (unsigned long)place->coordinates[3];
        room->query_flags = model->model.flags;
        world->rooms[count].world = room;
        world->wire.nodes[count].placement = room;
        world->collision_rooms[count] = (BHWorldSegmentRoom){room, &model->segment, 1, &world->rooms[count].actors};
        ++count;
    }
    if (!count)
        goto done;
    for (unsigned int i = 0; i < count; ++i)
    {
        world->worlds[i].navigation.next = &world->worlds[(i + 1) % count].navigation;
        world->worlds[i].previous = &world->worlds[(i + count - 1) % count];
    }
    for (unsigned int i = 0; i < count; ++i)
        if (!bh_world_geometry_build(world->worlds + i, count))
            goto done;
    set_room_flags(world, records, bindings, count);
    for (unsigned int i = 0; i < count; ++i)
        if (!bh_portals_match(&world->worlds[i].navigation, count))
            goto done;
    if (!bh_navigation_init(&world->graph, NULL))
        goto done;
    cache = custom ? bh_vfile_open_level("level.pth") : bh_vfile_open("test.pth", "rb");
    ok = bh_navigation_build(&world->graph, world->worlds, count, cache) && world->graph.node_count &&
         bh_world_segment_init(&world->collision, world->worlds, count, world->collision_rooms, count, NULL, 0, 8);
    if (cache)
        bh_vfile_close(cache);
    if (ok)
    {
        world->wire.node_count = count;
        set_starts(world, records, bindings);
    }
done:
    free(bindings);
    return ok;
}

void bh_server_bot_world_close(BHServerBotWorld *world)
{
    for (unsigned int i = 0; i < world->model_count; ++i)
    {
        bh_segment_query_dispose(&world->models[i].segment);
        bh_collision_model_dispose(&world->models[i].collision);
    }
    bh_navigation_dispose(&world->graph);
    free(world->models);
    free(world->worlds);
    free(world->rooms);
    free(world->wire.nodes);
    free(world->collision_rooms);
    *world = (BHServerBotWorld){0};
}
