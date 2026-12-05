#include "Game/Editor/bh_original_editor.h"
#include "Platform/bh_platform.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    const char *assets = NULL, *settings = NULL, *input = NULL, *output = "edited.lev";
    int check = 0;
    for (int i = 1; i < argc; ++i)
    {
        if (!strcmp(argv[i], "--help"))
        {
            puts("Original BHunter editor\n"
                 "  --asset-dir DIR     Directory containing GAME_DATA/Bhunter.bin\n"
                 "  --settings-dir DIR  Separate editor settings directory\n"
                 "  --input FILE        Loose LEV file (default: retail test.lev)\n"
                 "  --output FILE       Ctrl+S save destination (default: edited.lev)\n"
                 "  --check             Load and render one frame, then exit\n"
                 "Mouse: orbit; left drag: move; right drag: zoom; hold S: pan\n"
                 "N: clone; Delete: delete; PgUp/PgDn: select; arrows: rotate/height\n"
                 "Hold M: block catalog; Ctrl+C/V: copy/paste group; F2: next variable\n"
                 "Digits/minus: edit variable; Ctrl+S: save LEV; Escape: quit\n"
                 "Use --input and --output to reopen and save your work.\n"
                 "Relative LEV paths use the asset directory (executable directory by default).");
            return 0;
        }
        if (!strcmp(argv[i], "--check"))
            check = 1;
        else if (i + 1 < argc && !strcmp(argv[i], "--asset-dir"))
            assets = argv[++i];
        else if (i + 1 < argc && !strcmp(argv[i], "--settings-dir"))
            settings = argv[++i];
        else if (i + 1 < argc && !strcmp(argv[i], "--input"))
            input = argv[++i];
        else if (i + 1 < argc && !strcmp(argv[i], "--output"))
            output = argv[++i];
        else
        {
            fprintf(stderr, "Invalid editor argument. Use --help.\n");
            return 2;
        }
    }
    if (!bh_sdl_paths(assets, settings))
        return 2;
    int result = bh_original_editor_run(input, output, check);
    if (result && !check)
        bh_sdl_error_dialog();
    return result;
}
