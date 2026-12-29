#include "unity.h"
#include "test_helpers.h"
#include <gtk/gtk.h>

extern int run_config_tests(void);
extern int run_tui_tests(void);
extern int run_keynames_tests(void);
extern int run_style_tests(void);
extern int run_gui_tests(void);
extern int run_window_state_tests(void);
extern int run_runtime_lock_tests(void);
extern int run_preview_session_tests(void);
extern int run_bongo_tests(void);
extern int run_input_tests(void);
extern int run_input_seat_tests(void);
extern int run_session_guard_tests(void);

void setUp(void)
{
}

void tearDown(void)
{
    test_cleanup();
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    int failures = 0;
    failures += run_config_tests();
    failures += run_tui_tests();
    failures += run_keynames_tests();
    if (!gtk_init_check() || !gdk_display_get_default()) {
        g_printerr("GTK tests require a display; run make check-unit.\n");
        return 1;
    }
    failures += run_style_tests();
    failures += run_gui_tests();
    failures += run_window_state_tests();
    failures += run_runtime_lock_tests();
    failures += run_preview_session_tests();
    failures += run_bongo_tests();
    failures += run_input_tests();
    failures += run_input_seat_tests();
    failures += run_session_guard_tests();
    return failures != 0;
}
