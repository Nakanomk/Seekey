#include "unity.h"
#include "test_helpers.h"
#include "config.h"
#include "seekey.h"

#include <glib.h>
#include <linux/input-event-codes.h>

static void test_key_name_known_codes(void)
{
    TEST_ASSERT_EQUAL_STRING("Esc", seekey_key_name(KEY_ESC));
    TEST_ASSERT_EQUAL_STRING("A", seekey_key_name(KEY_A));
    TEST_ASSERT_EQUAL_STRING("Z", seekey_key_name(KEY_Z));
    TEST_ASSERT_EQUAL_STRING("1", seekey_key_name(KEY_1));
    TEST_ASSERT_EQUAL_STRING("0", seekey_key_name(KEY_0));
    TEST_ASSERT_EQUAL_STRING("Enter", seekey_key_name(KEY_ENTER));
    TEST_ASSERT_EQUAL_STRING("Space", seekey_key_name(KEY_SPACE));
    TEST_ASSERT_EQUAL_STRING("Backspace", seekey_key_name(KEY_BACKSPACE));
}

static void test_key_name_unknown_format(void)
{
    const char *name = seekey_key_name(500);
    TEST_ASSERT_NOT_NULL(name);
    TEST_ASSERT_EQUAL_INT(0, strncmp(name, "Key ", 4));
}

static void test_key_text_shifted_pairs(void)
{
    TEST_ASSERT_EQUAL_STRING("a", seekey_key_text(KEY_A, FALSE, FALSE));
    TEST_ASSERT_EQUAL_STRING("A", seekey_key_text(KEY_A, TRUE, FALSE));
    TEST_ASSERT_EQUAL_STRING("1", seekey_key_text(KEY_1, FALSE, FALSE));
    TEST_ASSERT_EQUAL_STRING("!", seekey_key_text(KEY_1, TRUE, FALSE));
    TEST_ASSERT_EQUAL_STRING(";", seekey_key_text(KEY_SEMICOLON, FALSE, FALSE));
    TEST_ASSERT_EQUAL_STRING(":", seekey_key_text(KEY_SEMICOLON, TRUE, FALSE));
    TEST_ASSERT_EQUAL_STRING(",", seekey_key_text(KEY_COMMA, FALSE, FALSE));
    TEST_ASSERT_EQUAL_STRING("<", seekey_key_text(KEY_COMMA, TRUE, FALSE));
}

static void test_key_text_caps_lock_affects_letters_only(void)
{
    TEST_ASSERT_EQUAL_STRING("A", seekey_key_text(KEY_A, FALSE, TRUE));
    TEST_ASSERT_EQUAL_STRING("a", seekey_key_text(KEY_A, TRUE, TRUE));
    TEST_ASSERT_EQUAL_STRING("1", seekey_key_text(KEY_1, FALSE, TRUE));
    TEST_ASSERT_EQUAL_STRING("!", seekey_key_text(KEY_1, TRUE, TRUE));
}

static void test_key_text_space_unaffected_by_shift(void)
{
    TEST_ASSERT_EQUAL_STRING(" ", seekey_key_text(KEY_SPACE, FALSE, FALSE));
    TEST_ASSERT_EQUAL_STRING(" ", seekey_key_text(KEY_SPACE, TRUE, TRUE));
}

static void test_key_text_unknown_returns_null(void)
{
    TEST_ASSERT_NULL(seekey_key_text(KEY_F1, FALSE, FALSE));
    TEST_ASSERT_NULL(seekey_key_text(KEY_LEFTCTRL, FALSE, FALSE));
    TEST_ASSERT_NULL(seekey_key_text(500, FALSE, FALSE));
}

static void test_typing_display_modes(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    TEST_ASSERT_EQUAL_STRING("a", seekey_typing_display_text(&c, "a"));

    g_strlcpy(c.typing_display, "masked", sizeof(c.typing_display));
    TEST_ASSERT_EQUAL_STRING("<Some Characters>",
                             seekey_typing_display_text(&c, "secret"));
    TEST_ASSERT_EQUAL_STRING("<Some Characters>",
                             seekey_typing_display_text(&c, "x"));

    g_strlcpy(c.typing_display, "off", sizeof(c.typing_display));
    TEST_ASSERT_NULL(seekey_typing_display_text(&c, "secret"));
    TEST_ASSERT_NULL(seekey_typing_display_text(&c, NULL));
}

static void test_private_typing_detection_for_bongo(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);

    TEST_ASSERT_FALSE(seekey_key_is_private_typing(&c, KEY_E, SEEKEY_MOD_ALTGR));
    const char *modes[] = { "masked", "off" };
    for (guint i = 0; i < G_N_ELEMENTS(modes); i++) {
        g_strlcpy(c.typing_display, modes[i], sizeof(c.typing_display));
        TEST_ASSERT_TRUE(seekey_key_is_private_typing(&c, KEY_A, 0));
        TEST_ASSERT_TRUE(seekey_key_is_private_typing(&c, KEY_SPACE, SEEKEY_MOD_SHIFT));
        TEST_ASSERT_TRUE(seekey_key_is_private_typing(&c, KEY_E, SEEKEY_MOD_ALTGR));
        TEST_ASSERT_TRUE(seekey_key_is_private_typing(&c, KEY_YEN, SEEKEY_MOD_ALTGR | SEEKEY_MOD_SHIFT));
        TEST_ASSERT_TRUE(seekey_key_is_private_typing(&c, KEY_KPJPCOMMA, SEEKEY_MOD_ALTGR | SEEKEY_MOD_CTRL));
        TEST_ASSERT_TRUE(seekey_key_is_private_typing(&c, KEY_RO, SEEKEY_MOD_CTRL | SEEKEY_MOD_ALT));
        TEST_ASSERT_FALSE(seekey_key_is_private_typing(&c, KEY_A, SEEKEY_MOD_CTRL));
        TEST_ASSERT_FALSE(seekey_key_is_private_typing(&c, KEY_A, SEEKEY_MOD_ALT));
        TEST_ASSERT_FALSE(seekey_key_is_private_typing(&c, KEY_A, SEEKEY_MOD_SUPER | SEEKEY_MOD_ALTGR));
        TEST_ASSERT_FALSE(seekey_key_is_private_typing(&c, KEY_UP, SEEKEY_MOD_ALTGR));
        TEST_ASSERT_FALSE(seekey_key_is_private_typing(&c, KEY_LEFTSHIFT, 0));
    }
}

static void test_key_icon_default_unicode(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    const char *bs = seekey_key_icon(KEY_BACKSPACE, &c);
    TEST_ASSERT_NOT_NULL(bs);
    TEST_ASSERT_EQUAL_STRING("⌫", bs);

    const char *en = seekey_key_icon(KEY_ENTER, &c);
    TEST_ASSERT_NOT_NULL(en);
    TEST_ASSERT_EQUAL_STRING("↵", en);

    const char *sp = seekey_key_icon(KEY_SPACE, &c);
    TEST_ASSERT_NOT_NULL(sp);
    TEST_ASSERT_EQUAL_STRING("␣", sp);

    TEST_ASSERT_EQUAL_STRING("⬆", seekey_key_icon(KEY_UP, &c));
    TEST_ASSERT_EQUAL_STRING("⬇", seekey_key_icon(KEY_DOWN, &c));
    TEST_ASSERT_EQUAL_STRING("⬅", seekey_key_icon(KEY_LEFT, &c));
    TEST_ASSERT_EQUAL_STRING("➡", seekey_key_icon(KEY_RIGHT, &c));
}

static void test_laptop_action_legends_and_function_key_fallback(void)
{
    SeekeyConfig c = {0};
    TEST_ASSERT_EQUAL_STRING("♪+", seekey_key_icon(KEY_VOLUMEUP, &c));
    TEST_ASSERT_EQUAL_STRING("♪−", seekey_key_icon(KEY_VOLUMEDOWN, &c));
    TEST_ASSERT_EQUAL_STRING("🎙︎×", seekey_key_icon(KEY_MICMUTE, &c));
    TEST_ASSERT_EQUAL_STRING("▸Ⅱ", seekey_key_icon(KEY_PLAYPAUSE, &c));
    TEST_ASSERT_EQUAL_STRING("Fn + Esc", seekey_key_icon(KEY_FN_ESC, &c));
    TEST_ASSERT_EQUAL_STRING("Fn + F12", seekey_key_icon(KEY_FN_F12, &c));
    TEST_ASSERT_EQUAL_STRING("Fn + B", seekey_key_icon(KEY_FN_B, &c));
    TEST_ASSERT_EQUAL_STRING("Fn", seekey_key_name(KEY_FN));
    TEST_ASSERT_EQUAL_STRING("F1", seekey_key_name(KEY_F1));
    TEST_ASSERT_EQUAL_STRING("F24", seekey_key_name(KEY_F24));
    TEST_ASSERT_NULL(seekey_key_icon(KEY_F1, &c));
    TEST_ASSERT_NULL(seekey_key_icon(KEY_F24, &c));
    TEST_ASSERT_EQUAL_STRING("Keyboard Backlight Up", seekey_key_name(KEY_KBDILLUMUP));
    TEST_ASSERT_NOT_EQUAL(0, g_strcmp0(seekey_key_icon(KEY_KBDILLUMUP, &c),
                                       seekey_key_icon(KEY_BRIGHTNESSUP, &c)));
}

static void test_laptop_action_override_names(void)
{
    SeekeyConfig c = { .icon_override_count = 3, .icon_overrides = {
        {"Brightness Up", "sun+"}, {"KEY_TOUCHPAD_TOGGLE", "pad"},
        {"Key 224", "less light"}, /* old numeric label for KEY_BRIGHTNESSDOWN */
    }};
    TEST_ASSERT_EQUAL_STRING("sun+", seekey_key_icon(KEY_BRIGHTNESSUP, &c));
    TEST_ASSERT_EQUAL_STRING("pad", seekey_key_icon(KEY_TOUCHPAD_TOGGLE, &c));
    TEST_ASSERT_EQUAL_STRING("less light", seekey_key_icon(KEY_BRIGHTNESSDOWN, &c));
}

static void test_key_icon_override_wins(void)
{
    SeekeyConfig c;
    seekey_config_set_defaults(&c);
    c.icon_override_count = 1;
    g_strlcpy(c.icon_overrides[0].name, "Backspace",
              sizeof(c.icon_overrides[0].name));
    g_strlcpy(c.icon_overrides[0].icon, "X",
              sizeof(c.icon_overrides[0].icon));

    const char *bs = seekey_key_icon(KEY_BACKSPACE, &c);
    TEST_ASSERT_NOT_NULL(bs);
    TEST_ASSERT_EQUAL_STRING("X", bs);
}

static void test_is_modifier_table(void)
{
    TEST_ASSERT_TRUE(seekey_is_modifier(KEY_LEFTCTRL));
    TEST_ASSERT_TRUE(seekey_is_modifier(KEY_RIGHTCTRL));
    TEST_ASSERT_TRUE(seekey_is_modifier(KEY_LEFTSHIFT));
    TEST_ASSERT_TRUE(seekey_is_modifier(KEY_RIGHTSHIFT));
    TEST_ASSERT_TRUE(seekey_is_modifier(KEY_LEFTALT));
    TEST_ASSERT_TRUE(seekey_is_modifier(KEY_LEFTMETA));

    TEST_ASSERT_FALSE(seekey_is_modifier(KEY_A));
    TEST_ASSERT_FALSE(seekey_is_modifier(KEY_ENTER));
    TEST_ASSERT_FALSE(seekey_is_modifier(KEY_SPACE));
    TEST_ASSERT_FALSE(seekey_is_modifier(500));
}

static void test_mouse_button_names(void)
{
    TEST_ASSERT_EQUAL_STRING("LMB", seekey_mouse_button_name(BTN_LEFT));
    TEST_ASSERT_EQUAL_STRING("RMB", seekey_mouse_button_name(BTN_RIGHT));
    TEST_ASSERT_EQUAL_STRING("MMB", seekey_mouse_button_name(BTN_MIDDLE));
    TEST_ASSERT_NULL(seekey_mouse_button_name(BTN_0));
}

int run_keynames_tests(void)
{
    UnityBegin("test_keynames.c");
    RUN_TEST(test_key_name_known_codes);
    RUN_TEST(test_key_name_unknown_format);
    RUN_TEST(test_key_text_shifted_pairs);
    RUN_TEST(test_key_text_caps_lock_affects_letters_only);
    RUN_TEST(test_key_text_space_unaffected_by_shift);
    RUN_TEST(test_key_text_unknown_returns_null);
    RUN_TEST(test_typing_display_modes);
    RUN_TEST(test_private_typing_detection_for_bongo);
    RUN_TEST(test_key_icon_default_unicode);
    RUN_TEST(test_key_icon_override_wins);
    RUN_TEST(test_laptop_action_legends_and_function_key_fallback);
    RUN_TEST(test_laptop_action_override_names);
    RUN_TEST(test_is_modifier_table);
    RUN_TEST(test_mouse_button_names);
    return UnityEnd();
}
