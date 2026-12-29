#include "unity.h"
#include "test_helpers.h"

/* Run the real GTK menu without probing the desktop, starting a preview child
 * or invoking fuzzel. No action other than saving our temporary file is allowed. */
#include "../src/gui.c"

static gboolean save_and_quit(gpointer data)
{
    MenuState *state = data;
    gtk_editable_set_text(GTK_EDITABLE(state->search), "Save configuration");
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(state->list));
    MenuAction *selected = row ? g_object_get_data(G_OBJECT(row), "seekey-menu-action") : NULL;
    if (selected && selected->type == MENU_ACTION_SAVE)
        g_signal_emit_by_name(state->list, "row-activated", row);
    /* Like a successful Start, quit with a selected row in the rebuilt menu. */
    g_application_quit(G_APPLICATION(state->app));
    return G_SOURCE_REMOVE;
}

static void test_save_filtered_action_and_close_with_selection(void)
{
    SeekeyConfig config;
    seekey_config_set_defaults(&config);
    g_autofree char *file = test_write_file("settings.ini", "[general]\nduration-ms=500\n");
    g_strlcpy(config.config_path, file, sizeof(config.config_path));
    config.duration_ms = 1730;
    MenuState state = {.config = &config, .overlay_running = TRUE, .dirty = TRUE};
    g_autoptr(GSource) drive = g_idle_source_new();
    g_source_set_callback(drive, save_and_quit, &state, NULL);
    g_source_attach(drive, NULL);
    gboolean ok = run_gtk_menu(&state, NULL);
    g_source_destroy(drive);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_FALSE(state.dirty);
    g_autoptr(GKeyFile) saved = g_key_file_new();
    TEST_ASSERT_TRUE(g_key_file_load_from_file(saved, file, G_KEY_FILE_NONE, NULL));
    TEST_ASSERT_EQUAL_UINT(1730, g_key_file_get_uint64(saved, "general", "duration-ms", NULL));
}

int run_gui_tests(void)
{
    UnityBegin("test_gui.c");
    RUN_TEST(test_save_filtered_action_and_close_with_selection);
    return UnityEnd();
}
