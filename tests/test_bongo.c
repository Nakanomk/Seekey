#include "unity.h"

#include "bongo.h"

static guint key_index(guint code)
{
    guint index = seekey_bongo_key_index[code];
    TEST_ASSERT_NOT_EQUAL(0, index);
    return index;
}

static guint active_code(const SeekeyBongoState *state, guint paw)
{
    guint index = state->active_keys[paw];
    return index != 0 ? seekey_bongo_key_layout[index - 1].code : KEY_RESERVED;
}

static void test_typing_split_and_standard_keys(void)
{
    static const guint left[] = {KEY_A, KEY_G, KEY_5, KEY_F5, KEY_LEFTSHIFT, KEY_102ND};
    static const guint right[] = {KEY_H, KEY_6, KEY_F6, KEY_ENTER, KEY_RIGHTSHIFT,
                                  KEY_UP, KEY_SPACE, KEY_KP0, KEY_SYSRQ, KEY_PAUSE};
    for (guint i = 0; i < G_N_ELEMENTS(left); i++) {
        SeekeyBongoState state = {0};
        TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, left[i], TRUE));
        TEST_ASSERT_EQUAL_UINT(left[i], active_code(&state, 0));
        TEST_ASSERT_EQUAL_UINT(0, state.active_keys[1]);
    }
    for (guint i = 0; i < G_N_ELEMENTS(right); i++) {
        SeekeyBongoState state = {0};
        TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, right[i], TRUE));
        TEST_ASSERT_EQUAL_UINT(right[i], active_code(&state, 1));
        TEST_ASSERT_EQUAL_UINT(0, state.active_keys[0]);
    }
}

static void test_latest_held_key_and_release_fallback(void)
{
    SeekeyBongoState state = {0};
    TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, KEY_A, TRUE));
    TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, KEY_F, TRUE));
    TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, KEY_G, TRUE));
    TEST_ASSERT_EQUAL_UINT(KEY_G, active_code(&state, 0));
    TEST_ASSERT_NOT_EQUAL(0, state.pressed_order[key_index(KEY_A) - 1]);
    TEST_ASSERT_NOT_EQUAL(0, state.pressed_order[key_index(KEY_F) - 1]);
    TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, KEY_F, FALSE));
    TEST_ASSERT_EQUAL_UINT(KEY_G, active_code(&state, 0));
    TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, KEY_G, FALSE));
    TEST_ASSERT_EQUAL_UINT(KEY_A, active_code(&state, 0));
    TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, KEY_A, FALSE));
    TEST_ASSERT_EQUAL_UINT(0, state.active_keys[0]);
}

static void test_cross_side_release_is_independent(void)
{
    SeekeyBongoState state = {0};
    seekey_bongo_set_key(&state, KEY_A, TRUE);
    seekey_bongo_set_key(&state, KEY_J, TRUE);
    seekey_bongo_set_key(&state, KEY_UP, TRUE);
    TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, KEY_A, FALSE));
    TEST_ASSERT_EQUAL_UINT(0, state.active_keys[0]);
    TEST_ASSERT_EQUAL_UINT(KEY_UP, active_code(&state, 1));
    TEST_ASSERT_TRUE(seekey_bongo_set_key(&state, KEY_UP, FALSE));
    TEST_ASSERT_EQUAL_UINT(KEY_J, active_code(&state, 1));
}

static void test_duplicates_unknown_keys_and_reset(void)
{
    SeekeyBongoState state = {0};
    TEST_ASSERT_FALSE(seekey_bongo_reset(&state));
    TEST_ASSERT_FALSE(seekey_bongo_set_key(&state, KEY_A, FALSE));
    seekey_bongo_set_key(&state, KEY_A, TRUE);
    seekey_bongo_set_key(&state, KEY_F, TRUE);
    guint64 serial = state.serial;
    TEST_ASSERT_FALSE(seekey_bongo_set_key(&state, KEY_A, TRUE));
    TEST_ASSERT_EQUAL_UINT64(serial, state.serial);
    TEST_ASSERT_EQUAL_UINT(KEY_F, active_code(&state, 0));
    const guint unknown[] = {KEY_RESERVED, KEY_MAX + 1, BTN_LEFT, KEY_VOLUMEUP};
    for (guint i = 0; i < G_N_ELEMENTS(unknown); i++) {
        TEST_ASSERT_FALSE(seekey_bongo_set_key(&state, unknown[i], TRUE));
        TEST_ASSERT_FALSE(seekey_bongo_set_key(&state, unknown[i], FALSE));
    }
    TEST_ASSERT_EQUAL_UINT64(serial, state.serial);
    TEST_ASSERT_TRUE(seekey_bongo_reset(&state));
    TEST_ASSERT_EQUAL_UINT64(0, state.serial);
    TEST_ASSERT_EQUAL_UINT(0, state.active_keys[0]);
    TEST_ASSERT_EQUAL_UINT(0, state.active_keys[1]);
    for (guint i = 0; i < SEEKEY_BONGO_KEY_COUNT; i++)
        TEST_ASSERT_EQUAL_UINT64(0, state.pressed_order[i]);
    TEST_ASSERT_FALSE(seekey_bongo_reset(&state));
    TEST_ASSERT_FALSE(seekey_bongo_set_key(&state, KEY_A, FALSE));
}

static void test_sequence_wrap_retains_fallback_order(void)
{
    SeekeyBongoState state = {0};
    seekey_bongo_set_key(&state, KEY_A, TRUE);
    state.serial = G_MAXUINT64 - 1;
    seekey_bongo_set_key(&state, KEY_F, TRUE);
    seekey_bongo_set_key(&state, KEY_G, TRUE);
    TEST_ASSERT_EQUAL_UINT(KEY_G, active_code(&state, 0));
    seekey_bongo_set_key(&state, KEY_G, FALSE);
    TEST_ASSERT_EQUAL_UINT(KEY_F, active_code(&state, 0));
    seekey_bongo_set_key(&state, KEY_F, FALSE);
    TEST_ASSERT_EQUAL_UINT(KEY_A, active_code(&state, 0));
}

static cairo_surface_t *solid_surface(int width, int height, double red,
                                       double green, double blue)
{
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                          width, height);
    cairo_t *cr = cairo_create(surface);
    cairo_set_source_rgb(cr, red, green, blue);
    cairo_paint(cr);
    cairo_destroy(cr);
    return surface;
}

static guint32 cap_pixel(cairo_surface_t *surface, guint code)
{
    const SeekeyBongoKeyLayout *key = &seekey_bongo_key_layout[key_index(code) - 1];
    cairo_surface_flush(surface);
    guint8 *data = cairo_image_surface_get_data(surface);
    int stride = cairo_image_surface_get_stride(surface);
    return ((guint32 *)(data + (key->y + key->height / 2) * stride))
        [key->x + key->width / 2];
}

static void test_renderer_highlights_every_held_cap(void)
{
    /* Opaque color fixtures isolate the production atlas clipping from art and
     * paw occlusion; rectangles and lookup come from the actual layout. */
    SeekeyBongoArt art = {0};
    art.width = SEEKEY_BONGO_CANVAS_WIDTH;
    art.height = SEEKEY_BONGO_CANVAS_HEIGHT;
    art.base = solid_surface(art.width, art.height, 1, 1, 1);
    art.highlights = solid_surface(art.width, art.height, 1, 0, 0);
    for (guint i = 0; i < 2; i++) {
        art.up[i] = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        art.down[i] = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    }
    cairo_surface_t *result = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                         art.width, art.height);
    cairo_t *cr = cairo_create(result);
    SeekeyBongoState state = {0};
    seekey_bongo_set_key(&state, KEY_A, TRUE);
    seekey_bongo_set_key(&state, KEY_F, TRUE);
    seekey_bongo_set_key(&state, KEY_J, TRUE);
    seekey_bongo_draw(&art, cr, art.width, art.height, &state);
    TEST_ASSERT_EQUAL_HEX32(0xffff0000, cap_pixel(result, KEY_A));
    TEST_ASSERT_EQUAL_HEX32(0xffff0000, cap_pixel(result, KEY_F));
    TEST_ASSERT_EQUAL_HEX32(0xffff0000, cap_pixel(result, KEY_J));
    TEST_ASSERT_EQUAL_HEX32(0xffffffff, cap_pixel(result, KEY_SPACE));
    seekey_bongo_set_key(&state, KEY_F, FALSE);
    seekey_bongo_draw(&art, cr, art.width, art.height, &state);
    TEST_ASSERT_EQUAL_HEX32(0xffff0000, cap_pixel(result, KEY_A));
    TEST_ASSERT_EQUAL_HEX32(0xffffffff, cap_pixel(result, KEY_F));
    TEST_ASSERT_EQUAL_HEX32(0xffff0000, cap_pixel(result, KEY_J));
    seekey_bongo_reset(&state);
    seekey_bongo_draw(&art, cr, art.width, art.height, &state);
    TEST_ASSERT_EQUAL_HEX32(0xffffffff, cap_pixel(result, KEY_A));
    TEST_ASSERT_EQUAL_HEX32(0xffffffff, cap_pixel(result, KEY_J));
    cairo_destroy(cr);
    cairo_surface_destroy(result);
    seekey_bongo_art_clear(&art);
}

int run_bongo_tests(void)
{
    UnityBegin("test_bongo.c");
    RUN_TEST(test_typing_split_and_standard_keys);
    RUN_TEST(test_latest_held_key_and_release_fallback);
    RUN_TEST(test_cross_side_release_is_independent);
    RUN_TEST(test_duplicates_unknown_keys_and_reset);
    RUN_TEST(test_sequence_wrap_retains_fallback_order);
    RUN_TEST(test_renderer_highlights_every_held_cap);
    return UnityEnd();
}
