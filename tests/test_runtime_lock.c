#include "unity.h"

#include "runtime_lock.h"

#include <glib/gstdio.h>
#include <unistd.h>

static char lock_name[96];

static void test_runtime_lock_is_exclusive_and_reusable(void) {
  GError *error = NULL;
  SeekeyRuntimeLock *first = seekey_runtime_lock_acquire(lock_name, &error);
  TEST_ASSERT_NOT_NULL_MESSAGE(
      first, error != NULL ? error->message : "lock acquisition failed");
  TEST_ASSERT_NULL(error);

  char *path = g_strdup(seekey_runtime_lock_path(first));
  SeekeyRuntimeLock *second = seekey_runtime_lock_acquire(lock_name, &error);
  TEST_ASSERT_NULL(second);
  TEST_ASSERT_NOT_NULL(error);
  TEST_ASSERT_EQUAL_INT(G_IO_ERROR_BUSY, error->code);
  g_clear_error(&error);

  seekey_runtime_lock_free(first);
  second = seekey_runtime_lock_acquire(lock_name, &error);
  TEST_ASSERT_NOT_NULL(second);
  TEST_ASSERT_NULL(error);
  seekey_runtime_lock_free(second);

  g_unlink(path);
  g_free(path);
}

static void test_runtime_lock_query_tracks_owner(void) {
  GError *error = NULL;
  gboolean locked = TRUE;
  TEST_ASSERT_TRUE(seekey_runtime_lock_query(lock_name, &locked, &error));
  TEST_ASSERT_FALSE(locked);
  TEST_ASSERT_NULL(error);

  SeekeyRuntimeLock *owner = seekey_runtime_lock_acquire(lock_name, &error);
  TEST_ASSERT_NOT_NULL(owner);
  pid_t holder = 0;
  TEST_ASSERT_TRUE(seekey_runtime_lock_holder(lock_name, &holder, &error));
  TEST_ASSERT_EQUAL_INT(getpid(), holder);
  TEST_ASSERT_TRUE(seekey_runtime_lock_query(lock_name, &locked, &error));
  TEST_ASSERT_TRUE(locked);
  TEST_ASSERT_NULL(error);

  seekey_runtime_lock_free(owner);
  TEST_ASSERT_TRUE(seekey_runtime_lock_query(lock_name, &locked, &error));
  TEST_ASSERT_FALSE(locked);
  TEST_ASSERT_NULL(error);
  TEST_ASSERT_FALSE(seekey_runtime_lock_holder(lock_name, &holder, &error));
  TEST_ASSERT_NOT_NULL(error);
  g_clear_error(&error);
}

static void test_unusable_lock_does_not_fall_back_to_another_domain(void) {
  g_autofree char *path = g_build_filename(g_getenv("XDG_RUNTIME_DIR"), lock_name, NULL);
  g_unlink(path);
  TEST_ASSERT_EQUAL_INT(0, symlink("absent", path));
  GError *error = NULL;
  TEST_ASSERT_NULL(seekey_runtime_lock_acquire(lock_name, &error));
  TEST_ASSERT_NOT_NULL(error);
  g_clear_error(&error);
  TEST_ASSERT_TRUE(g_file_test(path, G_FILE_TEST_IS_SYMLINK));
  g_unlink(path);
}

int run_runtime_lock_tests(void) {
  g_autofree char *original = g_strdup(g_getenv("XDG_RUNTIME_DIR"));
  g_autofree char *runtime = g_dir_make_tmp("seekey-lock-test-XXXXXX", NULL);
  g_assert_nonnull(runtime);
  g_setenv("XDG_RUNTIME_DIR", runtime, TRUE);
  g_snprintf(lock_name, sizeof(lock_name),
             "seekey-test-%u-%" G_GINT64_FORMAT ".lock", (guint)getpid(),
             g_get_monotonic_time());
  UNITY_BEGIN();
  RUN_TEST(test_runtime_lock_is_exclusive_and_reusable);
  RUN_TEST(test_runtime_lock_query_tracks_owner);
  RUN_TEST(test_unusable_lock_does_not_fall_back_to_another_domain);
  if (original) g_setenv("XDG_RUNTIME_DIR", original, TRUE);
  else g_unsetenv("XDG_RUNTIME_DIR");
  g_rmdir(runtime);
  return UNITY_END();
}
