#ifndef BH_ORIGINAL_EDITOR_H
#define BH_ORIGINAL_EDITOR_H
#ifdef __cplusplus
extern "C" {
#endif
/* Standalone host for the recovered editor; linked only by build_editor.py. */
int bh_original_editor_run(const char *input, const char *output, int check);
/* Select the editor's 15 px scene or 20 px catalog atlas before drawing. */
void bh_original_editor_text_catalog(int enabled);
#ifdef __cplusplus
}
#endif
#endif
