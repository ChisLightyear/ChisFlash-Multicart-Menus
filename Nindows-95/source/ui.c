#include <gba.h>
#include <gba_compression.h>
#include <stdio.h>
#include <string.h>

#include "chd_cover.h"
#include "flash.h"
#include "font.h"
#include "nor_info.h"
#include "ui.h"

/* Nindows 95 专属签名（同时保留 flash.c 中的 UMMF 以兼容封面与合卡工具）。 */
__attribute__((used)) const char GbaNindows95Signature[] = "N95F";

static BOOL sUiEnglish;

void UiSetLanguage(BOOL english) {
	sUiEnglish = english;
}

BOOL UiIsEnglish(void) {
	return sUiEnglish;
}

const char *UiLanguageText(const char *chinese, const char *english) {
	return sUiEnglish ? english : chinese;
}

#define UI_PAGE_0 ((volatile u16 *)AGB_VRAM)
#define UI_PAGE_1 ((volatile u16 *)((u8 *)AGB_VRAM + 0xA000))
#define UI_SCREEN_WORD_COUNT ((SCREEN_WIDTH * SCREEN_HEIGHT) / sizeof(u32))

/* ---------------- 封面协议常量（与 NS / XP 菜单完全一致） ---------------- */
#define UI_COVER_SRC_SIZE            56
#define UI_COVER_PIXEL_COUNT         (UI_COVER_SRC_SIZE * UI_COVER_SRC_SIZE)
#define UI_COVER_TAIL_TRAILER_OFFSET 0x0AFFF0
#define UI_COVER_TAIL_MAGIC          0x54564347
#define UI_COVER_PACK_MAGIC          0x564F4347
#define UI_COVER_FORMAT_VERSION      1
#define UI_COVER_SLOT_FORMAT_VERSION 2
#define UI_COVER_FLAG_PRESENT        0x01
#define UI_COVER_ENTRY_FLAG_LZ77     0x01
#define UI_COVER_PALETTE_FIRST       32
#define UI_COVER_PALETTE_LIMIT       240
#define UI_COVER_ROM_BASE            ((const u8 *)0x08000000)
#define UI_COVER_CACHE_SLOTS         8

/* ---------------- 桌面调色板槽位（索引 1 锁定纯白，32..239 留给封面） ---------------- */
#define W95_BLACK         0
#define W95_WHITE         1   /* 锁定纯白 0x7FFF，保护封面白色像素 */
#define W95_TEAL          2
#define W95_SILVER        3
#define W95_LIGHT         4
#define W95_DARK          5
#define W95_NAVY          6
#define W95_NAVY_HI       7
#define W95_SIDEBAR       8
#define W95_BLUE_TEXT     9
#define W95_RED           10
#define W95_GREEN         11
#define W95_BLUE          12
#define W95_YELLOW        13
#define W95_TEAL_DARK     14
#define W95_SELECT_DOT    15
#define W95_CART_BODY     16
#define W95_CART_SHADE    17
#define W95_CART_0        18
#define W95_CART_1        19
#define W95_CART_2        20
#define W95_CYAN_HI       21
#define W95_GRAY_TEXT     22
#define W95_TRAY_GREEN    23
#define W95_TRAY_AMBER    24
#define W95_MAP_FREE      25
#define W95_MAP_USED      26
#define W95_MAP_SEL       27
#define W95_MAP_GRID      28
#define W95_SHADOW        29
#define W95_BANNER_DARK   30
#define W95_SIDEBAR_BLUE  31
#define W95_TEXT_DARK     254
#define W95_SHORTCUT_BLUE 255

/* ---------------- 开机蓝天白云专用调色板索引 ---------------- */
#define B95_SKY_0         0
#define B95_WHITE         1
#define B95_SKY_1         2
#define B95_SKY_2         3
#define B95_SKY_3         4
#define B95_CLOUD_LIGHT   5
#define B95_CLOUD_SHADE   6
#define B95_BLACK         7
#define B95_RED           8
#define B95_RED_HI        9
#define B95_GREEN         10
#define B95_GREEN_HI      11
#define B95_BLUE          12
#define B95_BLUE_HI       13
#define B95_YELLOW        14
#define B95_YELLOW_HI     15
#define B95_SUB_NAVY      16
#define B95_LOGO_SHADOW   17
#define B95_BAR_BASE      32  /* 32..47 共 16 阶蓝青白流动渐变 */

/* ---------------- 桌面布局几何常量 ---------------- */
#define DESK_CELL_W        58
#define DESK_CELL_H        68
#define DESK_ORIGIN_X      4
#define DESK_ORIGIN_Y      3
#define DESK_ICON_SIZE     38
#define DESK_ICON_OX       10
#define DESK_ICON_OY       2
#define DESK_LABEL_Y       42
#define DESK_LABEL_W       54
#define TASKBAR_Y          142
#define TASKBAR_H          18
#define TASKBAR_START_X    2
#define TASKBAR_START_W    50
#define TASKBAR_TITLE_X    55
#define TASKBAR_TITLE_W    118
#define TASKBAR_TITLE_VIEW 110
#define TASKBAR_TRAY_X     176
#define TASKBAR_TRAY_W     62
#define TITLE_SCROLL_DELAY 48
#define TITLE_SCROLL_GAP   16
#define TITLE_SCROLL_DIV   2

typedef struct UiCoverCache_ {
	u16 cover_index;
	BOOL valid;
	u32 stamp;
	u8 pixels[UI_COVER_PIXEL_COUNT];
} UiCoverCache;

typedef struct DeskLabelCacheEntry_ {
	u16 glyph_indices[2][24];
	u8 glyph_x[2][24];
	u8 counts[2];
	u16 widths[2];
	u8 line_count;
	u8 font_index;
} DeskLabelCacheEntry;

typedef struct DeskLabelCache_ {
	u32 itemlist_offset;
	u16 page_start;
	u16 roms_total;
	BOOL valid;
	DeskLabelCacheEntry entries[UI_DESKTOP_PAGE_SIZE];
} DeskLabelCache;

EWRAM_BSS static UiCoverCache sCoverCache[UI_COVER_CACHE_SLOTS] ALIGN(4);
EWRAM_BSS static DeskLabelCache sDeskLabelCache;
static BOOL sBootPageDrawn[2];
static u32 sCoverCacheStamp;
static const u8 *sCoverPack;
static CoverPackHeader sCoverHeader;
static u32 sCoverPackSize;
static BOOL sCoverUsesEntrySlots;
static BOOL sAusarCovers;
static u8 sActivePaletteMode;  /* 0=未设, 1=boot, 3=desktop */
static u8 sPendingPaletteMode; /* 延迟到 VBlank 期间随 UiPresent 原子切换 */

/* 封面 56 -> 38 最近邻采样表，零除法极速缩放。 */
static const u8 sScale56To38[DESK_ICON_SIZE] = {
	0, 1, 3, 4, 6, 7, 9, 10, 12, 13, 15, 16, 18, 19, 21, 22, 24, 25, 27,
	28, 30, 31, 33, 34, 36, 37, 39, 40, 42, 43, 45, 46, 48, 49, 51, 52, 54, 55
};

/* ---------------- 经典像素鼠标指针（10×14） ---------------- */
static const char *const sCursorBitmap[14] = {
	"X.........",
	"XX........",
	"XWX.......",
	"XWWX......",
	"XWWWX.....",
	"XWWWWX....",
	"XWWWWWX...",
	"XWWWWWWX..",
	"XWWWWWWWX.",
	"XWWXXXXXX.",
	"XWXWX.....",
	"XX.XWX....",
	"X..XWX....",
	"....XX...."
};

/* ---------------- 粗体像素徽标字模（高 12px） ---------------- */
typedef struct BigGlyph_ {
	char ch;
	u8 width;
	const u16 rows[12];
} BigGlyph;

static const BigGlyph sLogoGlyphs[] = {
	{ 'N', 9, { 0x183, 0x1C3, 0x1E3, 0x1F3, 0x1B3, 0x19B, 0x18F, 0x187, 0x183, 0x183, 0x183, 0x183 } },
	{ 'i', 3, { 0x007, 0x007, 0x000, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007 } },
	{ 'n', 7, { 0x000, 0x000, 0x000, 0x06E, 0x07F, 0x063, 0x063, 0x063, 0x063, 0x063, 0x063, 0x063 } },
	{ 'd', 7, { 0x003, 0x003, 0x003, 0x03F, 0x07F, 0x063, 0x063, 0x063, 0x063, 0x063, 0x07F, 0x03F } },
	{ 'o', 7, { 0x000, 0x000, 0x000, 0x03E, 0x07F, 0x063, 0x063, 0x063, 0x063, 0x063, 0x07F, 0x03E } },
	{ 'w', 11,{ 0x000, 0x000, 0x000, 0x61B, 0x61B, 0x61B, 0x326, 0x376, 0x3FE, 0x1CC, 0x1CC, 0x18C } },
	{ 's', 7, { 0x000, 0x000, 0x000, 0x03E, 0x07F, 0x060, 0x07E, 0x03F, 0x003, 0x063, 0x07F, 0x03E } },
	{ '9', 7, { 0x03E, 0x07F, 0x063, 0x063, 0x07F, 0x03F, 0x003, 0x003, 0x006, 0x066, 0x07C, 0x038 } },
	{ '5', 7, { 0x07F, 0x07F, 0x060, 0x060, 0x07E, 0x07F, 0x003, 0x003, 0x003, 0x063, 0x07F, 0x03E } },
	{ ' ', 4, { 0 } }
};

/* ---------------- 竖排开始菜单侧栏迷你字模（高 7px，宽 5px） ---------------- */
typedef struct MiniGlyph_ {
	char ch;
	u8 width;
	u8 rows[7];
} MiniGlyph;

static const MiniGlyph sMiniGlyphs[] = {
	{ 'N', 5, { 0x11, 0x19, 0x1D, 0x15, 0x13, 0x11, 0x11 } },
	{ 'i', 2, { 0x02, 0x00, 0x02, 0x02, 0x02, 0x02, 0x02 } },
	{ 'n', 4, { 0x00, 0x00, 0x0E, 0x09, 0x09, 0x09, 0x09 } },
	{ 'd', 4, { 0x01, 0x01, 0x07, 0x09, 0x09, 0x09, 0x07 } },
	{ 'o', 4, { 0x00, 0x00, 0x06, 0x09, 0x09, 0x09, 0x06 } },
	{ 'w', 5, { 0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A } },
	{ 's', 4, { 0x00, 0x00, 0x07, 0x08, 0x06, 0x01, 0x0E } },
	{ '9', 5, { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C } },
	{ '5', 5, { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
	{ ' ', 3, { 0 } }
};

/* ---------------- 底层绘图原语 ---------------- */
static volatile u16 *UiBackBuffer(void) {
	return (REG_DISPCNT & 0x0010) ? UI_PAGE_0 : UI_PAGE_1;
}

static inline void UiDrawPixel(volatile u16 *buffer, s16 x, s16 y, u8 color) {
	if (x < 0 || x >= SCREEN_WIDTH || y < 0 || y >= SCREEN_HEIGHT) return;
	u16 offset = (y * SCREEN_WIDTH + x) >> 1;
	u16 pair = buffer[offset];
	if (x & 1) buffer[offset] = (pair & 0x00FF) | ((u16)color << 8);
	else buffer[offset] = (pair & 0xFF00) | color;
}

static void UiClear(volatile u16 *buffer, u8 color) {
	u32 word = (u32)color * 0x01010101;
	CpuFastSet(&word, (void *)buffer, FILL | COPY32 | UI_SCREEN_WORD_COUNT);
}

IWRAM_CODE ARM_CODE static void UiFillRect(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, u8 color) {
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > SCREEN_WIDTH) w = SCREEN_WIDTH - x;
	if (y + h > SCREEN_HEIGHT) h = SCREEN_HEIGHT - y;
	if (w <= 0 || h <= 0) return;

	s16 end_x = x + w;
	u16 color_pair = color | ((u16)color << 8);
	for (s16 row = y; row < y + h; row++) {
		volatile u16 *dst = buffer + row * (SCREEN_WIDTH / 2) + (x >> 1);
		s16 col = x;
		if (col & 1) {
			*dst = (*dst & 0x00FF) | ((u16)color << 8);
			dst++;
			col++;
		}
		while (col + 1 < end_x) {
			*dst++ = color_pair;
			col += 2;
		}
		if (col < end_x) {
			*dst = (*dst & 0xFF00) | color;
		}
	}
}

static void UiDrawOutline(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, u8 color) {
	UiFillRect(buffer, x, y, w, 1, color);
	UiFillRect(buffer, x, y + h - 1, w, 1, color);
	UiFillRect(buffer, x, y, 1, h, color);
	UiFillRect(buffer, x + w - 1, y, 1, h, color);
}

/* 经典点状虚线焦点框（Win95 选中图标高亮框）。 */
static void UiDrawDottedRect(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, u8 color) {
	for (s16 px = x; px < x + w; px += 2) {
		UiDrawPixel(buffer, px, y, color);
		UiDrawPixel(buffer, px, y + h - 1, color);
	}
	for (s16 py = y; py < y + h; py += 2) {
		UiDrawPixel(buffer, x, py, color);
		UiDrawPixel(buffer, x + w - 1, py, color);
	}
}

/* 经典 Windows 95 立体 3D 灰框（raised=TRUE 凸起，raised=FALSE 凹陷）。 */
static void UiDrawBevel(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, BOOL raised, u8 fill) {
	if (w < 4 || h < 4) return;
	UiFillRect(buffer, x, y, w, h, fill);
	if (raised) {
		/* 外层左上白、右下黑；内层左上浅灰、右下深灰 */
		UiFillRect(buffer, x, y, w - 1, 1, W95_WHITE);
		UiFillRect(buffer, x, y, 1, h - 1, W95_WHITE);
		UiFillRect(buffer, x + 1, y + 1, w - 3, 1, W95_LIGHT);
		UiFillRect(buffer, x + 1, y + 1, 1, h - 3, W95_LIGHT);
		UiFillRect(buffer, x + 1, y + h - 2, w - 2, 1, W95_DARK);
		UiFillRect(buffer, x + w - 2, y + 1, 1, h - 2, W95_DARK);
		UiFillRect(buffer, x, y + h - 1, w, 1, W95_BLACK);
		UiFillRect(buffer, x + w - 1, y, 1, h, W95_BLACK);
	} else {
		/* 凹陷：外层左上深灰、右下白；内层左上黑、右下浅灰 */
		UiFillRect(buffer, x, y, w - 1, 1, W95_DARK);
		UiFillRect(buffer, x, y, 1, h - 1, W95_DARK);
		UiFillRect(buffer, x + 1, y + 1, w - 3, 1, W95_BLACK);
		UiFillRect(buffer, x + 1, y + 1, 1, h - 3, W95_BLACK);
		UiFillRect(buffer, x + 1, y + h - 2, w - 2, 1, W95_LIGHT);
		UiFillRect(buffer, x + w - 2, y + 1, 1, h - 2, W95_LIGHT);
		UiFillRect(buffer, x, y + h - 1, w, 1, W95_WHITE);
		UiFillRect(buffer, x + w - 1, y, 1, h, W95_WHITE);
	}
}

/* 轻量 1px 立体凹框（用于系统托盘/输入槽）。 */
static void UiDrawThinSunken(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, u8 fill) {
	UiFillRect(buffer, x, y, w, h, fill);
	UiFillRect(buffer, x, y, w - 1, 1, W95_DARK);
	UiFillRect(buffer, x, y, 1, h - 1, W95_DARK);
	UiFillRect(buffer, x, y + h - 1, w, 1, W95_WHITE);
	UiFillRect(buffer, x + w - 1, y, 1, h, W95_WHITE);
}

static void UiFillCircle(volatile u16 *buffer, s16 cx, s16 cy, s16 r, u8 color) {
	s16 r2 = r * r;
	for (s16 dy = -r; dy <= r; dy++) {
		s16 hw = r;
		while (hw > 0 && hw * hw + dy * dy > r2) hw--;
		UiFillRect(buffer, cx - hw, cy + dy, hw * 2 + 1, 1, color);
	}
}

static void UiDrawStyledText(
	volatile u16 *buffer,
	s16 x,
	s16 y,
	const u16 *text,
	u8 length,
	u8 fg_color,
	s16 clip_left,
	s16 clip_right,
	BOOL shadow,
	u8 shadow_color
) {
	DrawTextColoredClipped(x, (u8)y, text, length, font, buffer, clip_left, clip_right, fg_color, shadow, shadow_color);
}

static void UiDrawUtf8Colored(volatile u16 *buffer, s16 x, s16 y, u8 align, const char *text, u8 color, BOOL shadow, u8 shadow_color) {
	u16 unicode[64];
	u8 length = Utf8ToUnicode(text, unicode, 64);
	u16 width = MeasureTextWidth(unicode, length, font);
	s16 draw_x = x;
	if (align == ALIGN_CENTER) draw_x = (SCREEN_WIDTH - width) / 2;
	else if (align == ALIGN_RIGHT) draw_x = SCREEN_WIDTH - width - x;
	s16 clip_l = draw_x > 0 ? draw_x : 0;
	s16 clip_r = draw_x + width + 2 < SCREEN_WIDTH ? draw_x + width + 2 : SCREEN_WIDTH;
	UiDrawStyledText(buffer, draw_x, y, unicode, length, color, clip_l, clip_r, shadow, shadow_color);
}

static void UiDrawUtf8Wrapped(volatile u16 *buffer, s16 x, s16 y, s16 max_w, u8 line_h, const char *text, u8 color, u8 max_lines) {
	u16 unicode[96];
	u8 length = Utf8ToUnicode(text, unicode, 96);
	u8 pos = 0;
	u8 line = 0;
	while (pos < length && line < max_lines) {
		while (pos < length && unicode[pos] == ' ') pos++;
		if (pos >= length) break;
		u8 start = pos;
		u8 count = 0;
		u16 w = 0;
		u8 last_space = 0xFF;
		while (pos < length) {
			u16 ch = unicode[pos];
			u16 gi = GetFontIndex(ch, font);
			if (gi == 0xFFFF) gi = GetFontIndex(0x2753, font);
			u8 cw = gi != 0xFFFF ? GetFontIndexWidth(gi, ch, font) : 0;
			if (w + cw > max_w && count > 0) break;
			if (ch == ' ') last_space = pos;
			w += cw;
			count++;
			pos++;
		}
		if (pos < length && last_space != 0xFF && last_space > start) {
			count = last_space - start;
			pos = last_space + 1;
		}
		UiDrawStyledText(buffer, x, y + line * line_h, unicode + start, count, color, x, x + max_w + 2, FALSE, 0);
		line++;
	}
}

static void UiDrawBigText(volatile u16 *buffer, s16 x, s16 y, const char *text, u8 color, u8 scale, BOOL shadow, u8 shadow_color) {
	s16 cx = x;
	for (const char *p = text; *p != 0; p++) {
		const BigGlyph *g = NULL;
		for (u32 i = 0; i < sizeof(sLogoGlyphs) / sizeof(sLogoGlyphs[0]); i++) {
			if (sLogoGlyphs[i].ch == *p) { g = &sLogoGlyphs[i]; break; }
		}
		if (g == NULL) { cx += 4 * scale; continue; }
		for (u8 r = 0; r < 12; r++) {
			u16 bits = g->rows[r];
			for (u8 c = 0; c < g->width; c++) {
				if ((bits >> (g->width - 1 - c)) & 1) {
					if (shadow) UiFillRect(buffer, cx + c * scale + 1, y + r * scale + 1, scale, scale, shadow_color);
					UiFillRect(buffer, cx + c * scale, y + r * scale, scale, scale, color);
				}
			}
		}
		cx += (g->width + 1) * scale;
	}
}

static s16 UiMeasureBigText(const char *text, u8 scale) {
	s16 w = 0;
	for (const char *p = text; *p != 0; p++) {
		const BigGlyph *g = NULL;
		for (u32 i = 0; i < sizeof(sLogoGlyphs) / sizeof(sLogoGlyphs[0]); i++) {
			if (sLogoGlyphs[i].ch == *p) { g = &sLogoGlyphs[i]; break; }
		}
		w += g ? (g->width + 1) * scale : 4 * scale;
	}
	return w > 0 ? w - scale : 0;
}

/* 自下而上竖排绘制开始菜单经典品牌条文字。 */
static void UiDrawSidebarBrand(volatile u16 *buffer, s16 x, s16 bottom_y) {
	const char *word1 = "Nindows";
	const char *word2 = "95";
	s16 cy = bottom_y;
	for (const char *p = word1; *p != 0; p++) {
		const MiniGlyph *g = NULL;
		for (u32 i = 0; i < sizeof(sMiniGlyphs) / sizeof(sMiniGlyphs[0]); i++) {
			if (sMiniGlyphs[i].ch == *p) { g = &sMiniGlyphs[i]; break; }
		}
		if (!g) { cy -= 4; continue; }
		for (u8 r = 0; r < 7; r++) {
			for (u8 c = 0; c < g->width; c++) {
				if ((g->rows[r] >> (g->width - 1 - c)) & 1) {
					UiDrawPixel(buffer, x + r, cy - c, W95_LIGHT);
				}
			}
		}
		cy -= (g->width + 1);
	}
	cy -= 2;
	for (const char *p = word2; *p != 0; p++) {
		const MiniGlyph *g = NULL;
		for (u32 i = 0; i < sizeof(sMiniGlyphs) / sizeof(sMiniGlyphs[0]); i++) {
			if (sMiniGlyphs[i].ch == *p) { g = &sMiniGlyphs[i]; break; }
		}
		if (!g) continue;
		for (u8 r = 0; r < 7; r++) {
			for (u8 c = 0; c < g->width; c++) {
				if ((g->rows[r] >> (g->width - 1 - c)) & 1) {
					UiDrawPixel(buffer, x + r, cy - c, W95_WHITE);
				}
			}
		}
		cy -= (g->width + 1);
	}
}

/* ---------------- 调色板切换 ---------------- */
static void UiApplyBootPalette(void) {
	if (sActivePaletteMode == 1) return;
	sActivePaletteMode = 1;
	BG_PALETTE[B95_SKY_0] = RGB555(0x30, 0x80, 0xC8);
	BG_PALETTE[B95_WHITE] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[B95_SKY_1] = RGB555(0x50, 0xA0, 0xE0);
	BG_PALETTE[B95_SKY_2] = RGB555(0x78, 0xC0, 0xF0);
	BG_PALETTE[B95_SKY_3] = RGB555(0x98, 0xD8, 0xF8);
	BG_PALETTE[B95_CLOUD_LIGHT] = RGB555(0xE4, 0xF4, 0xFF);
	BG_PALETTE[B95_CLOUD_SHADE] = RGB555(0xB4, 0xDC, 0xF4);
	BG_PALETTE[B95_BLACK] = RGB555(0x00, 0x00, 0x00);
	BG_PALETTE[B95_RED] = RGB555(0xD8, 0x30, 0x18);
	BG_PALETTE[B95_RED_HI] = RGB555(0xF8, 0x70, 0x48);
	BG_PALETTE[B95_GREEN] = RGB555(0x38, 0xA8, 0x28);
	BG_PALETTE[B95_GREEN_HI] = RGB555(0x80, 0xD8, 0x60);
	BG_PALETTE[B95_BLUE] = RGB555(0x18, 0x68, 0xD8);
	BG_PALETTE[B95_BLUE_HI] = RGB555(0x58, 0xA8, 0xF8);
	BG_PALETTE[B95_YELLOW] = RGB555(0xF0, 0xB8, 0x10);
	BG_PALETTE[B95_YELLOW_HI] = RGB555(0xF8, 0xE4, 0x58);
	BG_PALETTE[B95_SUB_NAVY] = RGB555(0x10, 0x24, 0x48);
	BG_PALETTE[B95_LOGO_SHADOW] = RGB555(0x18, 0x48, 0x80);

	/* 底部经典 16 阶蓝→青→浅蓝→白 循环渐变条调色板 */
	static const u8 ramp[16][3] = {
		{ 0x50, 0x88, 0xB8 }, { 0x40, 0x80, 0xB8 }, { 0x30, 0x78, 0xC0 }, { 0x20, 0x78, 0xC8 },
		{ 0x28, 0x90, 0xD8 }, { 0x48, 0xB0, 0xE8 }, { 0x78, 0xD0, 0xF8 }, { 0xB8, 0xE8, 0xFF },
		{ 0xE8, 0xF8, 0xFF }, { 0xC8, 0xF0, 0xFF }, { 0x90, 0xD8, 0xF8 }, { 0x60, 0xB8, 0xE8 },
		{ 0x40, 0xA0, 0xD8 }, { 0x38, 0x90, 0xC8 }, { 0x48, 0x90, 0xC0 }, { 0x58, 0x90, 0xB8 }
	};
	for (u8 i = 0; i < 16; i++) {
		BG_PALETTE[B95_BAR_BASE + i] = RGB555(ramp[i][0], ramp[i][1], ramp[i][2]);
	}
	BG_PALETTE[254] = RGB555(0x10, 0x24, 0x48);
}

static void UiApplyDesktopPalette(void) {
	if (sActivePaletteMode == 3) return;
	sActivePaletteMode = 3;
	BG_PALETTE[W95_BLACK] = RGB555(0x00, 0x00, 0x00);
	BG_PALETTE[W95_WHITE] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[W95_TEAL] = RGB555(0x00, 0x80, 0x80);
	BG_PALETTE[W95_SILVER] = RGB555(0xC0, 0xC0, 0xC0);
	BG_PALETTE[W95_LIGHT] = RGB555(0xDF, 0xDF, 0xDF);
	BG_PALETTE[W95_DARK] = RGB555(0x80, 0x80, 0x80);
	BG_PALETTE[W95_NAVY] = RGB555(0x00, 0x00, 0x80);
	BG_PALETTE[W95_NAVY_HI] = RGB555(0x10, 0x84, 0xD0);
	BG_PALETTE[W95_SIDEBAR] = RGB555(0x58, 0x58, 0x60);
	BG_PALETTE[W95_BLUE_TEXT] = RGB555(0x00, 0x00, 0xA8);
	BG_PALETTE[W95_RED] = RGB555(0xD8, 0x20, 0x20);
	BG_PALETTE[W95_GREEN] = RGB555(0x20, 0x98, 0x30);
	BG_PALETTE[W95_BLUE] = RGB555(0x18, 0x60, 0xD8);
	BG_PALETTE[W95_YELLOW] = RGB555(0xF8, 0xD8, 0x20);
	BG_PALETTE[W95_TEAL_DARK] = RGB555(0x00, 0x58, 0x58);
	BG_PALETTE[W95_SELECT_DOT] = RGB555(0xC8, 0xD8, 0xFF);
	BG_PALETTE[W95_CART_BODY] = RGB555(0xB8, 0xB4, 0xA8);
	BG_PALETTE[W95_CART_SHADE] = RGB555(0x78, 0x74, 0x68);
	BG_PALETTE[W95_CART_0] = RGB555(0xC8, 0x38, 0x48);
	BG_PALETTE[W95_CART_1] = RGB555(0x28, 0x70, 0xC8);
	BG_PALETTE[W95_CART_2] = RGB555(0x38, 0x90, 0x48);
	BG_PALETTE[W95_CYAN_HI] = RGB555(0x20, 0xB0, 0xB0);
	BG_PALETTE[W95_GRAY_TEXT] = RGB555(0x50, 0x50, 0x54);
	BG_PALETTE[W95_TRAY_GREEN] = RGB555(0x28, 0xB8, 0x38);
	BG_PALETTE[W95_TRAY_AMBER] = RGB555(0xE8, 0x98, 0x18);
	BG_PALETTE[W95_MAP_FREE] = RGB555(0xE8, 0xE8, 0xE0);
	BG_PALETTE[W95_MAP_USED] = RGB555(0x00, 0x80, 0x80);
	BG_PALETTE[W95_MAP_SEL] = RGB555(0x00, 0x00, 0x80);
	BG_PALETTE[W95_MAP_GRID] = RGB555(0x90, 0x90, 0x90);
	BG_PALETTE[W95_SHADOW] = RGB555(0x00, 0x40, 0x40);
	BG_PALETTE[W95_BANNER_DARK] = RGB555(0x00, 0x48, 0x88);
	BG_PALETTE[W95_SIDEBAR_BLUE] = RGB555(0x00, 0x20, 0x60);

	for (u8 i = 240; i <= 244; i++) BG_PALETTE[i] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[250] = RGB555(0x60, 0x60, 0x68);
	BG_PALETTE[251] = RGB555(0x48, 0x48, 0x50);
	BG_PALETTE[252] = RGB555(0x30, 0x30, 0x38);
	BG_PALETTE[253] = RGB555(0x20, 0x20, 0x24);
	BG_PALETTE[W95_TEXT_DARK] = RGB555(0x00, 0x00, 0x00);
	BG_PALETTE[W95_SHORTCUT_BLUE] = RGB555(0x00, 0x00, 0x80);

	/* 恢复封面调色板区间 32..239。 */
	if (sAusarCovers) {
		for (unsigned i = 32; i < 212; ++i) BG_PALETTE[i] = cover_rgb555(i);
	} else if (sCoverPack != NULL) {
		memcpy(
			&BG_PALETTE[sCoverHeader.palette_base],
			sCoverPack + sCoverHeader.palette_offset,
			(u32)sCoverHeader.palette_count * sizeof(u16)
		);
	} else {
		for (unsigned i = 32; i < 212; ++i) BG_PALETTE[i] = cover_rgb555(i);
	}
}

/* ---------------- 封面加载与缓存 ---------------- */
static const u8 *UiGetCoverBitmap(u8 cover_index) {
	if (sCoverPack == NULL || cover_index >= sCoverHeader.cover_count) return NULL;
	UiCoverCache *oldest = &sCoverCache[0];
	for (u8 slot_index = 0; slot_index < UI_COVER_CACHE_SLOTS; slot_index++) {
		UiCoverCache *slot = &sCoverCache[slot_index];
		if (slot->valid && slot->cover_index == cover_index) {
			slot->stamp = ++sCoverCacheStamp;
			return slot->pixels;
		}
		if (!slot->valid) {
			oldest = slot;
			break;
		}
		if (slot->stamp < oldest->stamp) oldest = slot;
	}

	CoverPackEntry entry;
	memcpy(
		&entry,
		sCoverPack + sCoverHeader.entries_offset + (u32)cover_index * sCoverHeader.entry_size,
		sizeof(entry)
	);
	if (entry.raw_size != UI_COVER_PIXEL_COUNT ||
		entry.data_offset < sCoverHeader.data_offset ||
		entry.stored_size == 0 ||
		entry.data_offset > sCoverPackSize ||
		entry.stored_size > sCoverPackSize - entry.data_offset) return NULL;

	const u8 *source = sCoverPack + entry.data_offset;
	if ((entry.flags & UI_COVER_ENTRY_FLAG_LZ77) != 0) {
		u32 lz_header;
		memcpy(&lz_header, source, sizeof(lz_header));
		if ((lz_header & 0xFF) != 0x10 || (lz_header >> 8) != UI_COVER_PIXEL_COUNT) return NULL;
		LZ77UnCompWram(source, oldest->pixels);
	} else {
		if (entry.stored_size != UI_COVER_PIXEL_COUNT) return NULL;
		memcpy(oldest->pixels, source, UI_COVER_PIXEL_COUNT);
	}
	oldest->cover_index = cover_index;
	oldest->valid = TRUE;
	oldest->stamp = ++sCoverCacheStamp;
	return oldest->pixels;
}

static const u8 *UiGetItemCover(const ItemConfig *item, u16 entry_slot) {
	if (item == NULL) return NULL;
	if (sAusarCovers) {
		if (item->cover_index != COVER_BANK_A && item->cover_index != COVER_BANK_B) return NULL;
		return (const u8 *)AGB_ROM + chd_cover_addr(item->save_index, item->cover_index);
	}
	if (sCoverPack == NULL) return NULL;
	u16 cover_index;
	if ((item->cover_flags & UI_COVER_FLAG_PRESENT) != 0) {
		cover_index = item->cover_index;
	} else if (sCoverUsesEntrySlots) {
		cover_index = entry_slot;
	} else {
		return NULL;
	}
	if (cover_index >= sCoverHeader.cover_count) return NULL;
	return UiGetCoverBitmap((u8)cover_index);
}

IWRAM_CODE ARM_CODE static void UiBlitCover38(volatile u16 *buffer, s16 x, s16 y, const u8 *pixels) {
	for (u8 dy = 0; dy < DESK_ICON_SIZE; dy++) {
		const u8 *src_row = pixels + (u32)sScale56To38[dy] * UI_COVER_SRC_SIZE;
		volatile u16 *dst = buffer + ((y + dy) * SCREEN_WIDTH + x) / 2;
		for (u8 dx = 0; dx < DESK_ICON_SIZE; dx += 2) {
			u8 p0 = src_row[sScale56To38[dx]];
			u8 p1 = src_row[sScale56To38[dx + 1]];
			*dst++ = p0 | ((u16)p1 << 8);
		}
	}
}

void UiInitialize(void) {
	__asm__ volatile("" : : "r"(GbaNindows95Signature));
	SetMode(MODE_4 | BG2_ENABLE);
	UiSetLanguage((MENU_SETTINGS_DEFAULT & MENU_SETTING_ENGLISH) != 0);
	sCoverPack = NULL;
	sCoverPackSize = 0;
	memset(&sCoverHeader, 0, sizeof(sCoverHeader));
	memset(sCoverCache, 0, sizeof(sCoverCache));
	sCoverCacheStamp = 0;
	sCoverUsesEntrySlots = FALSE;
	sActivePaletteMode = 0;
	sPendingPaletteMode = 0;
	sDeskLabelCache.valid = FALSE;
	sBootPageDrawn[0] = FALSE;
	sBootPageDrawn[1] = FALSE;
	sAusarCovers = CartridgeGetProfile()->backend == CART_BACKEND_AUSAR;

	CoverTailTrailer trailer;
	memcpy(&trailer, UI_COVER_ROM_BASE + UI_COVER_TAIL_TRAILER_OFFSET, sizeof(trailer));
	if (!sAusarCovers && trailer.magic == UI_COVER_TAIL_MAGIC &&
		trailer.version == UI_COVER_FORMAT_VERSION &&
		trailer.size == sizeof(CoverTailTrailer) &&
		trailer.pack_offset < UI_COVER_TAIL_TRAILER_OFFSET &&
		trailer.pack_size == UI_COVER_TAIL_TRAILER_OFFSET - trailer.pack_offset) {
		const u8 *pack = UI_COVER_ROM_BASE + trailer.pack_offset;
		CoverPackHeader header;
		memcpy(&header, pack, sizeof(header));
		if (header.magic == UI_COVER_PACK_MAGIC &&
			(header.version == UI_COVER_FORMAT_VERSION ||
			 header.version == UI_COVER_SLOT_FORMAT_VERSION) &&
			header.header_size == sizeof(CoverPackHeader) &&
			header.width == UI_COVER_SRC_SIZE && header.height == UI_COVER_SRC_SIZE &&
			header.entry_size == sizeof(CoverPackEntry) && header.cover_count > 0 &&
			header.palette_base >= UI_COVER_PALETTE_FIRST &&
			header.palette_count > 0 &&
			header.palette_base + header.palette_count <= UI_COVER_PALETTE_LIMIT &&
			header.palette_offset >= header.header_size &&
			header.palette_offset + (u32)header.palette_count * sizeof(u16) <= header.entries_offset &&
			header.entries_offset + (u32)header.cover_count * header.entry_size <= header.data_offset &&
			header.data_offset <= trailer.pack_size) {
			sCoverPack = pack;
			sCoverHeader = header;
			sCoverPackSize = trailer.pack_size;
			sCoverUsesEntrySlots = header.version == UI_COVER_SLOT_FORMAT_VERSION;
			for (u16 i = 0; i < header.cover_count && i < UI_COVER_CACHE_SLOTS; i++) {
				UiGetCoverBitmap((u8)i);
			}
		}
	}

	UiApplyBootPalette();
	UiClear(UI_PAGE_0, B95_SKY_0);
	UiClear(UI_PAGE_1, B95_SKY_0);
}

void UiTitleScrollInitialize(UiTitleScroll *scroll) {
	scroll->frame = 0;
	scroll->offset = 0;
}

BOOL UiTitleScrollAdvance(UiTitleScroll *scroll, const ItemConfig *item) {
	LoadFont(item->font);
	u16 title_width = MeasureTextWidth(item->title, item->title_length, font);
	if (title_width <= TASKBAR_TITLE_VIEW) return FALSE;
	if (scroll->frame < TITLE_SCROLL_DELAY) {
		scroll->frame++;
		return FALSE;
	}
	scroll->frame++;
	if (((scroll->frame - TITLE_SCROLL_DELAY) % TITLE_SCROLL_DIV) != 0) return FALSE;
	scroll->offset++;
	if (scroll->offset >= title_width + TITLE_SCROLL_GAP) UiTitleScrollInitialize(scroll);
	return TRUE;
}

void UiPresent(void) {
	REG_DISPCNT ^= 0x0010;
	if (sPendingPaletteMode == 1) UiApplyBootPalette();
	else if (sPendingPaletteMode == 3) UiApplyDesktopPalette();
	sPendingPaletteMode = 0;
}

/* ---------------- 经典 Win95 飞窗四色旗 + 像素拖尾 ---------------- */
static void UiDrawFlyingFlag95(volatile u16 *buffer, s16 x, s16 y) {
	/* 左侧经典黑色碎块飞尾 */
	static const s8 trail[][4] = {
		{ -30, 4, 4, 3 }, { -22, 2, 5, 4 }, { -25, 11, 4, 4 }, { -16, 8, 6, 4 },
		{ -19, 17, 5, 4 }, { -29, 21, 3, 3 }, { -12, 24, 5, 4 }, { -21, 29, 4, 3 },
		{ -14, 1, 5, 4 }, { -9, 14, 5, 4 }, { -10, 31, 6, 4 }, { -25, 34, 4, 2 },
		{ -15, 37, 5, 3 }, { -7, 21, 4, 3 }, { -8, 6, 4, 4 }
	};
	for (u32 i = 0; i < sizeof(trail) / sizeof(trail[0]); i++) {
		u8 c = (i % 3 == 0) ? B95_BLACK : (i % 3 == 1 ? B95_RED : B95_BLUE);
		UiFillRect(buffer, x + trail[i][0], y + trail[i][1], trail[i][2], trail[i][3], c);
	}

	/* 黑色描边波浪窗口框架 + 四色扇格 */
	static const s8 wave[20] = { 0, -1, -2, -3, -3, -2, -1, 0, 1, 2, 2, 2, 1, 0, -1, -2, -2, -1, 0, 1 };
	for (s16 col = 0; col < 19; col++) {
		s16 wy = wave[col];
		s16 wx = x + col;
		/* 左列：上红下蓝 */
		UiFillRect(buffer, wx, y + wy, 1, 17, B95_BLACK);
		UiFillRect(buffer, wx, y + wy + 2, 1, 13, col < 9 ? B95_RED_HI : B95_RED);
		UiFillRect(buffer, wx, y + wy + 18, 1, 17, B95_BLACK);
		UiFillRect(buffer, wx, y + wy + 20, 1, 13, col < 9 ? B95_BLUE_HI : B95_BLUE);

		/* 右列：上绿下黄 */
		s16 rwy = wave[(col + 8) % 20];
		s16 rwx = x + col + 21;
		UiFillRect(buffer, rwx, y + rwy, 1, 17, B95_BLACK);
		UiFillRect(buffer, rwx, y + rwy + 2, 1, 13, col < 9 ? B95_GREEN_HI : B95_GREEN);
		UiFillRect(buffer, rwx, y + rwy + 18, 1, 17, B95_BLACK);
		UiFillRect(buffer, rwx, y + rwy + 20, 1, 13, col < 9 ? B95_YELLOW_HI : B95_YELLOW);
	}
	/* 左右外框封边 */
	UiFillRect(buffer, x - 2, y + wave[0], 2, 35, B95_BLACK);
	UiFillRect(buffer, x + 40, y + wave[7], 2, 35, B95_BLACK);
}

/* ---------------- 阶段一：经典 Win95 蓝天白云开机启动屏 ---------------- */
void UiRenderBootScreen(u16 frame) {
	volatile u16 *buffer = UiBackBuffer();
	u8 page_idx = (buffer == UI_PAGE_1) ? 1 : 0;

	if (frame == 0) {
		sBootPageDrawn[0] = FALSE;
		sBootPageDrawn[1] = FALSE;
		sPendingPaletteMode = 1;
	}

	if (!sBootPageDrawn[page_idx]) {
		/* 蓝天纵渐变 */
		UiFillRect(buffer, 0, 0, SCREEN_WIDTH, 32, B95_SKY_0);
		UiFillRect(buffer, 0, 32, SCREEN_WIDTH, 36, B95_SKY_1);
		UiFillRect(buffer, 0, 68, SCREEN_WIDTH, 42, B95_SKY_2);
		UiFillRect(buffer, 0, 110, SCREEN_WIDTH, 43, B95_SKY_3);

		/* 柔和白云层 */
		UiFillCircle(buffer, 32, 38, 16, B95_CLOUD_SHADE);
		UiFillCircle(buffer, 50, 32, 20, B95_CLOUD_LIGHT);
		UiFillCircle(buffer, 72, 39, 15, B95_WHITE);
		UiFillCircle(buffer, 44, 36, 15, B95_WHITE);

		UiFillCircle(buffer, 180, 26, 15, B95_CLOUD_SHADE);
		UiFillCircle(buffer, 198, 22, 21, B95_CLOUD_LIGHT);
		UiFillCircle(buffer, 220, 28, 16, B95_WHITE);
		UiFillCircle(buffer, 192, 26, 15, B95_WHITE);

		UiFillCircle(buffer, 26, 116, 18, B95_CLOUD_SHADE);
		UiFillCircle(buffer, 48, 108, 22, B95_CLOUD_LIGHT);
		UiFillCircle(buffer, 74, 114, 17, B95_WHITE);
		UiFillCircle(buffer, 42, 112, 16, B95_WHITE);

		UiFillCircle(buffer, 182, 130, 15, B95_CLOUD_SHADE);
		UiFillCircle(buffer, 204, 124, 21, B95_CLOUD_LIGHT);
		UiFillCircle(buffer, 224, 128, 16, B95_WHITE);
		UiFillCircle(buffer, 198, 128, 14, B95_WHITE);

		/* 经典飞窗四色旗 */
		UiDrawFlyingFlag95(buffer, 104, 22);

		/* ChisLightyear 副标 */
		LoadFont(0);
		UiDrawUtf8Colored(buffer, 0, 68, ALIGN_CENTER, "ChisLightyear", B95_SUB_NAVY, FALSE, B95_SKY_2);

		/* 粗体像素 Nindows 95 徽标（95 亮白配 1px 深蓝四向勾边，云上对比度更锐利） */
		s16 w_nin = UiMeasureBigText("Nindows", 2);
		s16 w_95 = UiMeasureBigText("95", 2);
		s16 total_w = w_nin + 6 + w_95;
		s16 logo_x = (SCREEN_WIDTH - total_w) / 2;
		s16 x95 = logo_x + w_nin + 6;
		UiDrawBigText(buffer, logo_x, 82, "Nindows", B95_BLACK, 2, TRUE, B95_WHITE);
		UiDrawBigText(buffer, x95 - 1, 82, "95", B95_LOGO_SHADOW, 2, FALSE, 0);
		UiDrawBigText(buffer, x95 + 1, 82, "95", B95_LOGO_SHADOW, 2, FALSE, 0);
		UiDrawBigText(buffer, x95, 81, "95", B95_LOGO_SHADOW, 2, FALSE, 0);
		UiDrawBigText(buffer, x95, 83, "95", B95_LOGO_SHADOW, 2, FALSE, 0);
		UiDrawBigText(buffer, x95, 82, "95", B95_WHITE, 2, FALSE, 0);

		/* 双语启动提示 */
		UiDrawUtf8Colored(
			buffer, 0, 126, ALIGN_CENTER,
			UiLanguageText("正在启动 Nindows 95...", "Starting Nindows 95..."),
			B95_SUB_NAVY, FALSE, B95_SKY_3
		);

		sBootPageDrawn[page_idx] = TRUE;
	}

	/* 底部全宽 7px 经典蓝青白循环流动进度条 */
	s16 shift = (s16)(frame * 3);
	for (s16 y = 153; y < SCREEN_HEIGHT; y++) {
		volatile u16 *dst = buffer + y * (SCREEN_WIDTH / 2);
		for (s16 x = 0; x < SCREEN_WIDTH; x += 2) {
			u8 c0 = B95_BAR_BASE + (u8)((((x - shift) >> 2) + 1024) & 15);
			u8 c1 = B95_BAR_BASE + (u8)((((x + 1 - shift) >> 2) + 1024) & 15);
			*dst++ = c0 | ((u16)c1 << 8);
		}
	}
}

/* ---------------- 桌面图标与标签 ---------------- */
static void UiDrawShortcutBadge(volatile u16 *buffer, s16 x, s16 y) {
	UiFillRect(buffer, x, y, 7, 7, W95_WHITE);
	UiDrawOutline(buffer, x, y, 7, 7, W95_BLACK);
	UiDrawPixel(buffer, x + 2, y + 4, W95_SHORTCUT_BLUE);
	UiDrawPixel(buffer, x + 3, y + 3, W95_SHORTCUT_BLUE);
	UiDrawPixel(buffer, x + 4, y + 2, W95_SHORTCUT_BLUE);
	UiFillRect(buffer, x + 2, y + 2, 3, 1, W95_SHORTCUT_BLUE);
	UiFillRect(buffer, x + 4, y + 2, 1, 3, W95_SHORTCUT_BLUE);
}

/* 无封面时绘制复古 3D 灰米色卡带图标。 */
static void UiDrawFallbackCartIcon(volatile u16 *buffer, s16 x, s16 y, u16 item_index) {
	static const u8 palette_idx[3] = { W95_CART_0, W95_CART_1, W95_CART_2 };
	u8 accent = palette_idx[item_index % 3];
	UiFillRect(buffer, x + 3, y + 5, 32, 30, W95_CART_BODY);
	UiFillRect(buffer, x + 3, y + 3, 32, 4, W95_LIGHT);
	UiFillRect(buffer, x + 3, y + 33, 32, 2, W95_CART_SHADE);
	UiDrawOutline(buffer, x + 2, y + 3, 34, 32, W95_BLACK);
	UiFillRect(buffer, x + 6, y + 9, 26, 17, accent);
	UiFillRect(buffer, x + 6, y + 9, 26, 3, W95_WHITE);
	UiDrawOutline(buffer, x + 6, y + 9, 26, 17, W95_BLACK);
	UiFillRect(buffer, x + 8, y + 29, 22, 3, W95_CART_SHADE);
	UiFillRect(buffer, x + 10, y + 15, 18, 6, W95_WHITE);
	UiFillRect(buffer, x + 12, y + 17, 14, 2, accent);
}

static void UiDrawCursorArrow(volatile u16 *buffer, s16 x, s16 y) {
	for (s16 r = 0; r < 14; r++) {
		const char *row = sCursorBitmap[r];
		for (s16 c = 0; c < 10; c++) {
			if (row[c] == 'X') UiDrawPixel(buffer, x + c, y + r, W95_BLACK);
			else if (row[c] == 'W') UiDrawPixel(buffer, x + c, y + r, W95_WHITE);
		}
	}
}

static BOOL UiIsCjk(u16 ch) {
	return (ch >= 0x3400 && ch <= 0x4DBF) || (ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0xF900 && ch <= 0xFAFF);
}

static void UiBuildDeskLabelEntry(DeskLabelCacheEntry *entry, const ItemConfig *item) {
	memset(entry, 0, sizeof(*entry));
	entry->font_index = item->font;
	LoadFont(item->font);

	u8 effective_len = 0;
	u8 max_len = item->title_length < 0x30 ? item->title_length : 0x30;
	while (effective_len < max_len) {
		u16 ch = item->title[effective_len];
		if (ch == 0 || ch == 0xFFFF) break;
		effective_len++;
	}
	while (effective_len > 0 && item->title[effective_len - 1] == ' ') effective_len--;

	u16 lines[2][24];
	u8 lengths[2] = { 0, 0 };
	u16 line_widths[2] = { 0, 0 };
	u16 gidx[2][24];
	u8 gx[2][24];
	u8 line_count = 0;
	u8 pos = 0;

	while (pos < effective_len && line_count < 2) {
		while (pos < effective_len && item->title[pos] == ' ') pos++;
		if (pos >= effective_len) break;
		u16 w = 0;
		u8 start = pos;
		u8 last_space = 0xFF;
		while (pos < effective_len && lengths[line_count] < 22) {
			u16 ch = item->title[pos];
			u16 gi = GetFontIndex(ch, font);
			if (gi == 0xFFFF) gi = GetFontIndex(0x2753, font);
			u8 cw = gi != 0xFFFF ? GetFontIndexWidth(gi, ch, font) : 0;
			if (w + cw > DESK_LABEL_W - 2) break;
			if (ch == ' ' && !UiIsCjk(ch)) last_space = pos;
			gidx[line_count][lengths[line_count]] = gi;
			gx[line_count][lengths[line_count]] = (u8)w;
			lines[line_count][lengths[line_count]] = ch;
			lengths[line_count]++;
			w += cw;
			pos++;
		}
		if (pos < effective_len && last_space != 0xFF && last_space > start && line_count == 0) {
			u8 keep = last_space - start;
			lengths[line_count] = keep;
			pos = last_space + 1;
		} else if (lengths[line_count] == 0) {
			u16 ch = item->title[start];
			u16 gi = GetFontIndex(ch, font);
			if (gi == 0xFFFF) gi = GetFontIndex(0x2753, font);
			u8 cw = gi != 0xFFFF ? GetFontIndexWidth(gi, ch, font) : 0;
			gidx[line_count][0] = gi;
			gx[line_count][0] = 0;
			lines[line_count][0] = ch;
			lengths[line_count] = 1;
			w = cw;
			pos = start + 1;
		}
		if (lengths[line_count] > 0) {
			u8 last_i = lengths[line_count] - 1;
			u16 last_gi = gidx[line_count][last_i];
			u8 last_w = last_gi != 0xFFFF ? GetFontIndexWidth(last_gi, lines[line_count][last_i], font) : 0;
			line_widths[line_count] = gx[line_count][last_i] + last_w;
		}
		line_count++;
	}

	while (pos < effective_len && item->title[pos] == ' ') pos++;
	if (pos < effective_len && line_count > 0) {
		u8 li = line_count - 1;
		u16 egi = GetFontIndex(0x2026, font);
		u8 ew = egi != 0xFFFF ? GetFontIndexWidth(egi, 0x2026, font) : 0;
		while (lengths[li] > 0 && line_widths[li] + ew > DESK_LABEL_W - 2) {
			lengths[li]--;
			if (lengths[li] == 0) {
				line_widths[li] = 0;
			} else {
				u8 last_i = lengths[li] - 1;
				u16 last_gi = gidx[li][last_i];
				u8 last_w = last_gi != 0xFFFF ? GetFontIndexWidth(last_gi, lines[li][last_i], font) : 0;
				line_widths[li] = gx[li][last_i] + last_w;
			}
		}
		if (lengths[li] < 23 && egi != 0xFFFF) {
			gidx[li][lengths[li]] = egi;
			gx[li][lengths[li]] = (u8)line_widths[li];
			lengths[li]++;
			line_widths[li] += ew;
		}
	}

	entry->line_count = line_count;
	for (u8 i = 0; i < line_count; i++) {
		entry->counts[i] = lengths[i];
		entry->widths[i] = line_widths[i];
		memcpy(entry->glyph_indices[i], gidx[i], lengths[i] * sizeof(u16));
		memcpy(entry->glyph_x[i], gx[i], lengths[i]);
	}
}

static void UiDrawDesktopLabel(volatile u16 *buffer, s16 cell_x, s16 cell_y, const DeskLabelCacheEntry *entry, BOOL selected) {
	LoadFont(entry->font_index);
	u8 fh = GetFontHeight();
	u8 row_h = fh > 11 ? 11 : fh;
	s16 label_y = cell_y + DESK_LABEL_Y;
	if (selected && entry->line_count > 0) {
		s16 max_w = 0;
		for (u8 i = 0; i < entry->line_count; i++) {
			if ((s16)entry->widths[i] > max_w) max_w = (s16)entry->widths[i];
		}
		s16 box_w = max_w + 4;
		if (box_w > DESK_LABEL_W) box_w = DESK_LABEL_W;
		s16 box_x = cell_x + (DESK_CELL_W - box_w) / 2;
		s16 box_y = label_y + 2;
		s16 box_h = entry->line_count * row_h + 3;
		if (box_y + box_h > TASKBAR_Y - 1) box_h = TASKBAR_Y - 1 - box_y;
		UiFillRect(buffer, box_x, box_y, box_w, box_h, W95_NAVY);
		UiDrawDottedRect(buffer, box_x, box_y, box_w, box_h, W95_SELECT_DOT);
	}

	for (u8 i = 0; i < entry->line_count; i++) {
		s16 tx = cell_x + (DESK_CELL_W - (s16)entry->widths[i]) / 2;
		s16 ty = label_y + i * row_h;
		if (ty + 8 >= TASKBAR_Y) break;
		DrawGlyphRunClipped(
			tx, (u8)ty,
			entry->glyph_indices[i], entry->glyph_x[i], entry->counts[i],
			font, buffer, cell_x, cell_x + DESK_CELL_W,
			W95_WHITE, !selected, W95_SHADOW
		);
	}
}

IWRAM_CODE ARM_CODE static void UiDrawDesktopIcon(volatile u16 *buffer, s16 cell_x, s16 cell_y, u16 item_index, u16 entry_slot, const ItemConfig *item, const DeskLabelCacheEntry *label, BOOL selected) {
	s16 ix = cell_x + DESK_ICON_OX;
	s16 iy = cell_y + DESK_ICON_OY;

	if (selected) {
		UiFillRect(buffer, ix - 2, iy - 2, DESK_ICON_SIZE + 4, DESK_ICON_SIZE + 4, W95_NAVY);
		UiDrawDottedRect(buffer, ix - 3, iy - 3, DESK_ICON_SIZE + 6, DESK_ICON_SIZE + 6, W95_SELECT_DOT);
	}

	const u8 *cover = UiGetItemCover(item, entry_slot);
	if (cover != NULL) {
		UiBlitCover38(buffer, ix, iy, cover);
		UiDrawOutline(buffer, ix - 1, iy - 1, DESK_ICON_SIZE + 2, DESK_ICON_SIZE + 2, selected ? W95_WHITE : W95_BLACK);
	} else {
		UiDrawFallbackCartIcon(buffer, ix, iy, item_index);
	}

	UiDrawShortcutBadge(buffer, ix, iy + DESK_ICON_SIZE - 7);
	UiDrawDesktopLabel(buffer, cell_x, cell_y, label, selected);
}

/* ---------------- 经典 3D 灰任务栏 ---------------- */
static void UiDrawMiniFlag(volatile u16 *buffer, s16 x, s16 y) {
	UiFillRect(buffer, x, y, 4, 4, W95_RED);
	UiFillRect(buffer, x + 5, y, 4, 4, W95_GREEN);
	UiFillRect(buffer, x, y + 5, 4, 4, W95_BLUE);
	UiFillRect(buffer, x + 5, y + 5, 4, 4, W95_YELLOW);
}

static void UiDrawSpeakerIcon(volatile u16 *buffer, s16 x, s16 y, BOOL enabled) {
	UiFillRect(buffer, x, y + 2, 2, 4, W95_DARK);
	UiFillRect(buffer, x + 2, y + 1, 2, 6, W95_YELLOW);
	UiDrawPixel(buffer, x + 4, y, W95_BLACK);
	UiDrawPixel(buffer, x + 4, y + 7, W95_BLACK);
	UiFillRect(buffer, x + 4, y + 1, 1, 6, W95_YELLOW);
	if (enabled) {
		UiDrawPixel(buffer, x + 6, y + 2, W95_NAVY);
		UiDrawPixel(buffer, x + 7, y + 3, W95_NAVY);
		UiDrawPixel(buffer, x + 7, y + 4, W95_NAVY);
		UiDrawPixel(buffer, x + 6, y + 5, W95_NAVY);
	} else {
		for (s16 d = 0; d < 5; d++) {
			UiDrawPixel(buffer, x + 5 + d, y + 2 + d, W95_RED);
			UiDrawPixel(buffer, x + 9 - d, y + 2 + d, W95_RED);
		}
	}
}

static void UiDrawTaskbar(volatile u16 *buffer, const UiDesktopView *view, const ItemConfig *selected_item) {
	/* 任务栏顶部经典白/浅灰斜边与银灰主体 */
	UiFillRect(buffer, 0, TASKBAR_Y, SCREEN_WIDTH, TASKBAR_H, W95_SILVER);
	UiFillRect(buffer, 0, TASKBAR_Y, SCREEN_WIDTH, 1, W95_WHITE);
	UiFillRect(buffer, 0, TASKBAR_Y + 1, SCREEN_WIDTH, 1, W95_LIGHT);

	/* 左侧 3D 立体灰「开始 / Start」按钮 */
	s16 press = view->start_menu_open ? 1 : 0;
	UiDrawBevel(buffer, TASKBAR_START_X, TASKBAR_Y + 2, TASKBAR_START_W, 14, !view->start_menu_open, W95_SILVER);
	if (view->start_menu_open) {
		UiDrawDottedRect(buffer, TASKBAR_START_X + 3, TASKBAR_Y + 4, TASKBAR_START_W - 6, 10, W95_BLACK);
	}
	UiDrawMiniFlag(buffer, TASKBAR_START_X + 4 + press, TASKBAR_Y + 5 + press);
	LoadFont(0);
	UiDrawUtf8Colored(
		buffer, TASKBAR_START_X + 15 + press, TASKBAR_Y + 1 + press, ALIGN_LEFT,
		UiLanguageText("开始", "Start"),
		W95_BLACK, FALSE, 0
	);

	/* 中间活动任务栏按钮（凹陷浅灰态） */
	UiDrawThinSunken(buffer, TASKBAR_TITLE_X, TASKBAR_Y + 2, TASKBAR_TITLE_W, 14, W95_LIGHT);
	if (selected_item != NULL && view->roms_total > 0) {
		LoadFont(selected_item->font);
		s16 clip_l = TASKBAR_TITLE_X + 4;
		s16 clip_r = TASKBAR_TITLE_X + TASKBAR_TITLE_W - 4;
		u8 tlen = 0;
		u8 tmax = selected_item->title_length < 0x30 ? selected_item->title_length : 0x30;
		while (tlen < tmax && selected_item->title[tlen] != 0 && selected_item->title[tlen] != 0xFFFF) tlen++;
		u16 tw = MeasureTextWidth(selected_item->title, tlen, font);
		if (tw <= TASKBAR_TITLE_VIEW) {
			UiDrawStyledText(buffer, clip_l, TASKBAR_Y + 1, selected_item->title, tlen, W95_BLACK, clip_l, clip_r, FALSE, 0);
		} else {
			u16 offset = view->title_scroll ? view->title_scroll->offset : 0;
			u16 cycle = tw + TITLE_SCROLL_GAP;
			s16 x1 = clip_l - (s16)offset;
			s16 x2 = x1 + (s16)cycle;
			UiDrawStyledText(buffer, x1, TASKBAR_Y + 1, selected_item->title, tlen, W95_BLACK, clip_l, clip_r, FALSE, 0);
			if (x2 < clip_r) {
				UiDrawStyledText(buffer, x2, TASKBAR_Y + 1, selected_item->title, tlen, W95_BLACK, clip_l, clip_r, FALSE, 0);
			}
		}
	} else {
		LoadFont(0);
		s16 clip_l = TASKBAR_TITLE_X + 4;
		s16 clip_r = TASKBAR_TITLE_X + TASKBAR_TITLE_W - 4;
		if (view->status_text != NULL && view->status_length > 0) {
			UiDrawStyledText(
				buffer, clip_l, TASKBAR_Y + 1,
				view->status_text, view->status_length,
				view->status_tone == UI_STATUS_ERROR ? W95_RED : W95_BLACK,
				clip_l, clip_r, FALSE, 0
			);
		} else {
			UiDrawUtf8Colored(buffer, clip_l, TASKBAR_Y + 1, ALIGN_LEFT, "Nindows 95", W95_BLACK, FALSE, 0);
		}
	}

	/* 右侧 3D 凹陷系统托盘（留足空间容纳 105/105 零重叠） */
	UiDrawThinSunken(buffer, TASKBAR_TRAY_X, TASKBAR_Y + 2, TASKBAR_TRAY_W, 14, W95_SILVER);
	UiDrawSpeakerIcon(buffer, TASKBAR_TRAY_X + 3, TASKBAR_Y + 5, view->sound_enabled);
	u8 dot_color = view->status_tone == UI_STATUS_ERROR ? W95_RED
		: (view->status_tone == UI_STATUS_BUSY ? W95_TRAY_AMBER : W95_TRAY_GREEN);
	UiFillRect(buffer, TASKBAR_TRAY_X + 15, TASKBAR_Y + 7, 4, 4, dot_color);
	UiDrawOutline(buffer, TASKBAR_TRAY_X + 15, TASKBAR_Y + 7, 4, 4, W95_BLACK);

	char counter[16];
	if (view->roms_total > 0) {
		sniprintf(counter, sizeof(counter), "%02u/%02u", (unsigned)(view->selected_index + 1), (unsigned)view->roms_total);
	} else {
		sniprintf(counter, sizeof(counter), "00/00");
	}
	LoadFont(0);
	UiDrawUtf8Colored(buffer, 4, TASKBAR_Y + 1, ALIGN_RIGHT, counter, W95_BLACK, FALSE, 0);
}

/* ---------------- 经典 Win95 单栏开始菜单（左侧竖排品牌条 + 9 项） ---------------- */
static void UiDrawStartMenuIcon(volatile u16 *buffer, s16 x, s16 y, u8 row, BOOL sound_on) {
	switch (row) {
	case 0: /* 运行游戏 */
		UiFillRect(buffer, x, y + 1, 9, 7, W95_NAVY);
		UiFillRect(buffer, x + 1, y + 2, 7, 5, W95_CYAN_HI);
		UiFillRect(buffer, x + 3, y + 3, 2, 3, W95_WHITE);
		break;
	case 1: /* 重播开机 */
		UiDrawMiniFlag(buffer, x, y);
		break;
	case 2: /* 音效 */
		UiDrawSpeakerIcon(buffer, x, y + 1, sound_on);
		break;
	case 3: /* 语言 */
		UiFillRect(buffer, x, y, 9, 9, W95_BLUE);
		UiDrawOutline(buffer, x, y, 9, 9, W95_BLACK);
		UiFillRect(buffer, x + 2, y + 3, 5, 1, W95_WHITE);
		UiFillRect(buffer, x + 4, y + 1, 1, 7, W95_WHITE);
		UiFillRect(buffer, x + 2, y + 5, 5, 1, W95_WHITE);
		break;
	case 4: /* 我的电脑 */
		UiFillRect(buffer, x + 1, y, 7, 6, W95_LIGHT);
		UiDrawOutline(buffer, x + 1, y, 7, 6, W95_BLACK);
		UiFillRect(buffer, x + 2, y + 1, 5, 4, W95_TEAL);
		UiFillRect(buffer, x, y + 6, 9, 2, W95_DARK);
		break;
	case 5: /* 磁盘空间映射 */
		UiFillRect(buffer, x, y + 1, 9, 7, W95_MAP_FREE);
		UiDrawOutline(buffer, x, y + 1, 9, 7, W95_BLACK);
		UiFillRect(buffer, x + 1, y + 2, 4, 2, W95_TEAL);
		UiFillRect(buffer, x + 1, y + 5, 6, 2, W95_NAVY);
		break;
	case 6: /* 关于 */
		UiFillCircle(buffer, x + 4, y + 4, 4, W95_NAVY);
		UiFillRect(buffer, x + 4, y + 2, 1, 1, W95_WHITE);
		UiFillRect(buffer, x + 4, y + 4, 1, 3, W95_WHITE);
		break;
	case 7: /* 休眠 */
		UiFillCircle(buffer, x + 4, y + 4, 4, W95_YELLOW);
		UiFillCircle(buffer, x + 6, y + 3, 3, W95_NAVY);
		break;
	default: /* 重启 */
		UiFillRect(buffer, x, y, 9, 9, W95_RED);
		UiDrawOutline(buffer, x, y, 9, 9, W95_BLACK);
		UiFillRect(buffer, x + 4, y + 2, 1, 4, W95_WHITE);
		UiFillRect(buffer, x + 2, y + 4, 5, 1, W95_WHITE);
		break;
	}
}

static void UiDrawStartMenu(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 menu_x = 2;
	const s16 menu_w = 148;
	const s16 sidebar_w = 18;
	const s16 item_h = 13;
	const s16 sep_h = 4;
	/* 分组：0-3 功能 | 分隔 | 4-6 系统 | 分隔 | 7-8 电源 */
	const s16 inner_h = UI_START_MENU_COUNT * item_h + 2 * sep_h + 2;
	const s16 menu_h = inner_h + 4;
	const s16 menu_y = TASKBAR_Y - menu_h;

	UiDrawBevel(buffer, menu_x, menu_y, menu_w, menu_h, TRUE, W95_SILVER);

	/* 左侧竖排 Nindows 95 经典灰蓝品牌条 */
	UiFillRect(buffer, menu_x + 2, menu_y + 2, sidebar_w, menu_h - 4, W95_SIDEBAR);
	UiFillRect(buffer, menu_x + 2, menu_y + 2, sidebar_w, 26, W95_SIDEBAR_BLUE);
	UiDrawSidebarBrand(buffer, menu_x + 7, menu_y + menu_h - 8);

	const char *labels[UI_START_MENU_COUNT] = {
		UiLanguageText("运行游戏", "Run Game"),
		UiLanguageText("重播开机画面", "Replay Startup"),
		view->sound_enabled
			? UiLanguageText("音效: 开启", "Sound: On")
			: UiLanguageText("音效: 静音", "Sound: Off"),
		UiLanguageText("语言: 中文", "Lang: English"),
		UiLanguageText("我的电脑", "My Computer"),
		UiLanguageText("磁盘空间映射", "Disk Map"),
		UiLanguageText("关于 Nindows 95", "About Nindows 95"),
		UiLanguageText("进入休眠", "Standby"),
		UiLanguageText("重新启动", "Restart")
	};

	LoadFont(0);
	s16 ry = menu_y + 3;
	s16 rx = menu_x + 2 + sidebar_w + 1;
	s16 rw = menu_w - sidebar_w - 5;

	for (u8 i = 0; i < UI_START_MENU_COUNT; i++) {
		if (i == 4 || i == 7) {
			/* 经典 3D 凹槽分隔线 */
			UiFillRect(buffer, rx + 2, ry + 1, rw - 4, 1, W95_DARK);
			UiFillRect(buffer, rx + 2, ry + 2, rw - 4, 1, W95_WHITE);
			ry += sep_h;
		}
		BOOL sel = (view->start_menu_row == i);
		if (sel) {
			UiFillRect(buffer, rx, ry, rw, item_h, W95_NAVY);
		}
		UiDrawStartMenuIcon(buffer, rx + 3, ry + 2, i, view->sound_enabled);
		UiDrawUtf8Colored(
			buffer, rx + 16, ry - 1, ALIGN_LEFT,
			labels[i],
			sel ? W95_WHITE : W95_BLACK,
			FALSE, 0
		);
		ry += item_h;
	}
}

/* ---------------- 经典 3D 灰窗口外壳 ---------------- */
static void UiDrawWindowFrame(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, const char *title, u8 title_bg) {
	UiDrawBevel(buffer, x, y, w, h, TRUE, W95_SILVER);
	/* 经典深海军蓝标题栏 */
	UiFillRect(buffer, x + 3, y + 3, w - 6, 14, title_bg);
	LoadFont(0);
	UiDrawUtf8Colored(buffer, x + 6, y + 2, ALIGN_LEFT, title, W95_WHITE, FALSE, 0);

	/* 右上角 3D 凸起灰关闭按钮 × */
	s16 bx = x + w - 16;
	s16 by = y + 5;
	UiDrawBevel(buffer, bx, by, 11, 10, TRUE, W95_SILVER);
	for (s16 d = 0; d < 5; d++) {
		UiDrawPixel(buffer, bx + 3 + d, by + 2 + d, W95_BLACK);
		UiDrawPixel(buffer, bx + 7 - d, by + 2 + d, W95_BLACK);
	}
}

static void UiDrawButton3D(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, const char *text, BOOL focused) {
	UiDrawBevel(buffer, x, y, w, h, TRUE, W95_SILVER);
	if (focused) {
		UiDrawDottedRect(buffer, x + 2, y + 2, w - 4, h - 4, W95_BLACK);
	}
	LoadFont(0);
	u16 unicode[32];
	u8 len = Utf8ToUnicode(text, unicode, 32);
	u16 tw = MeasureTextWidth(unicode, len, font);
	s16 tx = x + (w - (s16)tw) / 2;
	s16 ty = y + (h - 16) / 2 - 1;
	UiDrawStyledText(buffer, tx, ty, unicode, len, W95_BLACK, x + 2, x + w - 2, FALSE, 0);
}

static const char *UiNorModelText(const CartridgeProfile *cartridge) {
	if (cartridge == NULL) return UiLanguageText("未知", "Unknown");
	if (cartridge->flash_type == 1) return "6600M0U0BE";
	if (cartridge->flash_type == 2) return "MSP55 / S29GL512";
	if (cartridge->flash_type == 3) return "MSP54";
	if (cartridge->flash_type == 4) {
		const char *model = NorModelName(
			cartridge->nor_id, cartridge->nor_device_id2,
			cartridge->nor_device_id3, cartridge->nor_buffer_bytes
		);
		if (model != NULL) return model;
	}
	return UiLanguageText("未知", "Unknown");
}

static void UiDrawMyComputerWindow(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 wx = 18, wy = 14, ww = 204, wh = 114;
	UiDrawWindowFrame(buffer, wx, wy, ww, wh, UiLanguageText("我的电脑", "My Computer"), W95_NAVY);

	const CartridgeProfile *cart = view->cartridge;
	const char *backend = UiLanguageText("未知", "Unknown");
	const char *flash_name = UiNorModelText(cart);
	u32 cap_mb = 0;
	u32 sector_kb = 0;
	if (cart != NULL) {
		if (cart->backend == CART_BACKEND_WL) backend = "WaterLink WLMI";
		else if (cart->backend == CART_BACKEND_UNIVERSAL) backend = "Universal UMMF";
		else if (cart->backend == CART_BACKEND_AUSAR) backend = "Ausar USB";
		else if (cart->backend == CART_BACKEND_LEGACY) backend = "Legacy NOR";
		cap_mb = cart->device_capacity_bytes >> 20;
		sector_kb = cart->flash_sector_size >> 10;
	}

	/* 内部 3D 凹陷信息面板 */
	UiDrawThinSunken(buffer, wx + 6, wy + 22, ww - 12, 70, W95_WHITE);

	char line[64];
	LoadFont(0);
	sniprintf(line, sizeof(line), "%s: %s", UiLanguageText("后端", "Backend"), backend);
	UiDrawUtf8Colored(buffer, wx + 12, wy + 24, ALIGN_LEFT, line, W95_BLACK, FALSE, 0);

	sniprintf(line, sizeof(line), "%s: %s", UiLanguageText("芯片", "Chip"), flash_name);
	UiDrawUtf8Colored(buffer, wx + 12, wy + 37, ALIGN_LEFT, line, W95_BLACK, FALSE, 0);

	sniprintf(line, sizeof(line), "%s: %lu MB (%lu KB)", UiLanguageText("容量", "Size"), (unsigned long)cap_mb, (unsigned long)sector_kb);
	UiDrawUtf8Colored(buffer, wx + 12, wy + 50, ALIGN_LEFT, line, W95_BLACK, FALSE, 0);

	sniprintf(line, sizeof(line), "%s: %u  %s: %s",
		UiLanguageText("游戏", "Games"), (unsigned)view->roms_total,
		UiLanguageText("版本", "Build"), "Nindows 95");
	UiDrawUtf8Colored(buffer, wx + 12, wy + 63, ALIGN_LEFT, line, W95_BLACK, FALSE, 0);

	UiDrawUtf8Colored(
		buffer, wx + 12, wy + 76, ALIGN_LEFT,
		UiLanguageText("提示: 共享设置已与 NS 互通", "Note: Shared settings w/ NS"),
		W95_GRAY_TEXT, FALSE, 0
	);

	UiDrawButton3D(buffer, wx + (ww - 84) / 2, wy + wh - 21, 84, 17, UiLanguageText("B/START 关闭", "B/START Close"), TRUE);
}

u8 UiMapMaxScrollRow(u16 bucket_count) {
	if (bucket_count == 0) return 0;
	u8 total_rows = (u8)((bucket_count + 31) / 32);
	return total_rows > UI_MAP_VISIBLE_ROWS ? (u8)(total_rows - UI_MAP_VISIBLE_ROWS) : 0;
}

static void UiDrawStorageMapWindow(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 wx = 12, wy = 12, ww = 216, wh = 118;
	UiDrawWindowFrame(buffer, wx, wy, ww, wh, UiLanguageText("磁盘空间映射", "Disk Space Map"), W95_NAVY);

	u16 bucket_count = view->bucket_count;
	u16 used_count = 0;
	u16 sel_slot = (view->itemlist_offset / ITEM_CONFIG_SIZE) + view->selected_index;
	if (view->bucket_owners != NULL) {
		for (u16 i = 0; i < bucket_count; i++) {
			if (view->bucket_owners[i] != 0xFFFF) used_count++;
		}
	}

	char header[64];
	LoadFont(0);
	if (bucket_count == 0) {
		sniprintf(header, sizeof(header), "%s", UiLanguageText("当前卡带无桶映射信息", "No bucket map for this cart"));
	} else {
		sniprintf(
			header, sizeof(header),
			UiLanguageText("已用 %u/%u 桶 (%u MB)", "Used %u/%u (%u MB)"),
			(unsigned)used_count, (unsigned)bucket_count, (unsigned)(bucket_count * 4)
		);
	}
	UiDrawUtf8Colored(buffer, wx + 8, wy + 20, ALIGN_LEFT, header, W95_BLACK, FALSE, 0);

	/* 4×32 桶位图（3D 凹陷槽 + 右侧 3D 滚动条） */
	const s16 grid_x = wx + 8;
	const s16 grid_y = wy + 36;
	const s16 cell = 5;
	const s16 gap = 1;
	const s16 grid_w = 32 * (cell + gap) + 3;
	const s16 grid_h = UI_MAP_VISIBLE_ROWS * (cell + gap) + 3;
	UiDrawThinSunken(buffer, grid_x, grid_y, grid_w, grid_h, W95_WHITE);

	u8 max_scroll = UiMapMaxScrollRow(bucket_count);
	u8 scroll_row = view->map_scroll_row > max_scroll ? max_scroll : view->map_scroll_row;
	u16 total_rows = bucket_count > 0 ? (bucket_count + 31) / 32 : 1;

	for (u8 r = 0; r < UI_MAP_VISIBLE_ROWS; r++) {
		u16 abs_row = scroll_row + r;
		for (u8 c = 0; c < 32; c++) {
			u16 bi = abs_row * 32 + c;
			s16 cx = grid_x + 2 + c * (cell + gap);
			s16 cy = grid_y + 2 + r * (cell + gap);
			u8 color = W95_MAP_GRID;
			if (bi < bucket_count) {
				u16 owner = view->bucket_owners ? view->bucket_owners[bi] : 0xFFFF;
				if (owner == 0xFFFF) color = W95_MAP_FREE;
				else if (owner == sel_slot) color = W95_MAP_SEL;
				else color = W95_MAP_USED;
			}
			UiFillRect(buffer, cx, cy, cell, cell, color);
		}
	}

	/* 右侧经典 3D 灰色滚动条 */
	const s16 sb_x = grid_x + grid_w + 2;
	const s16 sb_y = grid_y;
	const s16 sb_w = 10;
	const s16 sb_h = grid_h;
	UiFillRect(buffer, sb_x, sb_y, sb_w, sb_h, W95_LIGHT);
	UiDrawBevel(buffer, sb_x, sb_y, sb_w, 8, TRUE, W95_SILVER);
	UiDrawBevel(buffer, sb_x, sb_y + sb_h - 8, sb_w, 8, TRUE, W95_SILVER);
	UiDrawPixel(buffer, sb_x + 4, sb_y + 3, W95_BLACK);
	UiFillRect(buffer, sb_x + 3, sb_y + 4, 3, 1, W95_BLACK);
	UiFillRect(buffer, sb_x + 3, sb_y + sb_h - 5, 3, 1, W95_BLACK);
	UiDrawPixel(buffer, sb_x + 4, sb_y + sb_h - 4, W95_BLACK);
	s16 track_h = sb_h - 16;
	if (track_h >= 4) {
		s16 thumb_h = total_rows <= UI_MAP_VISIBLE_ROWS ? track_h : (track_h * UI_MAP_VISIBLE_ROWS) / (s16)total_rows;
		if (thumb_h < 4) thumb_h = 4;
		s16 thumb_y = sb_y + 8;
		if (max_scroll > 0) {
			thumb_y += ((track_h - thumb_h) * scroll_row) / max_scroll;
		}
		UiDrawBevel(buffer, sb_x, thumb_y, sb_w, thumb_h, TRUE, W95_SILVER);
	}

	/* 行号范围与图例 */
	char range[48];
	u16 first_b = scroll_row * 32;
	u16 last_b = first_b + UI_MAP_VISIBLE_ROWS * 32;
	if (last_b > bucket_count) last_b = bucket_count;
	if (bucket_count > 0) {
		sniprintf(
			range, sizeof(range),
			UiLanguageText("显示桶 %u-%u  (每桶 4MB)", "Buckets %u-%u (4MB/blk)"),
			(unsigned)first_b, (unsigned)(last_b > 0 ? last_b - 1 : 0)
		);
		UiDrawUtf8Colored(buffer, wx + 8, wy + 68, ALIGN_LEFT, range, W95_GRAY_TEXT, FALSE, 0);
	}

	UiFillRect(buffer, wx + 8, wy + 84, 7, 7, W95_MAP_SEL);
	UiDrawOutline(buffer, wx + 8, wy + 84, 7, 7, W95_BLACK);
	UiDrawUtf8Colored(buffer, wx + 18, wy + 80, ALIGN_LEFT, UiLanguageText("当前游戏", "Selected"), W95_BLACK, FALSE, 0);

	UiFillRect(buffer, wx + 74, wy + 84, 7, 7, W95_MAP_USED);
	UiDrawOutline(buffer, wx + 74, wy + 84, 7, 7, W95_BLACK);
	UiDrawUtf8Colored(buffer, wx + 84, wy + 80, ALIGN_LEFT, UiLanguageText("已占用", "Used"), W95_BLACK, FALSE, 0);

	UiFillRect(buffer, wx + 132, wy + 84, 7, 7, W95_MAP_FREE);
	UiDrawOutline(buffer, wx + 132, wy + 84, 7, 7, W95_BLACK);
	UiDrawUtf8Colored(buffer, wx + 142, wy + 80, ALIGN_LEFT, UiLanguageText("空闲", "Free"), W95_BLACK, FALSE, 0);

	UiDrawButton3D(buffer, wx + (ww - 138) / 2, wy + wh - 21, 138, 17, UiLanguageText("上下滚动  B/START 关闭", "Up/Dn Scroll  B Close"), TRUE);
}

static void UiDrawAboutWindow(volatile u16 *buffer) {
	const s16 wx = 20, wy = 14, ww = 200, wh = 114;
	UiDrawWindowFrame(buffer, wx, wy, ww, wh, UiLanguageText("关于 Nindows 95", "About Nindows 95"), W95_NAVY);

	/* 顶部蓝青横幅 */
	UiFillRect(buffer, wx + 4, wy + 19, ww - 8, 28, W95_BANNER_DARK);
	UiFillRect(buffer, wx + 4, wy + 45, ww - 8, 2, W95_CYAN_HI);
	UiDrawMiniFlag(buffer, wx + 12, wy + 28);
	UiDrawBigText(buffer, wx + 28, wy + 27, "Nindows 95", W95_WHITE, 1, TRUE, W95_BLACK);

	LoadFont(0);
	UiDrawUtf8Colored(buffer, wx + 10, wy + 51, ALIGN_LEFT, "ChisLightyear GBA Multicart", W95_BLACK, FALSE, 0);
	UiDrawUtf8Colored(
		buffer, wx + 10, wy + 64, ALIGN_LEFT,
		UiLanguageText("致敬 1995 经典桌面与开机音乐", "Tribute to 1995 desktop & chime"),
		W95_GRAY_TEXT, FALSE, 0
	);
	UiDrawUtf8Colored(
		buffer, wx + 10, wy + 77, ALIGN_LEFT,
		UiLanguageText("A 启动  L/R 翻页  START 菜单", "A Run  L/R Page  START Menu"),
		W95_BLACK, FALSE, 0
	);

	UiDrawButton3D(buffer, wx + (ww - 72) / 2, wy + wh - 21, 72, 17, UiLanguageText("A/B 确定", "A/B OK"), TRUE);
}

static void UiDrawSleepWindow(volatile u16 *buffer) {
	const s16 wx = 28, wy = 34, ww = 184, wh = 76;
	UiDrawWindowFrame(buffer, wx, wy, ww, wh, UiLanguageText("进入休眠", "Standby"), W95_NAVY);

	UiFillCircle(buffer, wx + 22, wy + 36, 9, W95_YELLOW);
	UiFillCircle(buffer, wx + 26, wy + 33, 7, W95_SILVER);

	LoadFont(0);
	UiDrawUtf8Colored(
		buffer, wx + 38, wy + 24, ALIGN_LEFT,
		UiLanguageText("进入低功耗休眠模式?", "Enter low-power standby?"),
		W95_BLACK, FALSE, 0
	);
	UiDrawUtf8Colored(
		buffer, wx + 38, wy + 37, ALIGN_LEFT,
		UiLanguageText("按 START 键可唤醒。", "Press START to resume."),
		W95_GRAY_TEXT, FALSE, 0
	);

	UiDrawButton3D(buffer, wx + 26, wy + wh - 22, 60, 17, UiLanguageText("A 确定", "A OK"), TRUE);
	UiDrawButton3D(buffer, wx + 98, wy + wh - 22, 60, 17, UiLanguageText("B 取消", "B Cancel"), FALSE);
}

static void UiDrawLaunchingWindow(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 wx = 26, wy = 38, ww = 188, wh = 68;
	UiDrawWindowFrame(buffer, wx, wy, ww, wh, UiLanguageText("正在启动...", "Starting..."), W95_NAVY);

	UiDrawMiniFlag(buffer, wx + 14, wy + 30);
	LoadFont(0);
	UiDrawUtf8Colored(
		buffer, wx + 30, wy + 24, ALIGN_LEFT,
		UiLanguageText("正在加载所选游戏...", "Loading selected game..."),
		W95_BLACK, FALSE, 0
	);

	if (view->selected_item != NULL) {
		LoadFont(view->selected_item->font);
		u8 tlen = 0;
		u8 tmax = view->selected_item->title_length < 0x30 ? view->selected_item->title_length : 0x30;
		while (tlen < tmax && view->selected_item->title[tlen] != 0 && view->selected_item->title[tlen] != 0xFFFF) tlen++;
		UiDrawStyledText(buffer, wx + 30, wy + 38, view->selected_item->title, tlen, W95_BLUE_TEXT, wx + 30, wx + ww - 8, FALSE, 0);
	}
}

static void UiDrawErrorWindow(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 wx = 16, wy = 32, ww = 208, wh = 80;
	UiDrawWindowFrame(buffer, wx, wy, ww, wh, UiLanguageText("Nindows 95 错误", "Nindows 95 Error"), W95_RED);

	/* 经典红圆白叉错误图标 */
	UiFillCircle(buffer, wx + 22, wy + 38, 10, W95_RED);
	UiDrawPixel(buffer, wx + 18, wy + 34, W95_WHITE);
	for (s16 d = -4; d <= 4; d++) {
		UiFillRect(buffer, wx + 22 + d, wy + 38 + d, 2, 2, W95_WHITE);
		UiFillRect(buffer, wx + 22 - d, wy + 38 + d, 2, 2, W95_WHITE);
	}

	LoadFont(0);
	const char *msg = view->error_text ? view->error_text : UiLanguageText("启动失败", "Game launch failed");
	UiDrawUtf8Wrapped(buffer, wx + 38, wy + 25, ww - 48, 12, msg, W95_BLACK, 2);

	UiDrawButton3D(buffer, wx + (ww - 72) / 2, wy + wh - 22, 72, 17, UiLanguageText("A/B 确定", "A/B OK"), TRUE);
}

/* ---------------- 桌面主渲染入口 ---------------- */
IWRAM_CODE ARM_CODE void UiRenderDesktop(const UiDesktopView *view) {
	volatile u16 *buffer = UiBackBuffer();
	sPendingPaletteMode = 3;
	sBootPageDrawn[0] = FALSE;
	sBootPageDrawn[1] = FALSE;

	/* 经典 Windows 95 纯青绿桌面 #008080 */
	UiClear(buffer, W95_TEAL);

	if (view->roms_total > 0 && view->itemlist != NULL) {
		u16 page_start = (view->selected_index / UI_DESKTOP_PAGE_SIZE) * UI_DESKTOP_PAGE_SIZE;
		u16 page_count = view->roms_total - page_start;
		if (page_count > UI_DESKTOP_PAGE_SIZE) page_count = UI_DESKTOP_PAGE_SIZE;

		/* 重建当前页字形缓存（同页移动零 CMAP 扫描） */
		if (!sDeskLabelCache.valid ||
			sDeskLabelCache.itemlist_offset != view->itemlist_offset ||
			sDeskLabelCache.page_start != page_start ||
			sDeskLabelCache.roms_total != view->roms_total) {
			for (u16 i = 0; i < page_count; i++) {
				ItemConfig item;
				memcpy(&item, view->itemlist + view->itemlist_offset + (u32)(page_start + i) * ITEM_CONFIG_SIZE, sizeof(item));
				UiBuildDeskLabelEntry(&sDeskLabelCache.entries[i], &item);
			}
			sDeskLabelCache.itemlist_offset = view->itemlist_offset;
			sDeskLabelCache.page_start = page_start;
			sDeskLabelCache.roms_total = view->roms_total;
			sDeskLabelCache.valid = TRUE;
		}

		for (u16 i = 0; i < page_count; i++) {
			u16 abs_index = page_start + i;
			u16 entry_slot = (view->itemlist_offset / ITEM_CONFIG_SIZE) + abs_index;
			ItemConfig item;
			memcpy(&item, view->itemlist + view->itemlist_offset + (u32)abs_index * ITEM_CONFIG_SIZE, sizeof(item));
			s16 col = i % UI_DESKTOP_COLS;
			s16 row = i / UI_DESKTOP_COLS;
			s16 cell_x = DESK_ORIGIN_X + col * DESK_CELL_W;
			s16 cell_y = DESK_ORIGIN_Y + row * DESK_CELL_H;
			UiDrawDesktopIcon(
				buffer, cell_x, cell_y, abs_index, entry_slot,
				&item, &sDeskLabelCache.entries[i], abs_index == view->selected_index
			);
		}

		/* 在当前选中图标右下角绘制经典像素箭头光标（弹窗关闭时） */
		if (!view->start_menu_open && view->window == UI_WINDOW_NONE) {
			u16 rel = view->selected_index - page_start;
			s16 cx = DESK_ORIGIN_X + (rel % UI_DESKTOP_COLS) * DESK_CELL_W + DESK_ICON_OX + DESK_ICON_SIZE - 2;
			s16 cy = DESK_ORIGIN_Y + (rel / UI_DESKTOP_COLS) * DESK_CELL_H + DESK_ICON_OY + DESK_ICON_SIZE - 2;
			UiDrawCursorArrow(buffer, cx, cy);
		}
	}

	UiDrawTaskbar(buffer, view, view->selected_item);

	if (view->start_menu_open) {
		UiDrawStartMenu(buffer, view);
	}

	switch (view->window) {
	case UI_WINDOW_MY_COMPUTER:
		UiDrawMyComputerWindow(buffer, view);
		break;
	case UI_WINDOW_STORAGE_MAP:
		UiDrawStorageMapWindow(buffer, view);
		break;
	case UI_WINDOW_ABOUT:
		UiDrawAboutWindow(buffer);
		break;
	case UI_WINDOW_SLEEP:
		UiDrawSleepWindow(buffer);
		break;
	case UI_WINDOW_LAUNCHING:
		UiDrawLaunchingWindow(buffer, view);
		break;
	case UI_WINDOW_ERROR:
		UiDrawErrorWindow(buffer, view);
		break;
	default:
		break;
	}
}

