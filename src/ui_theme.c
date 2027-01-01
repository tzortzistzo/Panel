/* ui_theme.c - the themes: the Theme struct, the palettes, the current theme T and its small helpers.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux's UI, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in 1.1.24 as a pure move (no code changed). */

/* ------------------------------------------------------------------ themes */
#define ARGBC(rgb) ((ARGB)(0xFF000000u | (rgb)))

typedef struct {
    int dark;                     /* 1 for Dark and Ocean */
    ARGB bg, group, line, text, sub, faint, track, sel, selText, hover, segLine, tile, knob;
    COLORREF bgRGB, groupRGB, textRGB, capRGB, borderRGB, trackRGB;
    int ocean;                    /* 2.9.132: the Ocean look (soft colour light behind, round glass cards, pill buttons) */
    int ink;                      /* 2.9.133: the Ink look (grey, a fine diagonal hatch, square cards with corner marks, Manrope + JetBrains Mono) */
    int oneline;                  /* 1.1.11: the One line look (no sidebar, tabs as words, one sentence that says how the PC is) */
    int list;                     /* 1.1.10: the List look (Windows 11 Settings: flat grey page, cards with a fine rim, bright captions, Segoe UI Variable) */
    int grid;                     /* 1.1.12: Telemetry Grid (jet black, top tabs, KPI strip, Manrope + JetBrains Mono) */
    int cards;                    /* 1.1.12: Sidebar Cards (left rail with live badges, elevated cards on a near-black canvas) */
    int early;                    /* 1.1.13: Early in the Sidebar Cards colours and cards (the user liked them) */
} Theme;

/* light: a warm cream (darker than before, for an OLED), no pure white anywhere. Cards sit a shade warmer/darker than the page.
 * text is a warm near-black. dark theme is unchanged (except the accent, below). */
static const Theme LIGHT = { 0,
    ARGBC(0xE6DDCC), ARGBC(0xDBD1BD), ARGBC(0xC6B9A1), ARGBC(0x2A251C), ARGBC(0x675F51), ARGBC(0xA89C86),
    ARGBC(0xCFC4AE), ARGBC(0x2A251C), ARGBC(0xE6DDCC), ARGBC(0xC6B9A1), ARGBC(0xBBAD93), ARGBC(0xCFC4AE), ARGBC(0xF1EADC),
    RGB(0xE6, 0xDD, 0xCC), RGB(0xDB, 0xD1, 0xBD), RGB(0x2A, 0x25, 0x1C), RGB(0x2A, 0x25, 0x1C), RGB(0xC6, 0xB9, 0xA1),
    RGB(0xCF, 0xC4, 0xAE), 0, 0, 0, 0, 0, 0 };

/* dark (2.9.65): a deep blue-grey page with soft colour light behind (paintMesh), glass cards (white at a few
 * percent, so the light shows through), cool off-white text and a light blue accent */
/* 1.1.13: Early takes the Sidebar Cards colours (near-black canvas, elevated cards with a #1b2028 rim, sky-blue accent,
 * Manrope + JetBrains Mono) and keeps its own layout */
static const Theme DARK = { 1,
    ARGBC(0x060709), ARGBC(0x0C0F13), ARGBC(0x1B2028), ARGBC(0xF2F4F8), ARGBC(0x8C96A6), ARGBC(0x6B7485),
    ARGBC(0x181D25), ARGBC(0xF2F4F8), ARGBC(0x090B0E), ARGBC(0x14181F), ARGBC(0x242A35), ARGBC(0x10141A), ARGBC(0xFFFFFF),
    RGB(0x06, 0x07, 0x09), RGB(0x0C, 0x0F, 0x13), RGB(0xF2, 0xF4, 0xF8), RGB(0x8C, 0x96, 0xA6), RGB(0x1B, 0x20, 0x28),
    RGB(0x18, 0x1D, 0x25), 0, 0, 0, 0, 0, 0, 1 };

/* Ink (2.9.133, after the "Ink Orbit" features section): greys only, a fine diagonal hatch on the page, square cards
 * lit a little from the top, corner marks like on a drawing, Manrope for words and JetBrains Mono for the figures */
static const Theme INK = { 1,
    ARGBC(0x0B0B0B), ARGBC(0x181818), ARGBC(0x262626), ARGBC(0xEEEEEE), ARGBC(0x8D8D8D), ARGBC(0x5D5D5D),
    ARGBC(0x232323), ARGBC(0xEEEEEE), ARGBC(0x121212), ARGBC(0x2C2C2C), ARGBC(0x363636), ARGBC(0x1E1E1E), ARGBC(0xEEEEEE),
    RGB(0x0B, 0x0B, 0x0B), RGB(0x18, 0x18, 0x18), RGB(0xEE, 0xEE, 0xEE), RGB(0x8D, 0x8D, 0x8D), RGB(0x26, 0x26, 0x26),
    RGB(0x23, 0x23, 0x23), 0, 1, 0, 0, 0, 0 };

/* List (1.1.10, after the Windows 11 Settings app): made to read easily. A flat dark grey page, cards a step lighter with a
 * fine rim, captions much brighter than in the other dark looks, the Windows sky-blue accent, no sidebar card */
static const Theme LIST = { 1,
    ARGBC(0x202020), ARGBC(0x2B2B2B), ARGBC(0x3A3A3A), ARGBC(0xF5F5F5), ARGBC(0xC8C8C8), ARGBC(0x9C9C9C),
    ARGBC(0x3A3A3A), ARGBC(0xF5F5F5), ARGBC(0x202020), ARGBC(0x353535), ARGBC(0x4A4A4A), ARGBC(0x333333), ARGBC(0xFFFFFF),
    RGB(0x20, 0x20, 0x20), RGB(0x2B, 0x2B, 0x2B), RGB(0xF5, 0xF5, 0xF5), RGB(0xC8, 0xC8, 0xC8), RGB(0x3A, 0x3A, 0x3A),
    RGB(0x3A, 0x3A, 0x3A), 0, 0, 0, 1, 0, 0 };

/* One line (1.1.11): as little as can be. A near-black page, no card backgrounds (a hairline above and below a group),
 * white words, grey for everything secondary, no accent colour but white; colour only for what wants a look */
static const Theme LINE = { 1,
    ARGBC(0x111113), ARGBC(0x111113), ARGBC(0x222225), ARGBC(0xF2F2F2), ARGBC(0x8A8A90), ARGBC(0x5C5C62),
    ARGBC(0x1D1D20), ARGBC(0xF2F2F2), ARGBC(0x111113), ARGBC(0x29292D), ARGBC(0x333337), ARGBC(0x1A1A1D), ARGBC(0xFFFFFF),
    RGB(0x11, 0x11, 0x13), RGB(0x11, 0x11, 0x13), RGB(0xF2, 0xF2, 0xF2), RGB(0x8A, 0x8A, 0x90), RGB(0x22, 0x22, 0x25),
    RGB(0x1D, 0x1D, 0x20), 0, 0, 1, 0, 0, 0 };

/* Telemetry Grid (1.1.12): a jet-black page, hairline rules, uppercase micro-labels, Manrope for words and
 * JetBrains Mono for the figures. No sidebar: the pages sit across the top, with a strip of live readings under them. */
static const Theme GRID = { 1,
    ARGBC(0x07080A), ARGBC(0x0C0E12), ARGBC(0x1C1E23), ARGBC(0xF2F3F5), ARGBC(0x8A8D95), ARGBC(0x6F727A),
    ARGBC(0x23262C), ARGBC(0xF2F3F5), ARGBC(0x07080A), ARGBC(0x16181D), ARGBC(0x33363D), ARGBC(0x101217), ARGBC(0xFFFFFF),
    RGB(0x07, 0x08, 0x0A), RGB(0x0C, 0x0E, 0x12), RGB(0xF2, 0xF3, 0xF5), RGB(0x8A, 0x8D, 0x95), RGB(0x1C, 0x1E, 0x23),
    RGB(0x23, 0x26, 0x2C), 0, 0, 0, 0, 1, 0 };

/* Sidebar Cards (1.1.12): a left rail with live badges, elevated cards (#0c0f13, rim #1b2028) on a #060709 canvas,
 * Manrope + JetBrains Mono, a sky-blue live accent */
static const Theme CARDS = { 1,
    ARGBC(0x060709), ARGBC(0x0C0F13), ARGBC(0x1B2028), ARGBC(0xF2F4F8), ARGBC(0x8C96A6), ARGBC(0x6B7485),
    ARGBC(0x181D25), ARGBC(0xF2F4F8), ARGBC(0x090B0E), ARGBC(0x14181F), ARGBC(0x242A35), ARGBC(0x10141A), ARGBC(0xFFFFFF),
    RGB(0x06, 0x07, 0x09), RGB(0x0C, 0x0F, 0x13), RGB(0xF2, 0xF4, 0xF8), RGB(0x8C, 0x96, 0xA6), RGB(0x1B, 0x20, 0x28),
    RGB(0x18, 0x1D, 0x25), 0, 0, 0, 0, 0, 1 };

static Theme T;
static int TrackMenuOD(HMENU m, UINT f, int x, int y, int r, HWND h, const RECT *rc);
#define TOGGLE_ON() (T.ink || T.oneline ? ARGBC(0x34C759) : C_ACCENT())   /* 2.9.147: an "on" switch (and a tick) in Ink is green, as on an iPhone */
#define KNOB_C() (T.dark ? ARGBC(0xFFFFFF) : T.knob)   /* switch and slider knobs: cream, not white, in the light theme */
#define C_AMBER (T.ocean ? ARGBC(0xE8BD62) : ARGBC(0xFF9F0A))
#define C_RED   (T.ocean ? ARGBC(0xF2937C) : ARGBC(0xFF3B30))
#define ACCENT_LIGHT 0x2563EB      /* a deeper blue on cream */
#define ACCENT_DARK  0x3B82F6      /* a brighter blue on dark (the 2.9.64 look, back in 2.9.69) */
#define NEON_2       0x8E8E8A      /* the other end of the dark theme's rims: a mid grey */
#define GROUP_SOLID() (T.group)   /* where the card colour must cover what is under it */
#define ACCENT_OCEAN 0x79B6E3      /* sky blue on the ocean page */
#define ACCENT_INK   0xD6D6D6      /* Ink: the ink itself, a light grey */
#define ACCENT_LIST  0x60CDFF      /* List: the Windows 11 dark-mode accent */
#define ACCENT_LINE  0xF2F2F2      /* One line: white */
#define ACCENT_GRID  0x8EC5FF      /* Telemetry Grid: the live operating point */
#define ACCENT_CARDS 0x5AA8FF      /* Sidebar Cards: the live accent */
static ARGB  C_ACCENT(void) { return ARGBC(T.cards || T.early ? ACCENT_CARDS : T.grid ? ACCENT_GRID : T.oneline ? ACCENT_LINE : T.list ? ACCENT_LIST : T.ink ? ACCENT_INK : T.ocean ? ACCENT_OCEAN : T.dark ? ACCENT_DARK : ACCENT_LIGHT); }
static unsigned accentRgb(void) { return T.cards || T.early ? ACCENT_CARDS : T.grid ? ACCENT_GRID : T.oneline ? ACCENT_LINE : T.list ? ACCENT_LIST : T.ink ? ACCENT_INK : T.ocean ? ACCENT_OCEAN : T.dark ? ACCENT_DARK : ACCENT_LIGHT; }
static int themeMono(void) { return T.ink || T.grid || T.cards || T.early; }
static int themeId(void) { return T.cards ? 7 : T.grid ? 6 : T.oneline ? 5 : T.list ? 4 : T.ink ? 3 : T.dark ? 1 : 0; }
