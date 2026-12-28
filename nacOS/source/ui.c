#include <gba.h>
#include <gba_compression.h>
#include <stdio.h>
#include <string.h>

#include "chd_cover.h"
#include "flash.h"
#include "font.h"
#include "nor_info.h"
#include "ui.h"

/* nacOS 专属签名（同时保留 flash.c 中的 UMMF 以兼容封面与合卡工具）。 */
__attribute__((used)) const char GbaNacOsSignature[] = "NACF";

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

/* ---------------- 封面协议常量（与 NS / XP / 95 菜单完全一致） ---------------- */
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

/* ---------------- 桌面 Aqua 调色板槽位（索引 1 锁定纯白，32..239 留给封面） ---------------- */
#define AQ_BLACK          0
#define AQ_WHITE          1   /* 锁定纯白 0x7FFF，保护封面白色像素 */
#define AQ_WAVE_0         2   /* 深海宝蓝 #1858A8 */
#define AQ_WAVE_1         3   /* 经典天蓝 #2470C8 */
#define AQ_WAVE_2         4   /* 中蓝     #3488DC */
#define AQ_WAVE_3         5   /* 亮冰蓝   #50A4EC */
#define AQ_WAVE_4         6   /* 丝带高光 #78C0F8 */
#define AQ_WAVE_5         7   /* 浅蓝晕   #A4D8FC */
#define AQ_BAR_LIGHT      8   /* 细条纹亮 #F4F6FA */
#define AQ_BAR_STRIPE     9   /* 细条纹暗 #E2E6EE */
#define AQ_BAR_BORDER     10  /* 底边阴影 #8890A0 */
#define AQ_BLUE_DEEP      11  /* Aqua 深边 #1860C8 */
#define AQ_BLUE_MID       12  /* Aqua 主蓝 #2878E0 */
#define AQ_BLUE_HI        13  /* Aqua 高光 #58A4F8 */
#define AQ_BLUE_GLOSS     14  /* Aqua 晶亮 #98D0FF */
#define AQ_TL_RED         15  /* 交通灯红 #E84C42 */
#define AQ_TL_RED_DK      16
#define AQ_TL_YELLOW      17  /* 交通灯黄 #F0B830 */
#define AQ_TL_YELLOW_DK   18
#define AQ_TL_GREEN       19  /* 交通灯绿 #50C048 */
#define AQ_TL_GREEN_DK    20
#define AQ_DOCK_BG        21  /* 玻璃 Dock #D8E8F8 */
#define AQ_DOCK_SHADE     22  /* Dock 底部 #B8D0EC */
#define AQ_DOCK_BORDER    23  /* Dock 边框 #7898C0 */
#define AQ_FINDER_BLUE    24  /* Finder 脸蓝 #3888E0 */
#define AQ_FINDER_LIGHT   25  /* Finder 亮蓝 #88C4F8 */
#define AQ_WIN_BG         26  /* 窗口底 #F0F2F6 */
#define AQ_WIN_STRIPE     27  /* 窗口纹 #E4E8F0 */
#define AQ_GRAY_TEXT      28  /* 次要灰字 #586070 */
#define AQ_BTN_GRAY       29  /* 普通按钮灰 #D8DCE4 */
#define AQ_CART_BODY      30  /* 晶亮白蓝卡带 #E8EFF8 */
#define AQ_SHADOW         31  /* 深蓝灰投影 #103868 */
#define AQ_TEXT_DARK      254 /* 深炭黑文字 #181A20 */
#define AQ_ALERT_RED      255 /* 静音叉/警报红 #D83028 */

/* ---------------- 经典 Mac 灰屏开机专用调色板 ---------------- */
#define BM_BG             0   /* 经典浅银灰 #C8C8CE */
#define BM_WHITE          1   /* 纯白 #FFFFFF */
#define BM_LOGO_DARK      2   /* 深石板灰 #4E5058 */
#define BM_LOGO_MID       3   /* 中灰高光 #727680 */
#define BM_BLACK          4   /* 纯黑 #000000 */
#define BM_TEXT_DARK      5   /* 标题炭黑 #282A30 */
#define BM_TEXT_SUB       6   /* 副标灰   #585C66 */
#define BM_AQUA_DARK      7   /* Aqua 蓝深 #1860C8 */
#define BM_AQUA_MID       8   /* Aqua 蓝主 #2C84E8 */
#define BM_AQUA_HI        9   /* Aqua 蓝亮 #64B4FC */
#define BM_AQUA_ICE       10  /* Aqua 冰白 #B8E0FF */
#define BM_TRACK_BG       11  /* 进度槽底 #DCE0E8 */
#define BM_TRACK_BORDER   12  /* 进度槽框 #808694 */
#define BM_TRACK_SHADOW   13  /* 进度槽内阴 #A8B0BE */

/* ---------------- 桌面布局几何常量（严格防重叠） ---------------- */
#define MENUBAR_H          14
#define DOCK_Y             140
#define DOCK_H             20
#define DESK_AREA_Y        MENUBAR_H
#define DESK_AREA_H        (DOCK_Y - MENUBAR_H) /* 126px */
#define AQUA_CACHE_WORDS   ((SCREEN_WIDTH * DESK_AREA_H) / sizeof(u32))

#define DESK_CELL_W        58
#define DESK_CELL_H        62
#define DESK_ORIGIN_X      4
#define DESK_ORIGIN_Y      15
#define DESK_ICON_SIZE     36
#define DESK_ICON_OX       11
#define DESK_ICON_OY       1
#define DESK_LABEL_Y       38
#define DESK_LABEL_W       54

#define DOCK_TITLE_X       30
#define DOCK_TITLE_W       154
#define DOCK_TITLE_VIEW    146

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
EWRAM_BSS static u32 sAquaCache[AQUA_CACHE_WORDS] ALIGN(4);
EWRAM_BSS static DeskLabelCache sDeskLabelCache;
static BOOL sAquaCacheReady;
static BOOL sBootPageDrawn[2];
static u32 sCoverCacheStamp;
static const u8 *sCoverPack;
static CoverPackHeader sCoverHeader;
static u32 sCoverPackSize;
static BOOL sCoverUsesEntrySlots;
static BOOL sAusarCovers;
static u8 sActivePaletteMode;  /* 0=未设, 1=boot, 3=desktop */
static u8 sPendingPaletteMode; /* 延迟到 VBlank 期间随 UiPresent 原子切换 */

/* 封面 56 -> 36 最近邻采样表，零除法极速缩放。 */
static const u8 sScale56To36[DESK_ICON_SIZE] = {
	0, 2, 3, 5, 6, 8, 9, 11, 12, 14, 15, 17, 19, 20, 22, 23, 25, 26,
	28, 29, 31, 32, 34, 36, 37, 39, 40, 42, 43, 45, 46, 48, 49, 51, 53, 55
};

/* ---------------- 经典 Mac 黑底白边像素箭头指针（10×14） ---------------- */
static const char *const sMacCursor[14] = {
	"W.........",
	"WW........",
	"WBW.......",
	"WBBW......",
	"WBBBW.....",
	"WBBBBW....",
	"WBBBBBW...",
	"WBBBBBBW..",
	"WBBBBBBBW.",
	"WBBBWWWWW.",
	"WBWWBW....",
	"WW.WBBW...",
	"W..WBBW...",
	"....WW...."
};

/* ---------------- 经典咬口小苹果/卡带徽标位图（10×11，菜单栏用） ---------------- */
static const char *const sMiniApple[11] = {
	".....XX...",
	"....XX....",
	"..XXX.XX..",
	".XXXXXXX..",
	"XXXXXXX...",
	"XXXXXXX...",
	"XXXXXXX...",
	".XXXXXXX..",
	".XXXXXXXX.",
	"..XXXXXX..",
	"...XX.XX.."
};

/* ---------------- 开机大号咬口苹果/卡带徽标（24×26） ---------------- */
static const char *const sBigApple[26] = {
	".............XXXX.......",
	"............XXXXX.......",
	"...........XXXXX........",
	"...........XXXX.........",
	"...........XX...........",
	"....XXXXXX...XXXXXX.....",
	"..XXXXXXXXXXXXXXXXXX....",
	".XXXXXXXXXXXXXXXXXXXX...",
	".XXXXXXXXXXXXXXXXXXX....",
	"XXXXXXXXXXXXXXXXXXX.....",
	"XXXXXXXXXXXXXXXXXX......",
	"XXXXXXXXXXXXXXXXXX......",
	"XXXXXXXXXXXXXXXXXX......",
	"XXXXXXXXXXXXXXXXXX......",
	"XXXXXXXXXXXXXXXXXX......",
	"XXXXXXXXXXXXXXXXXXX.....",
	"XXXXXXXXXXXXXXXXXXXX....",
	".XXXXXXXXXXXXXXXXXXXX...",
	".XXXXXXXXXXXXXXXXXXXXX..",
	".XXXXXXXXXXXXXXXXXXXXX..",
	"..XXXXXXXXXXXXXXXXXXX...",
	"..XXXXXXXXXXXXXXXXXX....",
	"...XXXXXXXXXXXXXXXX.....",
	"....XXXXXXXXXXXXXX......",
	".....XXXXX..XXXXX.......",
	"......XXX....XXX........"
};

/* ---------------- 粗体像素徽标字模（高 12px） ---------------- */
typedef struct BigGlyph_ {
	char ch;
	u8 width;
	const u16 rows[12];
} BigGlyph;

static const BigGlyph sLogoGlyphs[] = {
	{ 'n', 7, { 0x000, 0x000, 0x000, 0x06E, 0x07F, 0x063, 0x063, 0x063, 0x063, 0x063, 0x063, 0x063 } },
	{ 'a', 7, { 0x000, 0x000, 0x000, 0x03E, 0x07F, 0x003, 0x03F, 0x07F, 0x063, 0x063, 0x07F, 0x03F } },
	{ 'c', 7, { 0x000, 0x000, 0x000, 0x03E, 0x07F, 0x063, 0x060, 0x060, 0x060, 0x063, 0x07F, 0x03E } },
	{ 'O', 8, { 0x03C, 0x07E, 0x0E7, 0x0C3, 0x0C3, 0x0C3, 0x0C3, 0x0C3, 0x0C3, 0x0E7, 0x07E, 0x03C } },
	{ 'S', 7, { 0x03E, 0x07F, 0x063, 0x060, 0x07E, 0x03F, 0x003, 0x003, 0x063, 0x063, 0x07F, 0x03E } },
	{ 'X', 8, { 0x0C3, 0x0C3, 0x066, 0x066, 0x03C, 0x018, 0x018, 0x03C, 0x066, 0x066, 0x0C3, 0x0C3 } },
	{ ' ', 4, { 0 } }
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

static void UiFillRoundRect(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, u8 fill, u8 border) {
	if (w < 4 || h < 4) return;
	UiFillRect(buffer, x + 1, y, w - 2, h, fill);
	UiFillRect(buffer, x, y + 1, w, h - 2, fill);
	UiFillRect(buffer, x + 1, y, w - 2, 1, border);
	UiFillRect(buffer, x + 1, y + h - 1, w - 2, 1, border);
	UiFillRect(buffer, x, y + 1, 1, h - 2, border);
	UiFillRect(buffer, x + w - 1, y + 1, 1, h - 2, border);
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

static void UiDrawMiniApple(volatile u16 *buffer, s16 x, s16 y, u8 color) {
	for (s16 r = 0; r < 11; r++) {
		for (s16 c = 0; c < 10; c++) {
			if (sMiniApple[r][c] == 'X') UiDrawPixel(buffer, x + c, y + r, color);
		}
	}
}

static void UiDrawBigApple(volatile u16 *buffer, s16 x, s16 y, u8 body, u8 hi, u8 scale) {
	(void)hi;
	for (s16 r = 0; r < 26; r++) {
		for (s16 c = 0; c < 24; c++) {
			if (sBigApple[r][c] == 'X') {
				UiFillRect(buffer, x + c * scale, y + r * scale, scale, scale, body);
			}
		}
	}
}

/* ---------------- 调色板切换 ---------------- */
static void UiApplyBootPalette(void) {
	if (sActivePaletteMode == 1) return;
	sActivePaletteMode = 1;
	BG_PALETTE[BM_BG] = RGB555(0xC8, 0xC8, 0xCE);
	BG_PALETTE[BM_WHITE] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[BM_LOGO_DARK] = RGB555(0x4E, 0x50, 0x58);
	BG_PALETTE[BM_LOGO_MID] = RGB555(0x72, 0x76, 0x80);
	BG_PALETTE[BM_BLACK] = RGB555(0x00, 0x00, 0x00);
	BG_PALETTE[BM_TEXT_DARK] = RGB555(0x28, 0x2A, 0x30);
	BG_PALETTE[BM_TEXT_SUB] = RGB555(0x58, 0x5C, 0x66);
	BG_PALETTE[BM_AQUA_DARK] = RGB555(0x18, 0x60, 0xC8);
	BG_PALETTE[BM_AQUA_MID] = RGB555(0x2C, 0x84, 0xE8);
	BG_PALETTE[BM_AQUA_HI] = RGB555(0x64, 0xB4, 0xFC);
	BG_PALETTE[BM_AQUA_ICE] = RGB555(0xB8, 0xE0, 0xFF);
	BG_PALETTE[BM_TRACK_BG] = RGB555(0xDC, 0xE0, 0xE8);
	BG_PALETTE[BM_TRACK_BORDER] = RGB555(0x80, 0x86, 0x94);
	BG_PALETTE[BM_TRACK_SHADOW] = RGB555(0xA8, 0xB0, 0xBE);
	BG_PALETTE[254] = RGB555(0x28, 0x2A, 0x30);
}

static void UiApplyDesktopPalette(void) {
	if (sActivePaletteMode == 3) return;
	sActivePaletteMode = 3;
	BG_PALETTE[AQ_BLACK] = RGB555(0x00, 0x00, 0x00);
	BG_PALETTE[AQ_WHITE] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[AQ_WAVE_0] = RGB555(0x18, 0x58, 0xA8);
	BG_PALETTE[AQ_WAVE_1] = RGB555(0x24, 0x70, 0xC8);
	BG_PALETTE[AQ_WAVE_2] = RGB555(0x34, 0x88, 0xDC);
	BG_PALETTE[AQ_WAVE_3] = RGB555(0x50, 0xA4, 0xEC);
	BG_PALETTE[AQ_WAVE_4] = RGB555(0x78, 0xC0, 0xF8);
	BG_PALETTE[AQ_WAVE_5] = RGB555(0xA4, 0xD8, 0xFC);
	BG_PALETTE[AQ_BAR_LIGHT] = RGB555(0xF4, 0xF6, 0xFA);
	BG_PALETTE[AQ_BAR_STRIPE] = RGB555(0xE2, 0xE6, 0xEE);
	BG_PALETTE[AQ_BAR_BORDER] = RGB555(0x88, 0x90, 0xA0);
	BG_PALETTE[AQ_BLUE_DEEP] = RGB555(0x18, 0x60, 0xC8);
	BG_PALETTE[AQ_BLUE_MID] = RGB555(0x28, 0x78, 0xE0);
	BG_PALETTE[AQ_BLUE_HI] = RGB555(0x58, 0xA4, 0xF8);
	BG_PALETTE[AQ_BLUE_GLOSS] = RGB555(0x98, 0xD0, 0xFF);
	BG_PALETTE[AQ_TL_RED] = RGB555(0xE8, 0x4C, 0x42);
	BG_PALETTE[AQ_TL_RED_DK] = RGB555(0xB8, 0x28, 0x20);
	BG_PALETTE[AQ_TL_YELLOW] = RGB555(0xF0, 0xB8, 0x30);
	BG_PALETTE[AQ_TL_YELLOW_DK] = RGB555(0xC0, 0x88, 0x10);
	BG_PALETTE[AQ_TL_GREEN] = RGB555(0x50, 0xC0, 0x48);
	BG_PALETTE[AQ_TL_GREEN_DK] = RGB555(0x28, 0x8C, 0x20);
	BG_PALETTE[AQ_DOCK_BG] = RGB555(0xD8, 0xE8, 0xF8);
	BG_PALETTE[AQ_DOCK_SHADE] = RGB555(0xB8, 0xD0, 0xEC);
	BG_PALETTE[AQ_DOCK_BORDER] = RGB555(0x78, 0x98, 0xC0);
	BG_PALETTE[AQ_FINDER_BLUE] = RGB555(0x38, 0x88, 0xE0);
	BG_PALETTE[AQ_FINDER_LIGHT] = RGB555(0x88, 0xC4, 0xF8);
	BG_PALETTE[AQ_WIN_BG] = RGB555(0xF0, 0xF2, 0xF6);
	BG_PALETTE[AQ_WIN_STRIPE] = RGB555(0xE4, 0xE8, 0xF0);
	BG_PALETTE[AQ_GRAY_TEXT] = RGB555(0x58, 0x60, 0x70);
	BG_PALETTE[AQ_BTN_GRAY] = RGB555(0xD8, 0xDC, 0xE4);
	BG_PALETTE[AQ_CART_BODY] = RGB555(0xE8, 0xEF, 0xF8);
	BG_PALETTE[AQ_SHADOW] = RGB555(0x10, 0x38, 0x68);

	for (u8 i = 240; i <= 244; i++) BG_PALETTE[i] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[250] = RGB555(0x60, 0x64, 0x70);
	BG_PALETTE[251] = RGB555(0x48, 0x4C, 0x58);
	BG_PALETTE[252] = RGB555(0x30, 0x34, 0x40);
	BG_PALETTE[253] = RGB555(0x20, 0x24, 0x2E);
	BG_PALETTE[AQ_TEXT_DARK] = RGB555(0x18, 0x1A, 0x20);
	BG_PALETTE[AQ_ALERT_RED] = RGB555(0xD8, 0x30, 0x28);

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

/* ---------------- 预渲染经典 Aqua 蓝波丝绸壁纸（预计算列查表，零内层除法极速启动） ---------------- */
static void UiBuildAquaWallpaper(volatile u16 *buffer) {
	s16 curve1[SCREEN_WIDTH];
	s16 curve2[SCREEN_WIDTH];
	s16 tilt1[SCREEN_WIDTH];
	s16 tilt2[SCREEN_WIDTH];
	for (s16 x = 0; x < SCREEN_WIDTH; x++) {
		s16 dx = x - 120;
		s16 dx2 = x - 60;
		curve1[x] = (dx * dx) >> 8;
		curve2[x] = (dx2 * dx2) >> 9;
		tilt1[x] = (x * 13) >> 7;
		tilt2[x] = (x * 11) >> 7;
	}
	for (s16 y = 0; y < DESK_AREA_H; y++) {
		s16 y_base = (y * 54) / DESK_AREA_H;
		if (y < 24) y_base -= (24 - y) / 3;
		s16 y1 = y - 34;
		s16 y2 = y - 78;
		volatile u16 *dst = buffer + y * (SCREEN_WIDTH / 2);
		for (s16 x = 0; x < SCREEN_WIDTH; x += 2) {
			u8 p[2];
			for (u8 k = 0; k < 2; k++) {
				s16 px = x + k;
				s16 t1 = y1 + curve1[px] - tilt1[px];
				s16 d1 = t1 < 0 ? -t1 : t1;
				s16 t2 = y2 - curve2[px] + tilt2[px];
				s16 d2 = t2 < 0 ? -t2 : t2;
				s16 v = y_base;
				if (d1 < 34) v -= (34 - d1) >> 1;
				if (d2 < 30) v -= (30 - d2) >> 1;

				if (v < 4) p[k] = AQ_WAVE_5;
				else if (v < 14) p[k] = AQ_WAVE_4;
				else if (v < 26) p[k] = AQ_WAVE_3;
				else if (v < 39) p[k] = AQ_WAVE_2;
				else if (v < 52) p[k] = AQ_WAVE_1;
				else p[k] = AQ_WAVE_0;
			}
			*dst++ = p[0] | ((u16)p[1] << 8);
		}
	}
}

IWRAM_CODE ARM_CODE static void UiDrawAquaWallpaper(volatile u16 *buffer) {
	if (sAquaCacheReady) {
		CpuFastSet(sAquaCache, (void *)(buffer + (DESK_AREA_Y * SCREEN_WIDTH) / 2), COPY32 | AQUA_CACHE_WORDS);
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

IWRAM_CODE ARM_CODE static void UiBlitCover36(volatile u16 *buffer, s16 x, s16 y, const u8 *pixels) {
	for (u8 dy = 0; dy < DESK_ICON_SIZE; dy++) {
		const u8 *src_row = pixels + (u32)sScale56To36[dy] * UI_COVER_SRC_SIZE;
		volatile u16 *dst = buffer + ((y + dy) * SCREEN_WIDTH + x) / 2;
		for (u8 dx = 0; dx < DESK_ICON_SIZE; dx += 2) {
			u8 p0 = src_row[sScale56To36[dx]];
			u8 p1 = src_row[sScale56To36[dx + 1]];
			*dst++ = p0 | ((u16)p1 << 8);
		}
	}
}

void UiInitialize(void) {
	__asm__ volatile("" : : "r"(GbaNacOsSignature));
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
	sAquaCacheReady = FALSE;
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

	/* 预渲染 Aqua 经典蓝波壁纸到 EWRAM 缓存 */
	UiBuildAquaWallpaper(UI_PAGE_0);
	CpuFastSet((void *)UI_PAGE_0, sAquaCache, COPY32 | AQUA_CACHE_WORDS);
	sAquaCacheReady = TRUE;

	UiApplyBootPalette();
	UiClear(UI_PAGE_0, BM_BG);
	UiClear(UI_PAGE_1, BM_BG);
}

void UiTitleScrollInitialize(UiTitleScroll *scroll) {
	scroll->frame = 0;
	scroll->offset = 0;
}

BOOL UiTitleScrollAdvance(UiTitleScroll *scroll, const ItemConfig *item) {
	LoadFont(item->font);
	u16 title_width = MeasureTextWidth(item->title, item->title_length, font);
	if (title_width <= DOCK_TITLE_VIEW) return FALSE;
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

/* ---------------- 阶段一：经典 Mac OS X 灰屏开机画面 + Aqua 斜纹滚动条 ---------------- */
void UiRenderBootScreen(u16 frame) {
	const s16 bar_x = 62, bar_y = 122, bar_w = 116, bar_h = 10;
	volatile u16 *buffer = UiBackBuffer();
	u8 page_idx = (buffer == UI_PAGE_1) ? 1 : 0;

	if (frame == 0) {
		sBootPageDrawn[0] = FALSE;
		sBootPageDrawn[1] = FALSE;
		sPendingPaletteMode = 1;
	}

	if (!sBootPageDrawn[page_idx]) {
		UiClear(buffer, BM_BG);

		/* 经典居中深灰咬口苹果/卡带徽标 */
		UiDrawBigApple(buffer, (SCREEN_WIDTH - 48) / 2, 16, BM_LOGO_DARK, BM_LOGO_MID, 2);

		/* nacOS X 徽标（X 为经典 Aqua 宝石蓝） */
		s16 w_mac = UiMeasureBigText("nacOS", 2);
		s16 w_x = UiMeasureBigText("X", 2);
		s16 total_w = w_mac + 6 + w_x;
		s16 lx = (SCREEN_WIDTH - total_w) / 2;
		UiDrawBigText(buffer, lx, 74, "nacOS", BM_TEXT_DARK, 2, TRUE, BM_WHITE);
		UiDrawBigText(buffer, lx + w_mac + 6, 74, "X", BM_AQUA_MID, 2, TRUE, BM_AQUA_DARK);

		LoadFont(0);
		UiDrawUtf8Colored(
			buffer, 0, 104, ALIGN_CENTER,
			UiLanguageText("正在启动 nacOS...", "Starting nacOS..."),
			BM_TEXT_SUB, FALSE, BM_BG
		);

		/* Aqua 胶囊进度条外框 */
		UiFillRoundRect(buffer, bar_x, bar_y, bar_w, bar_h, BM_TRACK_BG, BM_TRACK_BORDER);
		UiFillRect(buffer, bar_x + 2, bar_y + 1, bar_w - 4, 1, BM_TRACK_SHADOW);

		UiDrawUtf8Colored(buffer, 0, 142, ALIGN_CENTER, "ChisLightyear", BM_TEXT_SUB, FALSE, BM_BG);
		sBootPageDrawn[page_idx] = TRUE;
	}

	/* 局部重绘经典 Aqua 45° 蓝白斜纹流动进度条 */
	s16 shift = (s16)(frame * 2);
	for (s16 r = 1; r < bar_h - 1; r++) {
		s16 y = bar_y + r;
		for (s16 c = 2; c < bar_w - 2; c++) {
			s16 x = bar_x + c;
			s16 phase = (c + r - shift) & 15;
			u8 clr;
			if (r == 1 || r == 2) {
				clr = phase < 8 ? BM_AQUA_HI : BM_WHITE;
			} else if (r >= bar_h - 3) {
				clr = phase < 8 ? BM_AQUA_DARK : BM_AQUA_ICE;
			} else {
				clr = phase < 8 ? BM_AQUA_MID : BM_AQUA_ICE;
			}
			UiDrawPixel(buffer, x, y, clr);
		}
	}
}

/* ---------------- 桌面图标与标签 ---------------- */
static void UiDrawMacCartIcon(volatile u16 *buffer, s16 x, s16 y, u16 item_index) {
	static const u8 accent_tbl[3] = { AQ_BLUE_MID, AQ_TL_RED, AQ_TL_GREEN };
	u8 accent = accent_tbl[item_index % 3];
	/* 柔和投影 */
	UiFillRect(buffer, x + 4, y + 4, 30, 30, AQ_SHADOW);
	/* 晶亮白蓝圆角卡带机身 */
	UiFillRoundRect(buffer, x + 2, y + 2, 32, 31, AQ_CART_BODY, AQ_BLUE_DEEP);
	UiFillRect(buffer, x + 4, y + 3, 28, 3, AQ_WHITE);
	UiFillRect(buffer, x + 6, y + 8, 24, 16, accent);
	UiFillRect(buffer, x + 6, y + 8, 24, 3, AQ_BLUE_GLOSS);
	UiDrawOutline(buffer, x + 6, y + 8, 24, 16, AQ_BLUE_DEEP);
	UiFillRect(buffer, x + 9, y + 14, 18, 5, AQ_WHITE);
	UiFillRect(buffer, x + 11, y + 16, 14, 1, accent);
	/* 底部握槽 */
	UiFillRect(buffer, x + 8, y + 27, 20, 3, AQ_BAR_BORDER);
}

static void UiDrawCursorArrow(volatile u16 *buffer, s16 x, s16 y) {
	for (s16 r = 0; r < 14; r++) {
		const char *row = sMacCursor[r];
		for (s16 c = 0; c < 10; c++) {
			if (row[c] == 'B') UiDrawPixel(buffer, x + c, y + r, AQ_BLACK);
			else if (row[c] == 'W') UiDrawPixel(buffer, x + c, y + r, AQ_WHITE);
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
	u8 row_h = fh > 10 ? 10 : fh;
	s16 label_y = cell_y + DESK_LABEL_Y;
	if (selected && entry->line_count > 0) {
		s16 max_w = 0;
		for (u8 i = 0; i < entry->line_count; i++) {
			if ((s16)entry->widths[i] > max_w) max_w = (s16)entry->widths[i];
		}
		s16 box_w = max_w + 6;
		if (box_w > DESK_LABEL_W) box_w = DESK_LABEL_W;
		s16 box_x = cell_x + (DESK_CELL_W - box_w) / 2;
		s16 box_y = label_y + 2;
		s16 box_h = entry->line_count * row_h + 3;
		if (box_y + box_h > DOCK_Y - 1) box_h = DOCK_Y - 1 - box_y;
		/* 经典 Aqua 宝石蓝圆角胶囊标签底 */
		UiFillRoundRect(buffer, box_x, box_y, box_w, box_h, AQ_BLUE_MID, AQ_BLUE_DEEP);
	}

	for (u8 i = 0; i < entry->line_count; i++) {
		s16 tx = cell_x + (DESK_CELL_W - (s16)entry->widths[i]) / 2;
		s16 ty = label_y + i * row_h;
		if (ty + 8 >= DOCK_Y) break;
		DrawGlyphRunClipped(
			tx, (u8)ty,
			entry->glyph_indices[i], entry->glyph_x[i], entry->counts[i],
			font, buffer, cell_x, cell_x + DESK_CELL_W,
			AQ_WHITE, !selected, AQ_SHADOW
		);
	}
}

IWRAM_CODE ARM_CODE static void UiDrawDesktopIcon(volatile u16 *buffer, s16 cell_x, s16 cell_y, u16 item_index, u16 entry_slot, const ItemConfig *item, const DeskLabelCacheEntry *label, BOOL selected) {
	s16 ix = cell_x + DESK_ICON_OX;
	s16 iy = cell_y + DESK_ICON_OY;

	if (selected) {
		UiFillRoundRect(buffer, ix - 2, iy - 1, DESK_ICON_SIZE + 4, DESK_ICON_SIZE + 2, AQ_SHADOW, AQ_BLUE_GLOSS);
	}

	const u8 *cover = UiGetItemCover(item, entry_slot);
	if (cover != NULL) {
		UiFillRect(buffer, ix + 2, iy + 2, DESK_ICON_SIZE, DESK_ICON_SIZE, AQ_SHADOW);
		UiBlitCover36(buffer, ix, iy, cover);
		UiDrawOutline(buffer, ix - 1, iy - 1, DESK_ICON_SIZE + 2, DESK_ICON_SIZE + 2, selected ? AQ_WHITE : AQ_BLUE_DEEP);
	} else {
		UiDrawMacCartIcon(buffer, ix, iy, item_index);
	}

	UiDrawDesktopLabel(buffer, cell_x, cell_y, label, selected);
}

/* ---------------- 顶部细条纹菜单栏 ---------------- */
static void UiDrawSpeakerIcon(volatile u16 *buffer, s16 x, s16 y, BOOL enabled) {
	UiFillRect(buffer, x, y + 2, 2, 4, AQ_TEXT_DARK);
	UiFillRect(buffer, x + 2, y + 1, 2, 6, AQ_TEXT_DARK);
	UiFillRect(buffer, x + 4, y, 1, 8, AQ_TEXT_DARK);
	if (enabled) {
		UiDrawPixel(buffer, x + 6, y + 2, AQ_BLUE_DEEP);
		UiDrawPixel(buffer, x + 7, y + 3, AQ_BLUE_DEEP);
		UiDrawPixel(buffer, x + 7, y + 4, AQ_BLUE_DEEP);
		UiDrawPixel(buffer, x + 6, y + 5, AQ_BLUE_DEEP);
	} else {
		for (s16 d = 0; d < 5; d++) {
			UiDrawPixel(buffer, x + 5 + d, y + 2 + d, AQ_ALERT_RED);
			UiDrawPixel(buffer, x + 9 - d, y + 2 + d, AQ_ALERT_RED);
		}
	}
}

static void UiDrawMenuBar(volatile u16 *buffer, const UiDesktopView *view) {
	/* Pinstripe 银白隔行细纹菜单栏 */
	for (s16 y = 0; y < MENUBAR_H - 1; y++) {
		UiFillRect(buffer, 0, y, SCREEN_WIDTH, 1, (y & 1) ? AQ_BAR_STRIPE : AQ_BAR_LIGHT);
	}
	UiFillRect(buffer, 0, MENUBAR_H - 1, SCREEN_WIDTH, 1, AQ_BAR_BORDER);

	/* 左侧苹果/卡带徽标（菜单打开时反白铺 Aqua 蓝底） */
	if (view->apple_menu_open) {
		UiFillRect(buffer, 2, 0, 18, MENUBAR_H - 1, AQ_BLUE_MID);
		UiDrawMiniApple(buffer, 6, 1, AQ_WHITE);
	} else {
		UiDrawMiniApple(buffer, 6, 1, AQ_TEXT_DARK);
	}

	LoadFont(0);
	/* 注意：DrawTextColoredClipped 接收 u8 y，传 -1 会回绕至 255 导致文字消失。 */
	UiDrawUtf8Colored(buffer, 23, 0, ALIGN_LEFT, UiLanguageText("访达", "Finder"), AQ_TEXT_DARK, FALSE, 0);

	/* 右侧状态区：小喇叭 + 状态灯 + 序号（留足 105/105 空间零重叠） */
	char counter[16];
	if (view->roms_total > 0) {
		sniprintf(counter, sizeof(counter), "%02u/%02u", (unsigned)(view->selected_index + 1), (unsigned)view->roms_total);
	} else {
		sniprintf(counter, sizeof(counter), "00/00");
	}
	u16 cw = MeasureTextWidth((const u16[]){ '0','0','0','/','0','0','0' }, 7, font);
	s16 right_anchor = SCREEN_WIDTH - 4 - (s16)cw;
	UiDrawSpeakerIcon(buffer, right_anchor - 19, 3, view->sound_enabled);
	u8 dot_c = view->status_tone == UI_STATUS_ERROR ? AQ_TL_RED
		: (view->status_tone == UI_STATUS_BUSY ? AQ_TL_YELLOW : AQ_TL_GREEN);
	UiFillRect(buffer, right_anchor - 7, 5, 4, 4, dot_c);
	UiDrawOutline(buffer, right_anchor - 7, 5, 4, 4, AQ_BAR_BORDER);
	UiDrawUtf8Colored(buffer, 4, 0, ALIGN_RIGHT, counter, AQ_TEXT_DARK, FALSE, 0);
}

/* ---------------- 底部磨砂玻璃 Dock ---------------- */
static void UiDrawFinderFace(volatile u16 *buffer, s16 x, s16 y) {
	/* 经典 Finder 双色蓝微笑方脸（12×12） */
	UiFillRoundRect(buffer, x, y, 12, 12, AQ_FINDER_LIGHT, AQ_BLUE_DEEP);
	UiFillRect(buffer, x + 6, y + 1, 5, 10, AQ_FINDER_BLUE);
	/* 眼睛 */
	UiFillRect(buffer, x + 3, y + 3, 1, 2, AQ_TEXT_DARK);
	UiFillRect(buffer, x + 8, y + 3, 1, 2, AQ_TEXT_DARK);
	/* 鼻梁与微笑 */
	UiFillRect(buffer, x + 5, y + 3, 1, 4, AQ_TEXT_DARK);
	UiDrawPixel(buffer, x + 6, y + 6, AQ_TEXT_DARK);
	UiDrawPixel(buffer, x + 3, y + 8, AQ_TEXT_DARK);
	UiFillRect(buffer, x + 4, y + 9, 4, 1, AQ_TEXT_DARK);
	UiDrawPixel(buffer, x + 8, y + 8, AQ_TEXT_DARK);
}

static void UiDrawDockIndicator(volatile u16 *buffer, s16 cx, s16 y) {
	UiFillRect(buffer, cx - 1, y, 3, 1, AQ_BLUE_DEEP);
	UiDrawPixel(buffer, cx, y - 1, AQ_BLUE_DEEP);
}

static void UiDrawDock(volatile u16 *buffer, const UiDesktopView *view, const ItemConfig *selected_item) {
	/* Dock 下方露出的 Aqua 底蓝条 */
	UiFillRect(buffer, 0, DOCK_Y, SCREEN_WIDTH, DOCK_H, AQ_WAVE_0);

	/* 浮起圆角磨砂玻璃托盘 */
	UiFillRoundRect(buffer, 6, DOCK_Y + 1, SCREEN_WIDTH - 12, 18, AQ_DOCK_BG, AQ_DOCK_BORDER);
	UiFillRect(buffer, 8, DOCK_Y + 2, SCREEN_WIDTH - 16, 1, AQ_WHITE);
	UiFillRect(buffer, 8, DOCK_Y + 13, SCREEN_WIDTH - 16, 5, AQ_DOCK_SHADE);

	/* 左侧 Finder 图标 + 指示三角 + 分隔竖线 */
	UiDrawFinderFace(buffer, 12, DOCK_Y + 3);
	UiDrawDockIndicator(buffer, 17, DOCK_Y + 17);
	UiFillRect(buffer, 27, DOCK_Y + 3, 1, 14, AQ_DOCK_BORDER);

	/* 中部晶透标题胶囊 */
	UiFillRoundRect(buffer, DOCK_TITLE_X, DOCK_Y + 3, DOCK_TITLE_W, 13, AQ_BAR_LIGHT, AQ_DOCK_BORDER);
	if (selected_item != NULL && view->roms_total > 0) {
		LoadFont(selected_item->font);
		s16 clip_l = DOCK_TITLE_X + 4;
		s16 clip_r = DOCK_TITLE_X + DOCK_TITLE_W - 4;
		u8 tlen = 0;
		u8 tmax = selected_item->title_length < 0x30 ? selected_item->title_length : 0x30;
		while (tlen < tmax && selected_item->title[tlen] != 0 && selected_item->title[tlen] != 0xFFFF) tlen++;
		u16 tw = MeasureTextWidth(selected_item->title, tlen, font);
		if (tw <= DOCK_TITLE_VIEW) {
			UiDrawStyledText(buffer, clip_l, DOCK_Y + 1, selected_item->title, tlen, AQ_TEXT_DARK, clip_l, clip_r, FALSE, 0);
		} else {
			u16 offset = view->title_scroll ? view->title_scroll->offset : 0;
			u16 cycle = tw + TITLE_SCROLL_GAP;
			s16 x1 = clip_l - (s16)offset;
			s16 x2 = x1 + (s16)cycle;
			UiDrawStyledText(buffer, x1, DOCK_Y + 1, selected_item->title, tlen, AQ_TEXT_DARK, clip_l, clip_r, FALSE, 0);
			if (x2 < clip_r) {
				UiDrawStyledText(buffer, x2, DOCK_Y + 1, selected_item->title, tlen, AQ_TEXT_DARK, clip_l, clip_r, FALSE, 0);
			}
		}
	} else {
		LoadFont(0);
		s16 clip_l = DOCK_TITLE_X + 4;
		s16 clip_r = DOCK_TITLE_X + DOCK_TITLE_W - 4;
		if (view->status_text != NULL && view->status_length > 0) {
			UiDrawStyledText(
				buffer, clip_l, DOCK_Y + 1,
				view->status_text, view->status_length,
				view->status_tone == UI_STATUS_ERROR ? AQ_ALERT_RED : AQ_TEXT_DARK,
				clip_l, clip_r, FALSE, 0
			);
		} else {
			UiDrawUtf8Colored(buffer, clip_l, DOCK_Y + 1, ALIGN_LEFT, "nacOS X", AQ_TEXT_DARK, FALSE, 0);
		}
	}

	/* 右侧 3 枚迷你 Dock 图标：关于本机 / 磁盘工具 / 苹果菜单 */
	UiFillRect(buffer, 187, DOCK_Y + 3, 1, 14, AQ_DOCK_BORDER);
	/* 显示器图标（关于本机） */
	UiFillRect(buffer, 192, DOCK_Y + 4, 10, 7, AQ_WHITE);
	UiDrawOutline(buffer, 192, DOCK_Y + 4, 10, 7, AQ_BAR_BORDER);
	UiFillRect(buffer, 193, DOCK_Y + 5, 8, 5, AQ_WAVE_2);
	UiFillRect(buffer, 194, DOCK_Y + 12, 6, 2, AQ_BAR_BORDER);
	if (view->window == UI_WINDOW_ABOUT_MAC) UiDrawDockIndicator(buffer, 197, DOCK_Y + 17);

	/* 硬盘图标（磁盘工具） */
	UiFillRect(buffer, 206, DOCK_Y + 5, 10, 8, AQ_BAR_LIGHT);
	UiDrawOutline(buffer, 206, DOCK_Y + 5, 10, 8, AQ_BAR_BORDER);
	UiFillRect(buffer, 207, DOCK_Y + 10, 8, 2, AQ_GRAY_TEXT);
	UiDrawPixel(buffer, 213, DOCK_Y + 11, AQ_TL_GREEN);
	if (view->window == UI_WINDOW_DISK_UTILITY) UiDrawDockIndicator(buffer, 211, DOCK_Y + 17);

	/* Aqua 宝石圆钮（苹果菜单） */
	UiFillCircle(buffer, 224, DOCK_Y + 9, 4, AQ_BLUE_MID);
	UiDrawPixel(buffer, 223, DOCK_Y + 7, AQ_WHITE);
	UiDrawPixel(buffer, 224, DOCK_Y + 7, AQ_BLUE_GLOSS);
	if (view->apple_menu_open) UiDrawDockIndicator(buffer, 224, DOCK_Y + 17);
}

/* ---------------- 顶部下拉苹果菜单（9 项） ---------------- */
static void UiDrawAppleMenu(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 mx = 2;
	const s16 my = MENUBAR_H;
	const s16 mw = 150;
	const s16 item_h = 13;
	const s16 sep_h = 4;
	const s16 mh = UI_APPLE_MENU_COUNT * item_h + 2 * sep_h + 6;

	/* 柔和投影 + 白净下拉菜单面 */
	UiFillRect(buffer, mx + 3, my + 2, mw, mh, AQ_SHADOW);
	UiFillRect(buffer, mx, my, mw, mh, AQ_BAR_LIGHT);
	UiDrawOutline(buffer, mx, my, mw, mh, AQ_BAR_BORDER);

	const char *labels[UI_APPLE_MENU_COUNT] = {
		UiLanguageText("打开游戏", "Open Game"),
		UiLanguageText("重播开机画面", "Replay Startup"),
		view->sound_enabled
			? UiLanguageText("音效: 开启", "Sound: On")
			: UiLanguageText("音效: 静音", "Sound: Off"),
		UiLanguageText("语言: 中文", "Lang: English"),
		UiLanguageText("关于本机", "About This Mac"),
		UiLanguageText("磁盘工具", "Disk Utility"),
		UiLanguageText("关于 nacOS", "About nacOS"),
		UiLanguageText("睡眠", "Sleep"),
		UiLanguageText("重新启动", "Restart")
	};

	LoadFont(0);
	s16 ry = my + 3;
	for (u8 i = 0; i < UI_APPLE_MENU_COUNT; i++) {
		if (i == 4 || i == 7) {
			UiFillRect(buffer, mx + 4, ry + 1, mw - 8, 1, AQ_BAR_STRIPE);
			UiFillRect(buffer, mx + 4, ry + 2, mw - 8, 1, AQ_BAR_BORDER);
			ry += sep_h;
		}
		BOOL sel = (view->apple_menu_row == i);
		if (sel) {
			UiFillRect(buffer, mx + 1, ry, mw - 2, item_h, AQ_BLUE_MID);
			UiFillRect(buffer, mx + 1, ry, mw - 2, 1, AQ_BLUE_HI);
		}
		UiDrawUtf8Colored(
			buffer, mx + 10, ry - 1, ALIGN_LEFT,
			labels[i],
			sel ? AQ_WHITE : AQ_TEXT_DARK,
			FALSE, 0
		);
		ry += item_h;
	}
}

/* ---------------- 经典红黄绿交通灯 Aqua 窗口 ---------------- */
static void UiDrawAquaWindow(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, const char *title) {
	/* 柔和投影 */
	UiFillRect(buffer, x + 3, y + 3, w, h, AQ_SHADOW);
	/* 窗口主体细条纹底 */
	UiFillRoundRect(buffer, x, y, w, h, AQ_WIN_BG, AQ_BAR_BORDER);
	for (s16 row = 16; row < h - 1; row++) {
		if (row & 1) UiFillRect(buffer, x + 1, y + row, w - 2, 1, AQ_WIN_STRIPE);
	}
	/* 顶部拉丝银白标题栏 */
	for (s16 row = 1; row < 15; row++) {
		UiFillRect(buffer, x + 1, y + row, w - 2, 1, (row & 1) ? AQ_BAR_STRIPE : AQ_BAR_LIGHT);
	}
	UiFillRect(buffer, x + 1, y + 15, w - 2, 1, AQ_BAR_BORDER);

	/* 左上角标志性红黄绿交通灯圆钮 */
	UiFillCircle(buffer, x + 9, y + 8, 3, AQ_TL_RED);
	UiDrawPixel(buffer, x + 8, y + 7, AQ_WHITE);
	UiFillCircle(buffer, x + 19, y + 8, 3, AQ_TL_YELLOW);
	UiDrawPixel(buffer, x + 18, y + 7, AQ_WHITE);
	UiFillCircle(buffer, x + 29, y + 8, 3, AQ_TL_GREEN);
	UiDrawPixel(buffer, x + 28, y + 7, AQ_WHITE);

	/* 居中标题 */
	LoadFont(0);
	u16 unicode[48];
	u8 len = Utf8ToUnicode(title, unicode, 48);
	u16 tw = MeasureTextWidth(unicode, len, font);
	s16 tx = x + 36 + ((w - 42) - (s16)tw) / 2;
	if (tx < x + 36) tx = x + 36;
	UiDrawStyledText(buffer, tx, y + 1, unicode, len, AQ_TEXT_DARK, x + 35, x + w - 4, FALSE, 0);
}

static void UiDrawAquaButton(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, const char *text, BOOL primary) {
	if (primary) {
		UiFillRoundRect(buffer, x, y, w, h, AQ_BLUE_MID, AQ_BLUE_DEEP);
		UiFillRect(buffer, x + 2, y + 1, w - 4, 2, AQ_BLUE_GLOSS);
		UiFillRect(buffer, x + 2, y + 3, w - 4, 2, AQ_BLUE_HI);
		UiFillRect(buffer, x + 2, y + h - 3, w - 4, 2, AQ_BLUE_DEEP);
	} else {
		UiFillRoundRect(buffer, x, y, w, h, AQ_BAR_LIGHT, AQ_BAR_BORDER);
		UiFillRect(buffer, x + 2, y + 1, w - 4, 2, AQ_WHITE);
		UiFillRect(buffer, x + 2, y + h - 3, w - 4, 2, AQ_BTN_GRAY);
	}
	LoadFont(0);
	u16 unicode[32];
	u8 len = Utf8ToUnicode(text, unicode, 32);
	u16 tw = MeasureTextWidth(unicode, len, font);
	s16 tx = x + (w - (s16)tw) / 2;
	s16 ty = y + (h - 16) / 2 - 1;
	UiDrawStyledText(buffer, tx, ty, unicode, len, primary ? AQ_WHITE : AQ_TEXT_DARK, x + 2, x + w - 2, FALSE, 0);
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

static void UiDrawAboutMacWindow(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 wx = 18, wy = 19, ww = 204, wh = 114;
	UiDrawAquaWindow(buffer, wx, wy, ww, wh, UiLanguageText("关于本机", "About This Mac"));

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

	UiFillRoundRect(buffer, wx + 6, wy + 20, ww - 12, 68, AQ_WHITE, AQ_BAR_BORDER);

	char line[64];
	LoadFont(0);
	sniprintf(line, sizeof(line), "%s: %s", UiLanguageText("后端", "Backend"), backend);
	UiDrawUtf8Colored(buffer, wx + 12, wy + 22, ALIGN_LEFT, line, AQ_TEXT_DARK, FALSE, 0);

	sniprintf(line, sizeof(line), "%s: %s", UiLanguageText("芯片", "Chip"), flash_name);
	UiDrawUtf8Colored(buffer, wx + 12, wy + 35, ALIGN_LEFT, line, AQ_TEXT_DARK, FALSE, 0);

	sniprintf(line, sizeof(line), "%s: %lu MB (%lu KB)", UiLanguageText("容量", "Size"), (unsigned long)cap_mb, (unsigned long)sector_kb);
	UiDrawUtf8Colored(buffer, wx + 12, wy + 48, ALIGN_LEFT, line, AQ_TEXT_DARK, FALSE, 0);

	sniprintf(line, sizeof(line), "%s: %u  %s: nacOS X",
		UiLanguageText("游戏", "Games"), (unsigned)view->roms_total,
		UiLanguageText("版本", "OS"));
	UiDrawUtf8Colored(buffer, wx + 12, wy + 61, ALIGN_LEFT, line, AQ_TEXT_DARK, FALSE, 0);

	UiDrawUtf8Colored(
		buffer, wx + 12, wy + 74, ALIGN_LEFT,
		UiLanguageText("提示: 共享设置已与 NS 互通", "Note: Shared settings w/ NS"),
		AQ_GRAY_TEXT, FALSE, 0
	);

	UiDrawAquaButton(buffer, wx + (ww - 84) / 2, wy + wh - 22, 84, 17, UiLanguageText("B/START 关闭", "B/START Close"), TRUE);
}

u8 UiMapMaxScrollRow(u16 bucket_count) {
	if (bucket_count == 0) return 0;
	u8 total_rows = (u8)((bucket_count + 31) / 32);
	return total_rows > UI_MAP_VISIBLE_ROWS ? (u8)(total_rows - UI_MAP_VISIBLE_ROWS) : 0;
}

static void UiDrawDiskUtilityWindow(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 wx = 12, wy = 18, ww = 216, wh = 116;
	UiDrawAquaWindow(buffer, wx, wy, ww, wh, UiLanguageText("磁盘工具", "Disk Utility"));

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
	UiDrawUtf8Colored(buffer, wx + 8, wy + 19, ALIGN_LEFT, header, AQ_TEXT_DARK, FALSE, 0);

	/* 4×32 桶位图槽 + 右侧 Aqua 冰蓝果冻滚动条 */
	const s16 grid_x = wx + 8;
	const s16 grid_y = wy + 35;
	const s16 cell = 5;
	const s16 gap = 1;
	const s16 grid_w = 32 * (cell + gap) + 3;
	const s16 grid_h = UI_MAP_VISIBLE_ROWS * (cell + gap) + 3;
	UiFillRoundRect(buffer, grid_x, grid_y, grid_w, grid_h, AQ_WHITE, AQ_BAR_BORDER);

	u8 max_scroll = UiMapMaxScrollRow(bucket_count);
	u8 scroll_row = view->map_scroll_row > max_scroll ? max_scroll : view->map_scroll_row;
	u16 total_rows = bucket_count > 0 ? (bucket_count + 31) / 32 : 1;

	for (u8 r = 0; r < UI_MAP_VISIBLE_ROWS; r++) {
		u16 abs_row = scroll_row + r;
		for (u8 c = 0; c < 32; c++) {
			u16 bi = abs_row * 32 + c;
			s16 cx = grid_x + 2 + c * (cell + gap);
			s16 cy = grid_y + 2 + r * (cell + gap);
			u8 color = AQ_BAR_STRIPE;
			if (bi < bucket_count) {
				u16 owner = view->bucket_owners ? view->bucket_owners[bi] : 0xFFFF;
				if (owner == 0xFFFF) color = AQ_WIN_STRIPE;
				else if (owner == sel_slot) color = AQ_BLUE_DEEP;
				else color = AQ_WAVE_3;
			}
			UiFillRect(buffer, cx, cy, cell, cell, color);
		}
	}

	/* 右侧 Aqua 冰蓝果冻滚动条 */
	const s16 sb_x = grid_x + grid_w + 2;
	const s16 sb_y = grid_y;
	const s16 sb_w = 10;
	const s16 sb_h = grid_h;
	UiFillRoundRect(buffer, sb_x, sb_y, sb_w, sb_h, AQ_BAR_LIGHT, AQ_BAR_BORDER);
	s16 track_h = sb_h - 4;
	if (track_h >= 6) {
		s16 thumb_h = total_rows <= UI_MAP_VISIBLE_ROWS ? track_h : (track_h * UI_MAP_VISIBLE_ROWS) / (s16)total_rows;
		if (thumb_h < 8) thumb_h = 8;
		s16 thumb_y = sb_y + 2;
		if (max_scroll > 0) thumb_y += ((track_h - thumb_h) * scroll_row) / max_scroll;
		UiFillRoundRect(buffer, sb_x + 1, thumb_y, sb_w - 2, thumb_h, AQ_BLUE_MID, AQ_BLUE_DEEP);
		UiFillRect(buffer, sb_x + 2, thumb_y + 1, sb_w - 4, 2, AQ_BLUE_GLOSS);
	}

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
		UiDrawUtf8Colored(buffer, wx + 8, wy + 66, ALIGN_LEFT, range, AQ_GRAY_TEXT, FALSE, 0);
	}

	UiFillRect(buffer, wx + 8, wy + 82, 7, 7, AQ_BLUE_DEEP);
	UiDrawOutline(buffer, wx + 8, wy + 82, 7, 7, AQ_BAR_BORDER);
	UiDrawUtf8Colored(buffer, wx + 18, wy + 78, ALIGN_LEFT, UiLanguageText("当前游戏", "Selected"), AQ_TEXT_DARK, FALSE, 0);

	UiFillRect(buffer, wx + 74, wy + 82, 7, 7, AQ_WAVE_3);
	UiDrawOutline(buffer, wx + 74, wy + 82, 7, 7, AQ_BAR_BORDER);
	UiDrawUtf8Colored(buffer, wx + 84, wy + 78, ALIGN_LEFT, UiLanguageText("已占用", "Used"), AQ_TEXT_DARK, FALSE, 0);

	UiFillRect(buffer, wx + 132, wy + 82, 7, 7, AQ_WIN_STRIPE);
	UiDrawOutline(buffer, wx + 132, wy + 82, 7, 7, AQ_BAR_BORDER);
	UiDrawUtf8Colored(buffer, wx + 142, wy + 78, ALIGN_LEFT, UiLanguageText("空闲", "Free"), AQ_TEXT_DARK, FALSE, 0);

	UiDrawAquaButton(buffer, wx + (ww - 138) / 2, wy + wh - 21, 138, 17, UiLanguageText("上下滚动  B/START 关闭", "Up/Dn Scroll  B Close"), TRUE);
}

static void UiDrawAboutWindow(volatile u16 *buffer) {
	const s16 wx = 20, wy = 19, ww = 200, wh = 114;
	UiDrawAquaWindow(buffer, wx, wy, ww, wh, UiLanguageText("关于 nacOS", "About nacOS"));

	/* 顶部 Aqua 蓝波横幅 */
	UiFillRect(buffer, wx + 1, wy + 16, ww - 2, 28, AQ_WAVE_1);
	UiFillRect(buffer, wx + 1, wy + 16, ww - 2, 6, AQ_WAVE_3);
	UiFillRect(buffer, wx + 1, wy + 42, ww - 2, 2, AQ_BLUE_GLOSS);
	UiDrawMiniApple(buffer, wx + 14, wy + 24, AQ_WHITE);
	UiDrawBigText(buffer, wx + 32, wy + 24, "nacOS X", AQ_WHITE, 1, TRUE, AQ_SHADOW);

	LoadFont(0);
	UiDrawUtf8Colored(buffer, wx + 10, wy + 50, ALIGN_LEFT, "ChisLightyear GBA Multicart", AQ_TEXT_DARK, FALSE, 0);
	UiDrawUtf8Colored(
		buffer, wx + 10, wy + 63, ALIGN_LEFT,
		UiLanguageText("致敬经典 Aqua 桌面与开机和弦", "Tribute to Aqua desktop & chime"),
		AQ_GRAY_TEXT, FALSE, 0
	);
	UiDrawUtf8Colored(
		buffer, wx + 10, wy + 76, ALIGN_LEFT,
		UiLanguageText("A 打开  L/R 翻页  START 菜单", "A Open  L/R Page  START Menu"),
		AQ_TEXT_DARK, FALSE, 0
	);

	UiDrawAquaButton(buffer, wx + (ww - 72) / 2, wy + wh - 22, 72, 17, UiLanguageText("A/B 好", "A/B OK"), TRUE);
}

static void UiDrawSleepWindow(volatile u16 *buffer) {
	const s16 wx = 28, wy = 36, ww = 184, wh = 80;
	UiDrawAquaWindow(buffer, wx, wy, ww, wh, UiLanguageText("睡眠", "Sleep"));

	UiFillCircle(buffer, wx + 22, wy + 36, 9, AQ_TL_YELLOW);
	UiFillCircle(buffer, wx + 26, wy + 33, 7, AQ_WIN_BG);

	LoadFont(0);
	UiDrawUtf8Colored(
		buffer, wx + 38, wy + 24, ALIGN_LEFT,
		UiLanguageText("确定让主机进入睡眠吗?", "Put system to sleep now?"),
		AQ_TEXT_DARK, FALSE, 0
	);
	UiDrawUtf8Colored(
		buffer, wx + 38, wy + 37, ALIGN_LEFT,
		UiLanguageText("按 START 键可唤醒。", "Press START to wake up."),
		AQ_GRAY_TEXT, FALSE, 0
	);

	UiDrawAquaButton(buffer, wx + 26, wy + wh - 23, 60, 17, UiLanguageText("B 取消", "B Cancel"), FALSE);
	UiDrawAquaButton(buffer, wx + 98, wy + wh - 23, 60, 17, UiLanguageText("A 睡眠", "A Sleep"), TRUE);
}

static void UiDrawLaunchingWindow(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 wx = 26, wy = 40, ww = 188, wh = 68;
	UiDrawAquaWindow(buffer, wx, wy, ww, wh, UiLanguageText("正在打开...", "Opening..."));

	UiDrawMiniApple(buffer, wx + 13, wy + 27, AQ_BLUE_MID);
	LoadFont(0);
	UiDrawUtf8Colored(
		buffer, wx + 28, wy + 22, ALIGN_LEFT,
		UiLanguageText("正在启动所选游戏...", "Launching selected game..."),
		AQ_TEXT_DARK, FALSE, 0
	);

	if (view->selected_item != NULL) {
		LoadFont(view->selected_item->font);
		u8 tlen = 0;
		u8 tmax = view->selected_item->title_length < 0x30 ? view->selected_item->title_length : 0x30;
		while (tlen < tmax && view->selected_item->title[tlen] != 0 && view->selected_item->title[tlen] != 0xFFFF) tlen++;
		UiDrawStyledText(buffer, wx + 28, wy + 36, view->selected_item->title, tlen, AQ_BLUE_DEEP, wx + 28, wx + ww - 8, FALSE, 0);
	}
	UiFillRoundRect(buffer, wx + 14, wy + 52, ww - 28, 7, AQ_BLUE_HI, AQ_BLUE_DEEP);
	UiFillRect(buffer, wx + 16, wy + 53, ww - 32, 2, AQ_BLUE_GLOSS);
}

static void UiDrawAlertTriangle(volatile u16 *buffer, s16 cx, s16 top_y) {
	for (s16 r = 0; r < 18; r++) {
		s16 hw = (r * 10) / 17;
		UiFillRect(buffer, cx - hw, top_y + r, hw * 2 + 1, 1, AQ_TL_YELLOW);
	}
	/* 感叹号 */
	UiFillRect(buffer, cx - 1, top_y + 5, 3, 7, AQ_TEXT_DARK);
	UiFillRect(buffer, cx - 1, top_y + 14, 3, 2, AQ_TEXT_DARK);
}

static void UiDrawErrorWindow(volatile u16 *buffer, const UiDesktopView *view) {
	const s16 wx = 16, wy = 34, ww = 208, wh = 82;
	UiDrawAquaWindow(buffer, wx, wy, ww, wh, UiLanguageText("nacOS 警告", "nacOS Alert"));

	UiDrawAlertTriangle(buffer, wx + 22, wy + 27);

	LoadFont(0);
	const char *msg = view->error_text ? view->error_text : UiLanguageText("启动失败", "Game launch failed");
	UiDrawUtf8Wrapped(buffer, wx + 39, wy + 26, ww - 49, 12, msg, AQ_TEXT_DARK, 2);

	UiDrawAquaButton(buffer, wx + (ww - 72) / 2, wy + wh - 23, 72, 17, UiLanguageText("A/B 好", "A/B OK"), TRUE);
}

/* ---------------- 桌面主渲染入口 ---------------- */
IWRAM_CODE ARM_CODE void UiRenderDesktop(const UiDesktopView *view) {
	volatile u16 *buffer = UiBackBuffer();
	sPendingPaletteMode = 3;
	sBootPageDrawn[0] = FALSE;
	sBootPageDrawn[1] = FALSE;

	/* 1. Aqua 蓝波桌面壁纸（EWRAM 单次 CpuFastSet 极速拷贝） */
	UiDrawAquaWallpaper(buffer);

	/* 2. 顶部细条纹菜单栏 */
	UiDrawMenuBar(buffer, view);

	/* 3. 2×4 游戏封面快捷方式图标 */
	if (view->roms_total > 0 && view->itemlist != NULL) {
		u16 page_start = (view->selected_index / UI_DESKTOP_PAGE_SIZE) * UI_DESKTOP_PAGE_SIZE;
		u16 page_count = view->roms_total - page_start;
		if (page_count > UI_DESKTOP_PAGE_SIZE) page_count = UI_DESKTOP_PAGE_SIZE;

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

		if (!view->apple_menu_open && view->window == UI_WINDOW_NONE) {
			u16 rel = view->selected_index - page_start;
			s16 cx = DESK_ORIGIN_X + (rel % UI_DESKTOP_COLS) * DESK_CELL_W + DESK_ICON_OX + DESK_ICON_SIZE - 2;
			s16 cy = DESK_ORIGIN_Y + (rel / UI_DESKTOP_COLS) * DESK_CELL_H + DESK_ICON_OY + DESK_ICON_SIZE - 2;
			UiDrawCursorArrow(buffer, cx, cy);
		}
	}

	/* 4. 底部磨砂玻璃 Dock */
	UiDrawDock(buffer, view, view->selected_item);

	/* 5. 下拉苹果菜单 */
	if (view->apple_menu_open) {
		UiDrawAppleMenu(buffer, view);
	}

	/* 6. 交通灯窗口 */
	switch (view->window) {
	case UI_WINDOW_ABOUT_MAC:
		UiDrawAboutMacWindow(buffer, view);
		break;
	case UI_WINDOW_DISK_UTILITY:
		UiDrawDiskUtilityWindow(buffer, view);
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
