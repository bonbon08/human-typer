/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "keymap.h"

#include <gio/gio.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon.h>

#define EVDEV_OFFSET 8

struct Keymap {
    struct xkb_context *ctx;
    struct xkb_keymap  *xkb;
    struct xkb_state   *state;
    xkb_mod_mask_t      shift_mask;
    xkb_mod_mask_t      altgr_mask;   /* Mod5 / LevelThree */
    xkb_mod_mask_t      altgr_state;  /* Maske für xkb_state (reale Mods) */
    GHashTable         *chars;        /* gunichar -> KeyCombo* */
    char               *desc;
};

/* Physische Tastenreihen (evdev-Codes), leicht versetzt wie auf echter Tastatur. */
static const int ROWS[4][13] = {
    { KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0, KEY_MINUS, KEY_EQUAL, 0 },
    { KEY_Q, KEY_W, KEY_E, KEY_R, KEY_T, KEY_Y, KEY_U, KEY_I, KEY_O, KEY_P, KEY_LEFTBRACE, KEY_RIGHTBRACE, 0 },
    { KEY_A, KEY_S, KEY_D, KEY_F, KEY_G, KEY_H, KEY_J, KEY_K, KEY_L, KEY_SEMICOLON, KEY_APOSTROPHE, 0, 0 },
    { KEY_Z, KEY_X, KEY_C, KEY_V, KEY_B, KEY_N, KEY_M, KEY_COMMA, KEY_DOT, KEY_SLASH, 0, 0, 0 },
};

static int mask_bits(xkb_mod_mask_t m) { return __builtin_popcount(m); }

static gboolean is_keypad_sym(xkb_keysym_t sym)
{
    return sym >= XKB_KEY_KP_Space && sym <= XKB_KEY_KP_Equal;
}

Keymap *keymap_new(const char *layout, const char *variant, GError **error)
{
    Keymap *km = g_new0(Keymap, 1);
    km->ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_rule_names names = {
        .rules = NULL, .model = "pc105",
        .layout = layout, .variant = variant, .options = NULL,
    };
    km->xkb = km->ctx ? xkb_keymap_new_from_names(km->ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
    if (!km->xkb) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Tastaturlayout „%s“ konnte nicht geladen werden", layout);
        keymap_free(km);
        return NULL;
    }
    km->state = xkb_state_new(km->xkb);

    xkb_mod_index_t si = xkb_keymap_mod_get_index(km->xkb, XKB_MOD_NAME_SHIFT);
    xkb_mod_index_t m5 = xkb_keymap_mod_get_index(km->xkb, "Mod5");
    xkb_mod_index_t l3 = xkb_keymap_mod_get_index(km->xkb, "LevelThree");
    if (si != XKB_MOD_INVALID) km->shift_mask = 1u << si;
    if (m5 != XKB_MOD_INVALID) km->altgr_state = 1u << m5;
    km->altgr_mask = km->altgr_state;
    if (l3 != XKB_MOD_INVALID) km->altgr_mask |= 1u << l3;

    /* AltGr-Ebenen nur nutzen, wenn rechte Alt-Taste wirklich Level3 ist. */
    gboolean altgr_ok = FALSE;
    const xkb_keysym_t *syms;
    if (xkb_keymap_key_get_syms_by_level(km->xkb, KEY_RIGHTALT + EVDEV_OFFSET, 0, 0, &syms) == 1 &&
        syms[0] == XKB_KEY_ISO_Level3_Shift)
        altgr_ok = TRUE;

    km->chars = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);

    xkb_keycode_t min = xkb_keymap_min_keycode(km->xkb);
    xkb_keycode_t max = xkb_keymap_max_keycode(km->xkb);
    for (xkb_keycode_t kc = min; kc <= max; kc++) {
        if (kc < EVDEV_OFFSET) continue;
        xkb_level_index_t nlevels = xkb_keymap_num_levels_for_key(km->xkb, kc, 0);
        for (xkb_level_index_t lvl = 0; lvl < nlevels; lvl++) {
            if (xkb_keymap_key_get_syms_by_level(km->xkb, kc, 0, lvl, &syms) != 1) continue;
            if (is_keypad_sym(syms[0])) continue;
            gunichar c = xkb_keysym_to_utf32(syms[0]);
            if (c == 0 || c == '\r' || c == '\n' || c == '\t' || c == '\b' || c == 0x7f || c == 0x1b)
                continue;

            xkb_mod_mask_t masks[16];
            size_t nm = xkb_keymap_key_get_mods_for_level(km->xkb, kc, 0, lvl, masks, G_N_ELEMENTS(masks));
            xkb_mod_mask_t allowed = km->shift_mask | (altgr_ok ? km->altgr_mask : 0);
            int best = -1;
            for (size_t i = 0; i < nm; i++) {
                if (masks[i] & ~allowed) continue;
                if (best < 0 || mask_bits(masks[i]) < mask_bits(masks[best])) best = (int)i;
            }
            if (best < 0) continue;
            xkb_mod_mask_t m = masks[best];

            KeyCombo *existing = g_hash_table_lookup(km->chars, GUINT_TO_POINTER(c));
            if (existing) {
                xkb_mod_mask_t em = (existing->shift ? km->shift_mask : 0) |
                                    (existing->altgr ? km->altgr_state : 0);
                if (mask_bits(em) <= mask_bits(m)) continue;
            }
            KeyCombo *kcmb = g_new0(KeyCombo, 1);
            kcmb->code  = (int)kc - EVDEV_OFFSET;
            kcmb->shift = (m & km->shift_mask) != 0;
            kcmb->altgr = (m & km->altgr_mask) != 0;
            g_hash_table_replace(km->chars, GUINT_TO_POINTER(c), kcmb);
        }
    }

    km->desc = variant && *variant ? g_strdup_printf("%s (%s)", layout, variant) : g_strdup(layout);
    return km;
}

void keymap_free(Keymap *km)
{
    if (!km) return;
    if (km->chars) g_hash_table_destroy(km->chars);
    if (km->state) xkb_state_unref(km->state);
    if (km->xkb) xkb_keymap_unref(km->xkb);
    if (km->ctx) xkb_context_unref(km->ctx);
    g_free(km->desc);
    g_free(km);
}

const char *keymap_describe(const Keymap *km) { return km->desc; }

gboolean keymap_lookup(const Keymap *km, gunichar c, KeyCombo *out)
{
    if (c == '\n') { *out = (KeyCombo){ KEY_ENTER, FALSE, FALSE }; return TRUE; }
    if (c == '\t') { *out = (KeyCombo){ KEY_TAB, FALSE, FALSE }; return TRUE; }
    KeyCombo *k = g_hash_table_lookup(km->chars, GUINT_TO_POINTER(c));
    if (!k) return FALSE;
    *out = *k;
    return TRUE;
}

gunichar keymap_char_for(const Keymap *km, const KeyCombo *combo)
{
    xkb_mod_mask_t m = (combo->shift ? km->shift_mask : 0) | (combo->altgr ? km->altgr_state : 0);
    xkb_state_update_mask(km->state, m, 0, 0, 0, 0, 0);
    gunichar c = xkb_state_key_get_utf32(km->state, combo->code + EVDEV_OFFSET);
    xkb_state_update_mask(km->state, 0, 0, 0, 0, 0, 0);
    return c;
}

static gboolean find_pos(int code, int *row, int *col)
{
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 13; c++)
            if (ROWS[r][c] == code) { *row = r; *col = c; return TRUE; }
    return FALSE;
}

static int at(int r, int c)
{
    if (r < 0 || r > 3 || c < 0 || c > 12) return 0;
    return ROWS[r][c];
}

gboolean keymap_neighbor(const Keymap *km, const KeyCombo *in, GRand *rng,
                         KeyCombo *out, gunichar *out_char)
{
    int r, c;
    if (!find_pos(in->code, &r, &c)) return FALSE;

    /* Gleiche Reihe ist am wahrscheinlichsten, daher doppelt gewichtet. */
    int cand[8], n = 0;
    int same[] = { at(r, c - 1), at(r, c + 1) };
    int other[] = { at(r - 1, c), at(r - 1, c + 1), at(r + 1, c - 1), at(r + 1, c) };
    for (int i = 0; i < 2; i++) if (same[i]) { cand[n++] = same[i]; }
    for (int i = 0; i < 4; i++) if (other[i]) { cand[n++] = other[i]; }
    if (n == 0) return FALSE;

    for (int tries = 0; tries < 6; tries++) {
        int pick;
        int nsame = (same[0] != 0) + (same[1] != 0);
        if (nsame > 0 && g_rand_double(rng) < 0.65)
            pick = cand[g_rand_int_range(rng, 0, nsame)];
        else
            pick = cand[g_rand_int_range(rng, 0, n)];
        KeyCombo k = { pick, in->shift, in->altgr };
        gunichar ch = keymap_char_for(km, &k);
        if (ch && g_unichar_isgraph(ch)) {
            *out = k;
            *out_char = ch;
            return TRUE;
        }
    }
    return FALSE;
}

static void parse_source(const char *id, char **layout, char **variant)
{
    const char *plus = strchr(id, '+');
    if (plus) {
        *layout = g_strndup(id, plus - id);
        *variant = g_strdup(plus + 1);
    } else {
        *layout = g_strdup(id);
        *variant = NULL;
    }
}

static gboolean first_xkb(GVariant *v, char **layout, char **variant)
{
    GVariantIter it;
    const char *type, *id;
    g_variant_iter_init(&it, v);
    while (g_variant_iter_next(&it, "(&s&s)", &type, &id)) {
        if (g_str_equal(type, "xkb")) {
            parse_source(id, layout, variant);
            return TRUE;
        }
    }
    return FALSE;
}

void keymap_detect_layout(char **layout, char **variant)
{
    *layout = NULL;
    *variant = NULL;
    const char *schema_id = "org.gnome.desktop.input-sources";
    GSettingsSchemaSource *src = g_settings_schema_source_get_default();
    GSettingsSchema *schema = src ? g_settings_schema_source_lookup(src, schema_id, TRUE) : NULL;
    if (schema) {
        GSettings *s = g_settings_new(schema_id);
        GVariant *mru = g_settings_get_value(s, "mru-sources");
        if (!first_xkb(mru, layout, variant)) {
            GVariant *srcs = g_settings_get_value(s, "sources");
            first_xkb(srcs, layout, variant);
            g_variant_unref(srcs);
        }
        g_variant_unref(mru);
        g_object_unref(s);
        g_settings_schema_unref(schema);
    }
    if (!*layout) *layout = g_strdup("us");
}
