/* Standalone host for the recovered editor. Application ownership stays here;
   rendering, input, assets and editing operations use the shared engine APIs. */
#include "bh_original_editor.h"
#include "bh_editor_control.h"
#include "../../Platform/bh_platform.h"
#include "../../Config/bh_config.h"
#include "../../Config/bh_game_settings.h"
#include "../../Input/bh_input_devices.h"
#include "../../Input/bh_input_messages.h"
#include "../../Graphics/bh_render_startup.h"
#include "../../Graphics/bh_renderer.h"
#include "../../Graphics/bh_render_material.h"
#include "../../Graphics/bh_render_execute.h"
#include "../../Graphics/bh_present_begin.h"
#include "../../Graphics/bh_primitive_dispatch.h"
#include "../../Graphics/Geometry/bh_sprite_quad.h"
#include "../../Graphics/bh_horizon_color.h"
#include "../../Graphics/Models/bh_model_path.h"
#include "../../Graphics/Textures/bh_texture_policy.h"
#include "../../Graphics/Textures/bh_texture_controls.h"
#include "../../World/bh_light_config.h"
#include "../../Audio/bh_sound_startup.h"
#include "../../Assets/bh_level_records.h"
#include "../../Assets/bh_vfile.h"
#include "../../Math/bh_fp.h"
#include "../../Math/bh_rotation.h"
#include "../../Graphics/bh_render_interpolation.h"
#include "../Entities/bh_field_access.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <math.h>
#define EDITOR_WORLD_CAPACITY 6000
#define EDITOR_CATALOG_LABEL_HEIGHT 48
#define N(a) (sizeof(a) / sizeof((a)[0]))
typedef struct BHEditorPreviewBounds
{
    BHVec3 center;
    float radius;
} BHEditorPreviewBounds;

typedef struct BHOriginalEditor
{
    int hardware, fullscreen, error;
    const char *failure_function;
    int failure_line;
    char config_path[512];
    long width, height;
    BHVec3 zero;
    BHConfig config;
    BHInputSnapshot snapshot;
    BHPlayerInputOwner inputs;
    BHInputCollection collection;
    BHInputDevices devices;
    BHDrawQueue queue;
    BHTextQueue text;
    BHRenderer *draw;
    BHRenderSurface *primary, *target;
    BHDeviceName device_names[8];
    BHRenderMode render_mode;
    BHRenderMaterial material;
    BHViewConfig view;
    BHMainCamera main_camera;
    BHClipContext clip;
    BHScreenClipContext screen_clip;
    BHAttributeClipContext attribute_clip;
    BHLightConfig light;
    BHLightContext lights;
    BHModelContext models;
    BHRenderResources resources;
    BHModelInstanceContext prototype;
    BHAtlasContext atlas;
    BHRenderState render_state;
    BHPrimitiveDispatch primitive;
    BHHorizonColor horizon_colors;
    BHSpriteBillboardContext billboard;
    BHSpriteOrientedContext oriented;
    BHSpriteOrientedVertex path[4096];
    BHSpriteQuadContext sprite_quad;
    BHScreenQuadContext screen_quad;
    BHPickupDrawContext pickup_draw;
    BHDrawResourceContext resource_draw;
    BHDrawSubmitContext model_submit;
    BHDrawBillboardSubmitContext billboard_submit;
    BHScreenQuadSubmit screen_submit;
    BHQuadQueueContext quad_submit;
    BHPathQueueContext path_submit;
    BHSegmentQueueContext segment_submit;
    BHDrawControlContext controls;
    BHPortalClipCache portal_cache;
    BHHorizonContext horizon;
    BHHorizonQueueContext horizon_submit;
    BHFlareSubmit flare_submit;
    BHFrameDisplay display;
    BHFadeContext fade;
    BHPresentContext present;
    BHPresentBegin begin;
    BHRenderExecute render;
    BHGdiText gdi;
    BHSoundQueue sound;
    BHSoundStartupStats sound_stats;
    BHSoundLoad sounds;
    BHScriptVMContext vm;
    BHScriptLifetimeContext lifetime;
    BHScriptParse parser;
    BHScriptBlocks blocks;
    BHEditorPreviewBounds preview_bounds[600];
    BHEntityPool pool;
    BHEditorWorld editor_world;
    BHEditorControl editor;
    BHEditorNode *nodes[EDITOR_WORLD_CAPACITY];
    BHLevelRecords level_records;
    BHEditorInput editor_input;
    BHPlayerInputState editor_state;
    BHScriptBrowser browser;
    BHEditorNumericContext numeric;
} BHOriginalEditor;

static int record_failure(BHOriginalEditor *app, int code, const char *function, int line)
{
    app->error = code;
    if (!app->failure_function)
    {
        app->failure_function = function;
        app->failure_line = line;
    }
    return 0;
}
#define failure(app, code) record_failure((app), (code), __func__, __LINE__)

static int restore_display(BHOriginalEditor *app)
{
    BHRenderSurface *surfaces[2];
    HRESULT hr;
    unsigned long i;

    surfaces[0] = app->primary;
    surfaces[1] = app->target;
    for (i = 0; i < 2; ++i)
        if (surfaces[i])
        {
            hr = bh_renderer_surface_status(surfaces[i]);
            if (hr == DDERR_SURFACELOST)
                hr = bh_renderer_surface_restore(surfaces[i]);
            if (FAILED(hr))
            {
                return failure(app, 13);
            }
        }
    return 1;
}

static void sdl_input(const BHPlatformEvent *event, void *user)
{
    BHOriginalEditor *app = (BHOriginalEditor *)user;
    bh_input_event(&app->snapshot, event);
}

static BHTextureImage *image(unsigned long handle, void *user)
{
    BHOriginalEditor *app = (BHOriginalEditor *)user;
    BHTextureImage *texture_image;
    for (texture_image = app->render_mode.engine.textures.images; texture_image; texture_image = texture_image->next)
        if ((unsigned long)texture_image == handle)
            return texture_image;
    return 0;
}

static int polygon(BHClipVertex *ring, BHTextureImage *texture, unsigned long color, void *user)
{
    BHOriginalEditor *app = (BHOriginalEditor *)user;
    int result;
    app->primitive.raster.pixels = app->display.color_pixels;
    app->primitive.raster.pitch = app->display.color_pitch;
    app->primitive.raster.depth = (unsigned short *)app->display.auxiliary_pixels;
    app->primitive.raster.depth_pitch = app->display.auxiliary_pitch;
    result = bh_primitive_emit(&app->primitive, texture, ring, color);
    return result;
}

static int scalar_polygon(BHClipVertex *ring, BHTextureImage *texture, unsigned long color, void *user)
{
    BHOriginalEditor *app = (BHOriginalEditor *)user;
    int result;
    (void)color;
    app->primitive.raster.pixels = app->display.color_pixels;
    app->primitive.raster.pitch = app->display.color_pitch;
    app->primitive.raster.depth = (unsigned short *)app->display.auxiliary_pixels;
    app->primitive.raster.depth_pitch = app->display.auxiliary_pitch;
    result = bh_primitive_emit_scalar(&app->primitive, texture, ring);
    return result;
}

static int horizon_polygon(BHClipVertex *ring, BHTextureImage *texture, int gradient, const float rgb[3], void *user)
{
    BHOriginalEditor *app = (BHOriginalEditor *)user;
    int result;
    unsigned long color = (unsigned long)rgb[0] * 0x10000UL + (unsigned long)rgb[1] * 0x100UL + (unsigned long)rgb[2];
    if (!gradient)
        return polygon(ring, texture, 0x80ffffffUL, user);
    app->primitive.raster.pixels = app->display.color_pixels;
    app->primitive.raster.pitch = app->display.color_pitch;
    app->primitive.raster.depth = (unsigned short *)app->display.auxiliary_pixels;
    app->primitive.raster.depth_pitch = app->display.auxiliary_pitch;
    result = bh_primitive_emit_gradient(&app->primitive, texture, ring, color);
    return result;
}

static int platform(BHOriginalEditor *app, int hidden)
{
    DDSURFACEDESC surface;
    BHSoftwareRaster raster;
    if (!bh_sdl_open(hidden, sdl_input, app))
        return failure(app, 3);
    strcpy(app->device_names[0].name, "SDL3 GPU");
    if (!bh_config_init(&app->config, 0) || !bh_config_bootstrap(&app->config, app->config_path, app->device_names, 1))
        return failure(app, 6);
    app->hardware = 1;
    app->fullscreen = 1; /* Internal flip path; SDL independently owns window mode. */
    if (bh_renderer_create(&app->draw) != DD_OK)
        return failure(app, 4);
    memset(&surface, 0, sizeof(surface));
    surface.dwSize = sizeof(surface);
    surface.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    surface.dwWidth = app->width;
    surface.dwHeight = app->height;
    surface.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    if (bh_renderer_surface_create(app->draw, &surface, &app->primary) != DD_OK)
        return failure(app, 4);
    surface.ddsCaps.dwCaps = DDSCAPS_3DDEVICE;
    if (bh_renderer_surface_create(app->draw, &surface, &app->target) != DD_OK ||
        !bh_render_startup_hardware(&app->render_mode.engine, app->draw, app->target, app->primary, app->width,
                                    app->height, 16))
        return failure(app, 4);
    app->render_mode.screen = app->primary;
    app->render_mode.render = app->target;
    bh_renderer_surface_retain(app->primary);
    bh_renderer_surface_retain(app->target);
    if (app->hardware && !bh_texture_bind_display(&app->render_mode.engine.textures, &app->render_mode.engine.pixel))
        return failure(app, 4);
    if (!bh_view_config_init(&app->view, app->width, app->height) ||
        !bh_main_camera_settings(&app->view, bh_sdl_fov_degrees(), .05, 25000) ||
        !bh_main_camera_pose(&app->view, &app->main_camera, 0, 0, 0, 0, 0, 0) ||
        !bh_clip_init(&app->clip, app->view.near_z, app->view.far_z, 0, (float)app->width, 0, (float)app->height) ||
        !bh_screen_clip_init(&app->screen_clip, app->view.near_z, app->view.far_z, 0, (float)app->width, 0,
                             (float)app->height) ||
        !bh_attribute_clip_init(&app->attribute_clip, app->view.near_z, app->view.far_z, 0, (float)app->width, 0,
                                (float)app->height))
        return failure(app, 5);
    if (!bh_render_state_init(&app->render_state, &app->render_mode.engine.textures) ||
        !bh_horizon_color_init(&app->horizon_colors, &app->render_mode.engine.textures))
        return failure(app, 5);
    memset(&raster, 0, sizeof(raster));
    raster.width = app->width;
    raster.height = app->height;
    raster.near_z = app->view.near_z;
    raster.tables = &app->render_mode.engine.tables;
    raster.gradient = &app->horizon_colors;
    if (!bh_primitive_dispatch_init(&app->primitive, &app->render_state, &raster, 0, (float)app->width, 0,
                                    (float)app->height))
        return failure(app, 5);
    app->prototype.camera = &app->main_camera;
    app->prototype.config = &app->view;
    app->prototype.clip = &app->clip;
    app->prototype.emit = polygon;
    app->prototype.emit_user = app;
    app->prototype.light_config = &app->light;
    app->prototype.lights = &app->lights;
    app->prototype.light_reference = &app->zero;
    app->prototype.texture_mask = 0xffffffffUL;
    app->prototype.base_color = 0xff000000UL;
    if (!bh_model_context_init(&app->models, &app->render_mode.engine.textures, 0) ||
        !bh_model_path_set(&app->models, "bsp", 0) ||
        !bh_render_resources_init(&app->resources, &app->models, &app->prototype, 0) ||
        !bh_atlas_context_init(&app->atlas, &app->render_mode.engine.textures, 320))
        return failure(app, 5);
    app->billboard.camera = &app->main_camera;
    app->billboard.config = &app->view;
    app->billboard.clip = &app->screen_clip;
    app->billboard.emit = polygon;
    app->billboard.emit_user = app;
    app->oriented.path = app->path;
    app->oriented.capacity = N(app->path);
    app->oriented.clip = &app->attribute_clip;
    app->oriented.emit = scalar_polygon;
    app->oriented.emit_user = app;
    app->oriented.near_z = app->view.near_z;
    app->oriented.projection_scale = app->main_camera.focal;
    app->sprite_quad.camera = &app->main_camera;
    app->sprite_quad.clip = &app->clip;
    app->sprite_quad.directional = &app->light;
    app->sprite_quad.world_lights = &app->lights;
    app->sprite_quad.emit = polygon;
    app->sprite_quad.emit_user = app;
    app->screen_quad.view = &app->view;
    app->screen_quad.clip = &app->screen_clip;
    app->screen_quad.emit = polygon;
    app->screen_quad.emit_user = app;
    app->pickup_draw.queue = &app->queue;
    app->pickup_draw.camera = &app->main_camera;
    app->pickup_draw.view = &app->view;
    app->pickup_draw.clip = &app->screen_clip;
    app->pickup_draw.emit = polygon;
    app->pickup_draw.emit_user = app;
    app->pickup_draw.display_depth =
        app->width; /* Legacy field name: original004e2998 is viewport width, not bit depth. */
    app->resource_draw.camera = &app->main_camera;
    app->resource_draw.config = &app->view;
    app->resource_draw.billboard = &app->billboard;
    app->resource_draw.oriented = &app->oriented;
    app->model_submit.draw = &app->resource_draw;
    app->model_submit.lookup = bh_render_resources_lookup;
    app->model_submit.lookup_user = &app->resources;
    app->billboard_submit.draw = &app->billboard;
    app->billboard_submit.lookup = image;
    app->billboard_submit.lookup_user = app;
    app->screen_submit.draw = &app->screen_quad;
    app->screen_submit.lookup = image;
    app->screen_submit.lookup_user = app;
    app->quad_submit.draw = &app->sprite_quad;
    app->quad_submit.lookup = image;
    app->quad_submit.lookup_user = app;
    app->path_submit.view = &app->view;
    app->path_submit.camera = &app->main_camera;
    app->path_submit.draw = &app->oriented;
    app->path_submit.lookup = image;
    app->path_submit.lookup_user = app;
    app->segment_submit.camera = &app->main_camera;
    app->segment_submit.draw = &app->oriented;
    app->segment_submit.lookup = image;
    app->segment_submit.lookup_user = app;
    app->controls.view = &app->view;
    app->controls.camera = &app->main_camera;
    app->controls.portal_cache = &app->portal_cache;
    app->controls.resources = &app->resources;
    app->controls.model_clip = &app->clip;
    app->controls.screen_clip = &app->screen_clip;
    app->controls.attribute_clip = &app->attribute_clip;
    app->horizon.color_mode = app->render_mode.engine.bytes_per_pixel;
    app->horizon.camera = &app->main_camera;
    app->horizon.clip = &app->attribute_clip;
    app->horizon.state = &app->render_state;
    app->horizon.colors = &app->horizon_colors;
    app->horizon.emit = horizon_polygon;
    app->horizon.user = app;
    app->horizon_submit.draw = &app->horizon;
    app->horizon_submit.lookup = image;
    app->horizon_submit.lookup_user = app;
    app->flare_submit.camera = &app->main_camera;
    app->flare_submit.view = &app->view;
    app->flare_submit.width = app->width;
    app->flare_submit.height = app->height;
    app->flare_submit.screen = &app->screen_submit;
    app->display.textures = &app->render_mode.engine.textures;
    app->display.atlas = &app->atlas;
    app->display.color = app->target;
    app->display.auxiliary = app->render_mode.engine.depth;
    app->display.auxiliary_bytes = app->width * app->height * 2;
    app->fade.render = &app->render_state;
    app->fade.width = app->width;
    app->fade.height = app->height;
    app->fade.pixel_bytes = 2;
    app->fade.near_plane = app->view.near_z;
    app->fade.masks[0] = 0xf800;
    app->fade.masks[1] = 0x7e0;
    app->fade.masks[2] = 31;
    app->fade.extract[0] = 11;
    app->fade.extract[1] = 5;
    app->fade.expand[0] = app->fade.expand[2] = 3;
    app->fade.expand[1] = 2;
    app->fade.cached_amount = -1;
    app->present.fade = &app->fade;
    app->present.color = app->target;
    app->present.auxiliary = app->render_mode.engine.depth;
    app->begin.present = &app->present;
    app->gdi.display = &app->display;
    app->render.display = &app->display;
    app->render.text = &app->text;
    app->render.atlas = &app->atlas;
    app->render.draw = &app->queue;
    app->render.view = &app->view;
    app->render.camera = &app->main_camera;
    app->render.state = &app->render_state;
    app->render.horizon = &app->horizon_submit;
    app->render.image_lookup = image;
    app->render.image_user = app;
    app->render.model = &app->model_submit;
    app->render.billboard = &app->billboard_submit;
    app->render.controls = &app->controls;
    app->render.screen = &app->screen_submit;
    app->render.rect = &app->pickup_draw;
    app->render.plane = &app->quad_submit;
    app->render.path = &app->path_submit;
    app->render.segment = &app->segment_submit;
    app->render.fade = &app->fade;
    app->render.flare = &app->flare_submit;
    app->render.light = &app->light;
    app->render.gdi = &app->gdi;
    return 1;
}

static void original_editor_layout_text(BHOriginalEditor *app)
{
    /* Catalog labels already follow its scrolling grid, including offscreen
       rows. Applying the scene footer layout would detach them from cells. */
    if (app->editor_world.catalog_open)
        return;
    /* The baked overlay font reaches 24 rows below its text origin. Keep the
       recovered clipboard line (y=455) above the standalone host's footer. */
    for (unsigned long i = 0; i < app->queue.count; ++i)
    {
        BHDrawCommand *command = app->queue.commands + i;
        if (command->kind != BH_DRAW_GDI_TEXT)
            continue;
        short x = (short)command->resource, y = (short)(command->resource >> 16);
        if (x < 4)
            x = 4; /* Some glyphs have a negative left bearing. */
        if (y >= 455)
            y = (short)(app->height - 56);
        command->resource = (unsigned short)x | ((unsigned long)(unsigned short)y << 16);
    }
}

static int original_editor_preview_bounds(BHOriginalEditor *app)
{
    for (unsigned long i = 0; i < app->blocks.count; ++i)
    {
        const BHDrawResource *resource = bh_render_resources_lookup(app->blocks.blocks[i].resource, &app->resources);
        if (!resource || resource->tag != BH_RESOURCE_TAG_MODEL)
            return failure(app, 9);
        const BHModel *model = resource->data.model.instance->model;
        if (!model || !model->vertex_count)
            return failure(app, 9);
        BHVec3 low = {INFINITY, INFINITY, INFINITY}, high = {-INFINITY, -INFINITY, -INFINITY};
        for (unsigned long j = 0; j < model->vertex_count; ++j)
        {
            const BHBspVertex *v = model->vertices + j;
            low.x = fminf(low.x, v->x); high.x = fmaxf(high.x, v->x);
            low.y = fminf(low.y, v->y); high.y = fmaxf(high.y, v->y);
            low.z = fminf(low.z, v->z); high.z = fmaxf(high.z, v->z);
        }
        app->preview_bounds[i].center = (BHVec3){(low.x + high.x) * .5f,
            (low.y + high.y) * .5f, (low.z + high.z) * .5f};
        float dx = high.x - low.x, dy = high.y - low.y, dz = high.z - low.z;
        app->preview_bounds[i].radius = fmaxf(.01f, sqrtf(dx * dx + dy * dy + dz * dz) * .5f);
    }
    return 1;
}

/* Typed view of the existing model-command payload, not entity storage. */
typedef struct BHEditorPreviewPose
{
    BHVec3 position, angles;
    float modulation;
} BHEditorPreviewPose;
static_assert(sizeof(BHEditorPreviewPose) == 28 && offsetof(BHEditorPreviewPose, angles) == 12 &&
              offsetof(BHEditorPreviewPose, modulation) == 24, "model preview command payload");

static void original_editor_layout_catalog(BHOriginalEditor *app)
{
    if (!app->editor_world.catalog_open)
        return;
    float step = (float)(app->browser.height / 5);
    float focal = (float)((app->view.width * .5) / tan(app->view.fov * .5));
    float origin_x = app->view.origin_x + app->view.width * .5f;
    float origin_y = app->view.origin_y + app->view.height * .5f;
    for (unsigned long i = 0; i < app->queue.count; ++i)
    {
        BHDrawCommand *command = app->queue.commands + i;
        if (command->kind != BH_DRAW_MODEL_RESOURCE)
            continue;
        unsigned long index;
        for (index = 0; index < app->blocks.count; ++index)
            if (app->blocks.blocks[index].resource == command->resource)
                break;
        if (index == app->blocks.count)
            continue;
        BHEditorPreviewPose pose;
        memcpy(&pose, command->words, sizeof(pose));
        BHMat34 rotation = {0};
        rotation.m[0][0] = rotation.m[1][1] = rotation.m[2][2] = 1;
        bh_mat34_rotate_y(pose.angles.x, &rotation);
        bh_mat34_rotate_x(pose.angles.y, &rotation);
        bh_mat34_rotate_z(pose.angles.z, &rotation);
        BHVec3 center;
        bh_mat34_transform_point(&rotation, &app->preview_bounds[index].center, &center);
        float x = ((float)(index % app->blocks.columns) + app->browser.offset_x + .5f) * step;
        /* Reserve two label lines above the mesh: model name and room/prop. */
        float top = ((float)(index / app->blocks.columns) + app->browser.offset_y) * step;
        float y = top + (step + EDITOR_CATALOG_LABEL_HEIGHT) * .5f;
        float radius = app->preview_bounds[index].radius;
        float depth = radius + radius * (focal + fmaxf(fabsf(x - origin_x), fabsf(y - origin_y))) /
            ((step - EDITOR_CATALOG_LABEL_HEIGHT) * .45f);
        pose.position = (BHVec3){(x - origin_x) * depth / focal - center.x,
            (y - origin_y) * depth / focal - center.y, depth - center.z};
        memcpy(command->words, &pose, sizeof(pose));
        unsigned long portals = app->blocks.blocks[index].model.portal_count;
        char label[32];
        if (portals)
            snprintf(label, sizeof(label), "Room - %lu portals", portals);
        else
            strcpy(label, "Prop");
        if (bh_gdi_text_queue(&app->queue, (short)(x - step * .5f + 4), (short)(top + 24),
                              label, portals ? 0x9fe0c0 : 0xc0ccd6) != 1)
        {
            failure(app, 12);
            return;
        }
    }
}

static int render_frame(BHOriginalEditor *app, BHDrawQueue *queue)
{
    bh_original_editor_text_catalog(app->editor_world.catalog_open);
    int ok;
    BHDrawQueue *saved;
    if (!restore_display(app))
        return 0;
    if (!bh_present_begin(&app->begin))
        return failure(app, 13);
    app->display.color_pixels = app->fade.pixels;
    app->display.color_pitch = app->fade.pitch;
    app->display.auxiliary_pixels = app->begin.auxiliary_pixels;
    app->display.auxiliary_pitch = app->begin.auxiliary_pitch;
    app->display.locked = app->present.locked;
    bh_sdl_canvas_margins(&app->view.margin_x, &app->view.margin_y);
    app->view.left = app->clip.left = app->screen_clip.left = app->attribute_clip.left = -app->view.margin_x;
    app->view.right = app->clip.right = app->screen_clip.right = app->attribute_clip.right =
        app->width + app->view.margin_x;
    app->view.top = app->clip.top = app->screen_clip.top = app->attribute_clip.top = -app->view.margin_y;
    app->view.bottom = app->clip.bottom = app->screen_clip.bottom = app->attribute_clip.bottom =
        app->height + app->view.margin_y;
    saved = app->render.draw;
    app->render.draw = queue;
    ok = bh_render_execute(&app->render);
    app->render.draw = saved;
    app->fade.pixels = app->display.color_pixels;
    app->fade.pitch = app->display.color_pitch;
    app->present.locked = app->display.locked;
    if (!bh_present_end(&app->present))
        ok = 0;
    app->display.locked = app->present.locked;
    if (!ok)
    {
        return failure(app, 13);
    }
    return 1;
}

static int source_owners(BHOriginalEditor *app)
{
    if (!bh_player_input_owner_init(&app->inputs, NULL) ||
        !bh_input_collection_init(&app->collection, &app->snapshot, &app->inputs) ||
        !bh_input_devices_bind(&app->devices, &app->collection, NULL) ||
        !bh_input_devices_start(&app->devices) ||
        !bh_entities_init(&app->pool, 0x2580, NULL) ||
        !bh_sound_queue_init(&app->sound, NULL, NULL, NULL) ||
        !bh_draw_queue_init(&app->queue, 3500, NULL))
        return failure(app, 6);
    app->collection.mouse_sensitivity = bh_game_settings_mouse_sensitivity();
    app->collection.mouse_invert_y = bh_game_settings_mouse_invert_y();
    bh_text_queue_init(&app->text);
    app->sounds.queue = &app->sound;
    /* Parse block templates for their definitions; the host never steps scripts. */
    app->lifetime.timers.pool = &app->pool;
    app->vm.lifetime = &app->lifetime;
    app->parser.vm = &app->vm;
    app->parser.sounds = &app->sounds;
    app->parser.script_prefix = "bsp\\";
    app->parser.sound_prefix = "sound\\";
    if (!bh_script_blocks_init(&app->blocks, &app->parser, &app->resources, "bsp\\", BH_BSP_PREFIX_FIRST))
        return failure(app, 6);
    app->editor_world = (BHEditorWorld){
        .pool = &app->pool, .library = &app->blocks, .queue = &app->queue,
        .sound = &app->sound, .nodes = app->nodes, .capacity = EDITOR_WORLD_CAPACITY,
        .input = &app->editor_state, .numeric = &app->numeric, .browser = &app->browser, .mode = 1};
    app->editor.world = &app->editor_world;
    app->editor.step_limit = 65535;
    app->numeric.selected = -1;
    app->browser = (BHScriptBrowser){.library = &app->blocks, .queue = &app->queue,
        .sound = &app->sound, .height = app->height, .selected = -1};
    app->editor_input = (BHEditorInput){.owner = &app->inputs, .pool = &app->pool,
        .state = &app->editor_state, .name = ""};
    return 1;
}

static void cleanup(BHOriginalEditor *app)
{
    /* Quiesce editor callbacks and script templates before their resources. */
    if (app->pool.chunks)
    {
        bh_editor_world_dispose(&app->editor_world);
        while (app->pool.active)
            if (!bh_entity_release(&app->pool, app->pool.active))
                break;
        bh_entities_dispose(&app->pool);
    }
    bh_level_records_dispose(&app->level_records);
    bh_script_blocks_dispose(&app->blocks);
    bh_text_queue_init(&app->text);
    bh_atlas_context_dispose(&app->atlas);
    bh_render_resources_dispose(&app->resources);
    bh_horizon_color_dispose(&app->horizon_colors);
    bh_gdi_text_dispose(&app->gdi);
    bh_input_devices_dispose(&app->devices);
    bh_player_input_owner_dispose(&app->inputs);
    bh_config_dispose(&app->config);
    bh_sound_queue_dispose(&app->sound);
    bh_draw_queue_dispose(&app->queue);
    bh_fade_dispose(&app->fade);
    bh_render_material_dispose(&app->material);
    bh_render_mode_dispose(&app->render_mode);
    if (app->target)
        bh_renderer_surface_release(app->target);
    if (app->primary)
        bh_renderer_surface_release(app->primary);
    if (app->draw)
        bh_renderer_release(app->draw);
    bh_vfile_shutdown();
}

#ifdef _WIN32
/* The renderer owns legacy Windows-shaped types; avoid windows.h collisions. */
__declspec(dllimport) int __stdcall MoveFileExA(const char *, const char *, unsigned long);
enum { MOVEFILE_REPLACE_EXISTING = 1, MOVEFILE_WRITE_THROUGH = 8 };
#endif

static_assert(offsetof(BHEditorNode, placement) == 0 && offsetof(BHWorldEditPlacement, geometry) == 0 &&
              offsetof(BHWorldGeometry, navigation) == 0, "editor ring pointer conversions");

static_assert(sizeof(BHLevelPlacement) == 32 && offsetof(BHLevelPlacement, coordinates) == 16,
              "LEV placement format");
static_assert(sizeof(BHLevelPlacementOverride) == 20 && offsetof(BHLevelPlacementOverride, values) == 4,
              "LEV variable format");

static int original_editor_load(BHOriginalEditor *app, const char *input)
{
    BHLevelRecords *records = &app->level_records;
    BHVFile *file = bh_vfile_open(input ? input : "test.lev", "rb");
    uint32_t count, remaining;
    long length;
    int ok = 0, empty = 0;
    if (!file)
        return failure(app, 9);
    if (bh_vfile_seek(file, 0, SEEK_END) || (length = bh_vfile_tell(file)) < 4 ||
        bh_vfile_seek(file, 0, SEEK_SET) || bh_vfile_read(&count, 4, 1, file) != 1)
        goto done;
    remaining = length - 4;
    if (count > EDITOR_WORLD_CAPACITY || count > remaining / sizeof(BHLevelPlacement))
        goto done;
    remaining -= count * sizeof(BHLevelPlacement);
    empty = count == 0;
    if ((empty && remaining) || remaining % sizeof(BHLevelPlacementOverride) ||
        !bh_level_records_allocate(records, empty ? 1 : count, remaining / sizeof(BHLevelPlacementOverride)) ||
        (!empty && bh_vfile_read(records->placements, sizeof(*records->placements), count, file) != count) ||
        (records->override_count && bh_vfile_read(records->overrides, sizeof(*records->overrides),
            records->override_count, file) != records->override_count))
        goto done;
    if (empty)
    {
        /* Retain one real block as the recovered empty-editor sentinel. N
           reactivates it; it is omitted when saving an empty world. */
        unsigned long model = 0;
        while (model < app->blocks.count && !app->blocks.blocks[model].model.portal_count)
            ++model;
        if (model == app->blocks.count)
            goto done;
        memcpy(records->placements[0].model, app->blocks.blocks[model].definition.name, 16);
        count = 1;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        BHLevelPlacement *record = records->placements + i;
        char name[17];
        unsigned long model;
        memcpy(name, record->model, 16);
        name[16] = 0;
        for (model = 0; model < app->blocks.count; ++model)
            if (!_stricmp(name, app->blocks.blocks[model].definition.name))
                break;
        if (model == app->blocks.count)
            goto done;
        BHEditorNode *node = calloc(1, sizeof(*node));
        BHEntity *entity = bh_entity_acquire(&app->pool);
        if (!node || !entity)
        {
            free(node);
            if (entity)
                bh_entity_release(&app->pool, entity);
            goto done;
        }
        node->entity = entity;
        node->model_index = model;
        node->placement.geometry.model = &app->blocks.blocks[model].model;
        node->placement.geometry.flags = (uint32_t)record->coordinates[3];
        node->placement.geometry.query_flags = app->blocks.blocks[model].definition.flags;
        entity->kind = 1;
        entity->position = (BHVec3){record->coordinates[0], record->coordinates[1], record->coordinates[2]};
        node->placement.geometry.position = entity->position;
        node->placement.angles.x = (float)((node->placement.geometry.flags & 3) * 1.5707963267948966);
        entity->euler = node->placement.angles;
        for (int j = 0; j < 3; ++j)
        {
            node->placement.coordinates[j] = record->coordinates[j];
            bh_field_store_u32(&entity->placement.coordinates[j], record->coordinates[j]);
        }
        bh_field_store_u32(&entity->placement.orientation_flags, node->placement.geometry.flags);
        bh_field_store_u32(&entity->placement.model_index, model);
        bh_field_store_u32(&entity->placement.query_flags, node->placement.geometry.query_flags);
        bh_field_store_f32(&entity->placement.editor_radius, 250);
        memcpy(entity->placement.script_values, app->blocks.blocks[model].definition.values, 16);
        if (!bh_editor_world_attach(&app->editor_world, node))
        {
            bh_entity_release(&app->pool, entity);
            free(node);
            goto done;
        }
        node->heap_owned = 1;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        BHEditorNode *node = app->nodes[i];
        node->placement.geometry.previous = &app->nodes[(i + count - 1) % count]->placement.geometry;
        node->placement.geometry.navigation.next = &app->nodes[(i + 1) % count]->placement.geometry.navigation;
    }
    for (uint32_t i = 0; i < records->override_count; ++i)
    {
        BHLevelPlacementOverride *entry = records->overrides + i;
        if (entry->placement >= count)
            goto done;
        memcpy(app->nodes[entry->placement]->entity->placement.script_values, entry->values, 16);
    }
    for (uint32_t i = 0; i < count; ++i)
        if (!bh_world_geometry_build(&app->nodes[i]->placement.geometry, count))
            goto done;
    for (uint32_t i = 0; i < count; ++i)
        if (!bh_portals_match(&app->nodes[i]->placement.geometry.navigation, count))
            goto done;
    ok = bh_editor_control_bind(&app->editor, app->nodes[0]);
    app->browser.selected = app->browser.active = app->nodes[0]->model_index;
    if (ok && empty)
    {
        app->editor_world.selection = NULL;
        app->nodes[0]->entity->step = bh_editor_enter;
    }
done:
    bh_vfile_close(file);
    return ok ? 1 : failure(app, 9);
}

static int original_editor_save(BHOriginalEditor *app, const char *path)
{
    /* Walk the ring: clone inserts into ring order, independently of nodes[]. */
    uint32_t count = app->editor_world.selection ? app->editor_world.count : 0;
    BHEditorNode *node = count ? app->nodes[0] : NULL;
    size_t length = strlen(path);
    char *temporary = malloc(length + 5);
    FILE *file;
    int ok;
    if (!temporary)
        return 0;
    sprintf(temporary, "%s.tmp", path);
    file = fopen(temporary, "wb");
    if (!file)
    {
        free(temporary);
        return 0;
    }
    ok = fwrite(&count, sizeof(count), 1, file) == 1;
    for (uint32_t i = 0; ok && i < count; ++i)
    {
        BHLevelPlacement record = {0};
        memcpy(record.model, app->blocks.blocks[node->model_index].definition.name, 16);
        for (int j = 0; j < 3; ++j)
            record.coordinates[j] = node->placement.coordinates[j];
        record.coordinates[3] = node->placement.geometry.flags;
        ok = fwrite(&record, sizeof(record), 1, file) == 1;
        node = (BHEditorNode *)node->placement.geometry.navigation.next;
    }
    for (uint32_t i = 0; ok && i < count; ++i)
    {
        BHLevelPlacementOverride record = {.placement = i};
        memcpy(record.values, node->entity->placement.script_values, sizeof(record.values));
        ok = fwrite(&record, sizeof(record), 1, file) == 1;
        node = (BHEditorNode *)node->placement.geometry.navigation.next;
    }
    if (fclose(file))
        ok = 0;
    if (ok)
    {
#ifdef _WIN32
        ok = MoveFileExA(temporary, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
        ok = rename(temporary, path) == 0;
#endif
    }
    if (!ok)
        remove(temporary);
    free(temporary);
    return ok;
}

int bh_original_editor_run(const char *input, const char *output, int check)
{
    BHOriginalEditor *app = calloc(1, sizeof(*app));
    BHEditorClipboard *clipboard = calloc(50, sizeof(*clipboard));
    BHMathEnvironment math;
    BHSimulationClock clock = {0};
    int result = 2, saved = 0, save_down = 0;
    if (!app || !clipboard || !bh_math_environment_enter(&math))
    {
        free(app);
        free(clipboard);
        return 2;
    }
    bh_game_settings_load(bh_sdl_settings_file("editor-config.ini"));
    app->width = 640;
    app->height = 480;
    snprintf(app->config_path, sizeof(app->config_path), "%s", bh_sdl_settings_file("original-editor.cfg"));
    if (!platform(app, check) || !source_owners(app) || !bh_vfile_mount("GAME_DATA/Bhunter.bin") ||
        !bh_sound_startup(&app->sound, &app->sound_stats) ||
        !bh_texture_set_path(&app->render_mode.engine.textures, "textures", 0) ||
        !bh_texture_policy_set(&app->render_mode.engine.textures, 2, 0))
        goto done;
    app->editor_world.clipboard = clipboard;
    app->editor_world.clipboard_capacity = 50;
    app->editor_world.horizon_image = (unsigned long)bh_texture_image_load(&app->render_mode.engine.textures, "bluesky.bmp");
    app->editor_world.line_image = app->browser.grid_image =
        (unsigned long)bh_texture_image_load(&app->render_mode.engine.textures, "green.bmp");
    app->editor_world.selection_image = app->browser.selection_image =
        (unsigned long)bh_texture_image_load(&app->render_mode.engine.textures, "red.bmp");
    if (!app->editor_world.horizon_image || !app->editor_world.line_image || !app->editor_world.selection_image ||
        !bh_texture_policy_set(&app->render_mode.engine.textures, 1, 0xff00ff) ||
        !bh_script_blocks_load(&app->blocks, "bsp\\blocks.txt") || !original_editor_preview_bounds(app) ||
        !original_editor_load(app, input) ||
        !bh_editor_input_setup(&app->editor_input))
        goto done;
    app->editor.select_sound = app->browser.select_sound = bh_sound_load(&app->sounds, "sound\\blip.wav", 10, .5f, 0, 2);
    if (app->editor.select_sound == BH_SOUND_INVALID ||
        !bh_sound_listener(&app->sound, 0, 1, &app->zero, &app->zero, &app->zero))
        goto done;
    bh_render_material_initialize(&app->material, &app->render_mode.engine.textures, app->render_mode.engine.renderer);
    if (app->material.failures || !app->material.initialized)
        goto done;
    bh_light_configure(&app->light, 1, -1, -2, -1, .4f, .6f, 0xffffff, 0xffffff);
    printf("Original editor: loaded %lu placements. Ctrl+S saves to %s.\n",
           app->editor_world.selection ? app->editor_world.count : 0, output);
    while (!app->error && bh_sdl_poll())
    {
        unsigned long ticks = bh_simulation_advance(&clock, bh_sdl_seconds());
        int focused = bh_sdl_active();
        bh_sdl_set_relative_mouse(focused && !app->snapshot.current[0x11]);
        if (!focused && !check)
        {
            clock.ready = 0;
            bh_sdl_delay(20);
            continue;
        }
        if (check)
            ticks = 1;
        if (!ticks)
        {
            bh_sdl_pace();
            continue;
        }
        for (unsigned long tick = 0; tick < ticks; ++tick)
        {
            unsigned long changed;
            if (!bh_input_collect(&app->collection, &changed))
            {
                fprintf(stderr, "Editor input collection failed: %d\n", app->collection.error);
                failure(app, 12);
                break;
            }
            if (app->snapshot.current[0x1b])
                goto finished;
            int save = app->snapshot.current[0x11] && app->snapshot.current['S'];
            if (save && !save_down)
            {
                saved = original_editor_save(app, output) ? 1 : -1;
                printf("%s: %s\n", saved > 0 ? "Saved" : "Save failed", output);
            }
            save_down = save;
            bh_editor_input_tick(app->editor_input.dispatcher);
            /* Ctrl+S is a host command; S alone retains recovered pan controls. */
            if (!save)
            {
                BHEditorNode *selected = app->editor_world.selection;
                BHEntity *entity = selected ? selected->entity : app->nodes[0]->entity;
                if (entity->step)
                    entity->step(entity);
                if (!selected && entity->step == bh_editor_tick)
                    bh_editor_control_bind(&app->editor, app->nodes[0]);
            }
            if (!bh_sound_tick(&app->sound, 1.f / 30.f, 0, NULL) && app->sound.error != BH_SOUND_BACKEND)
                failure(app, 6);
        }
        if (app->error || app->editor.error || app->editor_world.error || !bh_draw_queue_begin(&app->queue))
        {
            fprintf(stderr, "Editor tick failed: control=%d world=%d draw=%d\n", app->editor.error, app->editor_world.error, app->queue.error);
            failure(app, 12);
            break;
        }
        if (!app->editor_world.selection)
            bh_editor_message_queue(&app->queue);
        else
            for (unsigned long i = 0; i < app->editor_world.count; ++i)
                if (!bh_editor_world_draw(&app->editor_world, app->nodes[i]))
                {
                    fprintf(stderr, "Editor draw failed: node=%lu world=%d draw=%d\n", i, app->editor_world.error, app->queue.error);
                    failure(app, 12);
                    break;
                }
        original_editor_layout_catalog(app);
        original_editor_layout_text(app);
        bh_gdi_text_queue(&app->queue, 4, (short)(app->height - 28), saved < 0 ? "Save failed - check output path" :
                          saved ? "Saved | Ctrl+S: save | Esc: quit" : "Ctrl+S: save | Esc: quit | Hold M: catalog", 0xffffff);
        if (app->error || !render_frame(app, &app->queue) || bh_renderer_surface_present(app->primary) != DD_OK)
        {
            failure(app, 13);
            break;
        }
        if (check)
            break;
        bh_sdl_pace();
    }
finished:
    result = app->error;
done:
    if (result)
    {
        if (app->error)
            result = app->error;
        fprintf(stderr, "Original editor failed (error %d, stage %s).\n", app->error, app->failure_function ? app->failure_function : "loading assets");
        bh_sdl_report_error("Could not load or render the original editor. Check the game archive and input LEV.");
    }
    cleanup(app);
    bh_sdl_close();
    bh_math_environment_leave(&math);
    free(clipboard);
    free(app);
    return result;
}
