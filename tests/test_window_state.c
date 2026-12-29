#include "unity.h"
#include "test_helpers.h"
#include "window_state.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>

static void restore_state_home(const char *saved)
{
    if (saved != NULL)
        g_setenv("XDG_STATE_HOME", saved, TRUE);
    else
        g_unsetenv("XDG_STATE_HOME");
}

static void test_state_path_default(void)
{
    g_autofree char *saved = g_strdup(g_getenv("XDG_STATE_HOME"));
    g_unsetenv("XDG_STATE_HOME");
    g_autofree char *fallback = seekey_window_state_path();
    g_setenv("XDG_STATE_HOME", "relative/state", TRUE);
    g_autofree char *relative = seekey_window_state_path();
    restore_state_home(saved);
    TEST_ASSERT_NOT_NULL(fallback);
    TEST_ASSERT_TRUE(g_str_has_suffix(fallback, "seekey/window.ini"));
    TEST_ASSERT_EQUAL_STRING(fallback, relative);
}

static void test_state_path_env_override(void)
{
    g_autofree char *saved = g_strdup(g_getenv("XDG_STATE_HOME"));
    g_setenv("XDG_STATE_HOME", "/tmp/custom/state", TRUE);
    g_autofree char *p = seekey_window_state_path();
    restore_state_home(saved);
    TEST_ASSERT_EQUAL_STRING("/tmp/custom/state/seekey/window.ini", p);
}

static void test_state_load_missing_returns_zeroed(void)
{
    /* Make sure no leftover state file from a previous run. */
    seekey_window_state_clear();
    SeekeyWindowState s;
    memset(&s, 0xFF, sizeof(s));   /* poison */
    GError *err = NULL;
    TEST_ASSERT_TRUE(seekey_window_state_load(&s, &err));
    TEST_ASSERT_NULL(err);
    TEST_ASSERT_EQUAL_STRING("", s.monitor);
    TEST_ASSERT_FALSE(s.desktop_preference_set);
}

static void test_state_save_load_roundtrip(void)
{
    seekey_window_state_clear();
    SeekeyWindowState in;
    memset(&in, 0, sizeof(in));
    g_strlcpy(in.monitor, "HDMI-A-1", sizeof(in.monitor));
    in.desktop_preference_set = TRUE;
    in.desktop_show_menu = TRUE;
    GError *err = NULL;
    TEST_ASSERT_TRUE(seekey_window_state_save(&in, &err));
    TEST_ASSERT_NULL(err);

    SeekeyWindowState out;
    memset(&out, 0xFF, sizeof(out));
    TEST_ASSERT_TRUE(seekey_window_state_load(&out, &err));
    TEST_ASSERT_NULL(err);
    TEST_ASSERT_EQUAL_STRING("HDMI-A-1", out.monitor);
    TEST_ASSERT_TRUE(out.desktop_preference_set);
    TEST_ASSERT_TRUE(out.desktop_show_menu);
}

static void test_clear_monitor_preserves_desktop_preference(void)
{
    SeekeyWindowState in = {0};
    g_strlcpy(in.monitor, "DP-2", sizeof(in.monitor));
    in.desktop_preference_set = TRUE;
    in.desktop_show_menu = FALSE;
    GError *err = NULL;
    TEST_ASSERT_TRUE(seekey_window_state_save(&in, &err));
    TEST_ASSERT_NULL(err);

    seekey_window_state_clear_monitor();

    SeekeyWindowState out;
    TEST_ASSERT_TRUE(seekey_window_state_load(&out, &err));
    TEST_ASSERT_NULL(err);
    TEST_ASSERT_EQUAL_STRING("", out.monitor);
    TEST_ASSERT_TRUE(out.desktop_preference_set);
    TEST_ASSERT_FALSE(out.desktop_show_menu);
}

static void test_state_load_malformed_returns_zeroed(void)
{
    seekey_window_state_clear();
    char *path = seekey_window_state_path();
    g_autofree char *dir = g_path_get_dirname(path);
    TEST_ASSERT_EQUAL_INT(0, g_mkdir_with_parents(dir, 0700));
    TEST_ASSERT_TRUE(g_file_set_contents(path, "this is not [ini\n\n[[", -1, NULL));
    g_free(path);

    SeekeyWindowState s;
    memset(&s, 0xFF, sizeof(s));
    GError *err = NULL;
    TEST_ASSERT_TRUE(seekey_window_state_load(&s, &err));
    TEST_ASSERT_NULL(err);
    TEST_ASSERT_EQUAL_STRING("", s.monitor);
}

static void test_state_rejects_nonregular_save_target(void)
{
    seekey_window_state_clear();
    char *path = seekey_window_state_path();
    TEST_ASSERT_EQUAL_INT(0, g_mkdir_with_parents(path, 0700));

    SeekeyWindowState loaded;
    memset(&loaded, 0xFF, sizeof(loaded));
    GError *err = NULL;
    TEST_ASSERT_TRUE(seekey_window_state_load(&loaded, &err));
    TEST_ASSERT_NULL(err);
    TEST_ASSERT_EQUAL_STRING("", loaded.monitor);

    SeekeyWindowState state = {0};
    TEST_ASSERT_FALSE(seekey_window_state_save(&state, &err));
    TEST_ASSERT_NOT_NULL(err);
    TEST_ASSERT_EQUAL_INT(G_IO_ERROR_INVALID_DATA, err->code);
    g_clear_error(&err);

    TEST_ASSERT_EQUAL_INT(0, g_rmdir(path));
    g_free(path);
}

static void test_state_clear_removes_file(void)
{
    SeekeyWindowState s;
    memset(&s, 0, sizeof(s));
    g_strlcpy(s.monitor, "DP-1", sizeof(s.monitor));
    GError *err = NULL;
    TEST_ASSERT_TRUE(seekey_window_state_save(&s, &err));
    TEST_ASSERT_NULL(err);

    char *path = seekey_window_state_path();
    TEST_ASSERT_TRUE(g_file_test(path, G_FILE_TEST_EXISTS));

    seekey_window_state_clear();
    TEST_ASSERT_FALSE(g_file_test(path, G_FILE_TEST_EXISTS));
    g_free(path);
}

static void test_state_clear_noop_when_missing(void)
{
    seekey_window_state_clear();
    seekey_window_state_clear();
    g_autofree char *path = seekey_window_state_path();
    TEST_ASSERT_FALSE(g_file_test(path, G_FILE_TEST_EXISTS));
}

int run_window_state_tests(void)
{
    GError *error = NULL;
    char *state_home = g_dir_make_tmp("seekey-state-test-XXXXXX", &error);
    if (state_home == NULL) {
        g_error("failed to create temporary state directory: %s",
                error != NULL ? error->message : "unknown error");
    }
    g_clear_error(&error);
    g_autofree char *saved = g_strdup(g_getenv("XDG_STATE_HOME"));
    g_setenv("XDG_STATE_HOME", state_home, TRUE);

    UnityBegin("test_window_state.c");
    RUN_TEST(test_state_path_default);
    RUN_TEST(test_state_path_env_override);
    RUN_TEST(test_state_load_missing_returns_zeroed);
    RUN_TEST(test_state_save_load_roundtrip);
    RUN_TEST(test_clear_monitor_preserves_desktop_preference);
    RUN_TEST(test_state_load_malformed_returns_zeroed);
    RUN_TEST(test_state_rejects_nonregular_save_target);
    RUN_TEST(test_state_clear_removes_file);
    RUN_TEST(test_state_clear_noop_when_missing);
    int failures = UnityEnd();

    seekey_window_state_clear();
    char *seekey_dir = g_build_filename(state_home, "seekey", NULL);
    g_rmdir(seekey_dir);
    g_rmdir(state_home);
    g_free(seekey_dir);
    g_free(state_home);
    restore_state_home(saved);
    return failures;
}
