#include <gba.h>
#include <gba_compression.h>
#include <stdio.h>
#include <string.h>

#include "chd_cover.h"
#include "flash.h"
#include "font.h"
#include "nor_info.h"
#include "ui.h"

/* Nindows XP 专属签名（同时保留 flash.c 中的 UMMF 以兼容封面与合卡工具）。 */
__attribute__((used)) const char GbaNindowsXpSignature[] = "NXPF";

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

/* ---------------- 封面协议常量（与 NS 菜单完全一致） ---------------- */
#define UI_COVER_SRC_SIZE           56
#define UI_COVER_PIXEL_COUNT        (UI_COVER_SRC_SIZE * UI_COVER_SRC_SIZE)
#define UI_COVER_TAIL_TRAILER_OFFSET 0x0AFFF0
#define UI_COVER_TAIL_MAGIC         0x54564347
#define UI_COVER_PACK_MAGIC         0x564F4347
#define UI_COVER_FORMAT_VERSION     1
#define UI_COVER_SLOT_FORMAT_VERSION 2
#define UI_COVER_FLAG_PRESENT       0x01
#define UI_COVER_ENTRY_FLAG_LZ77    0x01
#define UI_COVER_PALETTE_FIRST      32
#define UI_COVER_PALETTE_LIMIT      240
#define UI_COVER_ROM_BASE           ((const u8 *)0x08000000)
#define UI_COVER_CACHE_SLOTS        8

/* ---------------- 桌面调色板槽位（索引 1 锁定纯白，32..239 留给封面） ---------------- */
#define XP_BLACK          0
#define XP_WHITE          1   /* 锁定纯白，保护封面白色像素 */
#define XP_SKY_0          2
#define XP_SKY_1          3
#define XP_SKY_2          4
#define XP_SKY_3          5
#define XP_CLOUD_LIGHT    6
#define XP_HILL_BRIGHT    7
#define XP_HILL_MID       8
#define XP_HILL_DARK      9
#define XP_HILL_SHADOW    10
#define XP_LUNA_TOP       11
#define XP_LUNA_MID       12
#define XP_LUNA_DARK      13
#define XP_LUNA_BTN       14
#define XP_START_TOP      15
#define XP_START_MID      16
#define XP_START_DARK     17
#define XP_START_BORDER   18
#define XP_TRAY_TOP       19
#define XP_TRAY_MID       20
#define XP_SELECT_BLUE    21
#define XP_SELECT_BORDER  22
#define XP_MENU_SIDE      23
#define XP_PANEL_CREAM    24
#define XP_ORANGE         25
#define XP_RED            26
#define XP_YELLOW         27
#define XP_GRAY_BORDER    28
#define XP_GRAY_LIGHT     29
#define XP_GREEN_READY    30
#define XP_GRAY_TEXT      31
#define XP_TEXT_WHITE     244
#define XP_TITLE_LIGHT    245
#define XP_TITLE_DARK     246
#define XP_ICON_CART_0    247
#define XP_ICON_CART_1    248
#define XP_ICON_CART_2    249
#define XP_TEXT_DARK      254
#define XP_SHORTCUT_BLUE  255

/* ---------------- 开机黑屏专用调色板索引 ---------------- */
#define BOOT_BG           0
#define BOOT_WHITE        1
#define BOOT_GRAY_LIGHT   2
#define BOOT_GRAY_DARK    3
#define BOOT_BAR_BG       4
#define BOOT_BLUE_0       5
#define BOOT_BLUE_1       6
#define BOOT_BLUE_2       7
#define BOOT_RED          8
#define BOOT_RED_HI       9
#define BOOT_GREEN        10
#define BOOT_GREEN_HI     11
#define BOOT_BLUE         12
#define BOOT_BLUE_HI      13
#define BOOT_YELLOW       14
#define BOOT_YELLOW_HI    15
#define BOOT_ORANGE       16

/* ---------------- 欢迎界面蓝屏专用调色板索引 ---------------- */
#define WEL_NAVY          0
#define WEL_WHITE         1
#define WEL_BLUE_TOP      2
#define WEL_BLUE_MID      3
#define WEL_BLUE_GLOW     4
#define WEL_BLUE_SHADOW   5
#define WEL_ORANGE_0      6
#define WEL_ORANGE_1      7
#define WEL_SILVER        8

/* ---------------- 桌面布局几何常量 ---------------- */
#define DESK_CELL_W       58
#define DESK_CELL_H       68
#define DESK_ORIGIN_X     4
#define DESK_ORIGIN_Y     3
#define DESK_ICON_SIZE    38
#define DESK_ICON_OX      10
#define DESK_ICON_OY      2
#define DESK_LABEL_Y      42
#define DESK_LABEL_W      54
#define TASKBAR_Y         142
#define TASKBAR_H         18
#define TASKBAR_START_W   50
#define TASKBAR_TITLE_X   54
#define TASKBAR_TITLE_W   120
#define TASKBAR_TITLE_VIEW 112
#define TASKBAR_TRAY_X    176
#define TASKBAR_TRAY_W    64
#define BLISS_CACHE_WORDS ((SCREEN_WIDTH * TASKBAR_Y) / sizeof(u32))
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
EWRAM_BSS static u32 sBlissCache[BLISS_CACHE_WORDS] ALIGN(4);
EWRAM_BSS static DeskLabelCache sDeskLabelCache;
static BOOL sBlissCacheReady;
static BOOL sBootPageDrawn[2];
static u32 sCoverCacheStamp;
static const u8 *sCoverPack;
static CoverPackHeader sCoverHeader;
static u32 sCoverPackSize;
static BOOL sCoverUsesEntrySlots;
static BOOL sAusarCovers;
static u8 sActivePaletteMode; /* 0=未设, 1=boot, 2=welcome, 3=desktop */
static u8 sPendingPaletteMode; /* 延迟到 VBlank 期间随 UiPresent 原子切换 */

/* 封面 56 -> 38 最近邻采样表，在 ARM 侧零除法极速缩放。 */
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

/* ---------------- Nindows 粗体像素徽标字模（高度 12px） ---------------- */
typedef struct BigGlyph_ {
	char ch;
	u8 width;
	const u16 rows[12]; /* bit (width-1) 为最左列 */
} BigGlyph;

static const BigGlyph sLogoGlyphs[] = {
	{ 'N', 9, { 0x183, 0x1C3, 0x1E3, 0x1F3, 0x1B3, 0x19B, 0x18F, 0x187, 0x183, 0x183, 0x183, 0x183 } },
	{ 'i', 3, { 0x007, 0x007, 0x000, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007 } },
	{ 'n', 7, { 0x000, 0x000, 0x000, 0x06E, 0x07F, 0x063, 0x063, 0x063, 0x063, 0x063, 0x063, 0x063 } },
	{ 'd', 7, { 0x003, 0x003, 0x003, 0x03F, 0x07F, 0x063, 0x063, 0x063, 0x063, 0x063, 0x07F, 0x03F } },
	{ 'o', 7, { 0x000, 0x000, 0x000, 0x03E, 0x07F, 0x063, 0x063, 0x063, 0x063, 0x063, 0x07F, 0x03E } },
	/* 对称宽体小写 w，视觉更舒展。 */
	{ 'w', 11,{ 0x000, 0x000, 0x000, 0x61B, 0x61B, 0x61B, 0x326, 0x376, 0x3FE, 0x1CC, 0x1CC, 0x18C } },
	{ 's', 7, { 0x000, 0x000, 0x000, 0x03E, 0x07F, 0x060, 0x07E, 0x03F, 0x003, 0x063, 0x07F, 0x03E } },
	{ 'e', 7, { 0x000, 0x000, 0x000, 0x03E, 0x07F, 0x063, 0x07F, 0x07F, 0x060, 0x063, 0x07F, 0x03E } },
	{ 'l', 3, { 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007, 0x007 } },
	{ 'c', 7, { 0x000, 0x000, 0x000, 0x03E, 0x07F, 0x063, 0x060, 0x060, 0x060, 0x063, 0x07F, 0x03E } },
	{ 'm', 10,{ 0x000, 0x000, 0x000, 0x36E, 0x3FF, 0x333, 0x333, 0x333, 0x333, 0x333, 0x333, 0x333 } },
	{ 'X', 8, { 0x0C3, 0x0C3, 0x066, 0x066, 0x03C, 0x018, 0x018, 0x03C, 0x066, 0x066, 0x0C3, 0x0C3 } },
	{ 'P', 7, { 0x07E, 0x07F, 0x063, 0x063, 0x063, 0x07F, 0x07E, 0x060, 0x060, 0x060, 0x060, 0x060 } },
	{ ' ', 4, { 0 } }
};

/* ---------------- 底层绘图工具 ---------------- */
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

static void UiFillCircle(volatile u16 *buffer, s16 cx, s16 cy, s16 r, u8 color) {
	s16 r2 = r * r;
	for (s16 dy = -r; dy <= r; dy++) {
		s16 hw = r;
		while (hw > 0 && hw * hw + dy * dy > r2) hw--;
		UiFillRect(buffer, cx - hw, cy + dy, hw * 2 + 1, 1, color);
	}
}

/* 直接按目标色与硬投影绘制文本，跳过旧版 UiTintTextRect 双遍 VRAM 读改写。 */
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

/* ---------------- 调色板切换 ---------------- */
static void UiApplyBootPalette(void) {
	if (sActivePaletteMode == 1) return;
	sActivePaletteMode = 1;
	BG_PALETTE[BOOT_BG] = RGB555(0x00, 0x00, 0x00);
	BG_PALETTE[BOOT_WHITE] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[BOOT_GRAY_LIGHT] = RGB555(0xC0, 0xC4, 0xCC);
	BG_PALETTE[BOOT_GRAY_DARK] = RGB555(0x58, 0x5C, 0x64);
	BG_PALETTE[BOOT_BAR_BG] = RGB555(0x08, 0x08, 0x10);
	BG_PALETTE[BOOT_BLUE_0] = RGB555(0x28, 0x48, 0xC8);
	BG_PALETTE[BOOT_BLUE_1] = RGB555(0x48, 0x78, 0xF8);
	BG_PALETTE[BOOT_BLUE_2] = RGB555(0x98, 0xC0, 0xFF);
	BG_PALETTE[BOOT_RED] = RGB555(0xE0, 0x38, 0x18);
	BG_PALETTE[BOOT_RED_HI] = RGB555(0xF8, 0x78, 0x40);
	BG_PALETTE[BOOT_GREEN] = RGB555(0x50, 0xB8, 0x28);
	BG_PALETTE[BOOT_GREEN_HI] = RGB555(0x98, 0xE0, 0x58);
	BG_PALETTE[BOOT_BLUE] = RGB555(0x18, 0x78, 0xE8);
	BG_PALETTE[BOOT_BLUE_HI] = RGB555(0x58, 0xB8, 0xF8);
	BG_PALETTE[BOOT_YELLOW] = RGB555(0xF0, 0xB8, 0x10);
	BG_PALETTE[BOOT_YELLOW_HI] = RGB555(0xF8, 0xE0, 0x58);
	BG_PALETTE[BOOT_ORANGE] = RGB555(0xF0, 0x58, 0x18);
	BG_PALETTE[254] = RGB555(0xF8, 0xF8, 0xF8);
}

static void UiApplyWelcomePalette(void) {
	if (sActivePaletteMode == 2) return;
	sActivePaletteMode = 2;
	BG_PALETTE[WEL_NAVY] = RGB555(0x00, 0x30, 0x9C);
	BG_PALETTE[WEL_WHITE] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[WEL_BLUE_TOP] = RGB555(0x68, 0x90, 0xE8);
	BG_PALETTE[WEL_BLUE_MID] = RGB555(0x58, 0x80, 0xDC);
	BG_PALETTE[WEL_BLUE_GLOW] = RGB555(0x98, 0xB8, 0xF8);
	BG_PALETTE[WEL_BLUE_SHADOW] = RGB555(0x28, 0x48, 0x98);
	BG_PALETTE[WEL_ORANGE_0] = RGB555(0xF8, 0x98, 0x28);
	BG_PALETTE[WEL_ORANGE_1] = RGB555(0xC8, 0x60, 0x10);
	BG_PALETTE[WEL_SILVER] = RGB555(0xD8, 0xE4, 0xF8);
	BG_PALETTE[254] = RGB555(0xF8, 0xF8, 0xFF);
}

static void UiApplyDesktopPalette(void) {
	if (sActivePaletteMode == 3) return;
	sActivePaletteMode = 3;
	BG_PALETTE[XP_BLACK] = RGB555(0x00, 0x00, 0x00);
	BG_PALETTE[XP_WHITE] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[XP_SKY_0] = RGB555(0x20, 0x60, 0xC8);
	BG_PALETTE[XP_SKY_1] = RGB555(0x30, 0x78, 0xD8);
	BG_PALETTE[XP_SKY_2] = RGB555(0x50, 0x98, 0xE8);
	BG_PALETTE[XP_SKY_3] = RGB555(0x78, 0xB8, 0xF0);
	BG_PALETTE[XP_CLOUD_LIGHT] = RGB555(0xE0, 0xF0, 0xF8);
	BG_PALETTE[XP_HILL_BRIGHT] = RGB555(0x88, 0xC8, 0x38);
	BG_PALETTE[XP_HILL_MID] = RGB555(0x60, 0xB0, 0x28);
	BG_PALETTE[XP_HILL_DARK] = RGB555(0x40, 0x90, 0x18);
	BG_PALETTE[XP_HILL_SHADOW] = RGB555(0x28, 0x68, 0x10);
	BG_PALETTE[XP_LUNA_TOP] = RGB555(0x38, 0x88, 0xE8);
	BG_PALETTE[XP_LUNA_MID] = RGB555(0x20, 0x5C, 0xD0);
	BG_PALETTE[XP_LUNA_DARK] = RGB555(0x18, 0x40, 0xA8);
	BG_PALETTE[XP_LUNA_BTN] = RGB555(0x38, 0x70, 0xD8);
	BG_PALETTE[XP_START_TOP] = RGB555(0x58, 0xC0, 0x50);
	BG_PALETTE[XP_START_MID] = RGB555(0x38, 0x9C, 0x38);
	BG_PALETTE[XP_START_DARK] = RGB555(0x20, 0x70, 0x20);
	BG_PALETTE[XP_START_BORDER] = RGB555(0x18, 0x50, 0x18);
	BG_PALETTE[XP_TRAY_TOP] = RGB555(0x18, 0xA0, 0xE8);
	BG_PALETTE[XP_TRAY_MID] = RGB555(0x10, 0x84, 0xD0);
	BG_PALETTE[XP_SELECT_BLUE] = RGB555(0x30, 0x68, 0xC4);
	BG_PALETTE[XP_SELECT_BORDER] = RGB555(0x70, 0xA8, 0xF0);
	BG_PALETTE[XP_MENU_SIDE] = RGB555(0xD0, 0xE4, 0xF8);
	BG_PALETTE[XP_PANEL_CREAM] = RGB555(0xEC, 0xE8, 0xD8);
	BG_PALETTE[XP_ORANGE] = RGB555(0xF0, 0x80, 0x20);
	BG_PALETTE[XP_RED] = RGB555(0xE0, 0x40, 0x30);
	BG_PALETTE[XP_YELLOW] = RGB555(0xF8, 0xD0, 0x38);
	BG_PALETTE[XP_GRAY_BORDER] = RGB555(0x88, 0x90, 0x98);
	BG_PALETTE[XP_GRAY_LIGHT] = RGB555(0xD8, 0xD4, 0xC8);
	BG_PALETTE[XP_GREEN_READY] = RGB555(0x48, 0xD0, 0x68);
	BG_PALETTE[XP_GRAY_TEXT] = RGB555(0x60, 0x60, 0x68);
	for (u8 i = 240; i <= 244; i++) BG_PALETTE[i] = RGB555(0xFF, 0xFF, 0xFF);
	BG_PALETTE[XP_TITLE_LIGHT] = RGB555(0x10, 0x68, 0xE0);
	BG_PALETTE[XP_TITLE_DARK] = RGB555(0x00, 0x40, 0xA8);
	BG_PALETTE[XP_ICON_CART_0] = RGB555(0xD8, 0x48, 0x58);
	BG_PALETTE[XP_ICON_CART_1] = RGB555(0x38, 0x88, 0xD8);
	BG_PALETTE[XP_ICON_CART_2] = RGB555(0x48, 0xA8, 0x58);
	BG_PALETTE[250] = RGB555(0x60, 0x60, 0x68);
	BG_PALETTE[251] = RGB555(0x48, 0x48, 0x50);
	BG_PALETTE[252] = RGB555(0x30, 0x30, 0x38);
	BG_PALETTE[253] = RGB555(0x20, 0x20, 0x24);
	BG_PALETTE[XP_TEXT_DARK] = RGB555(0x18, 0x1A, 0x1E);
	BG_PALETTE[XP_SHORTCUT_BLUE] = RGB555(0x08, 0x48, 0xB8);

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

/* 在 IWRAM ARM 中将 56×56 封面快速缩放到 38×38。 */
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

static void UiBuildBlissWallpaper(volatile u16 *buffer);

void UiInitialize(void) {
	__asm__ volatile("" : : "r"(GbaNindowsXpSignature));
	SetMode(MODE_4 | BG2_ENABLE);
	/* 初始化时同步默认语言，确保状态区读取前触发的错误提示遵循一致语言。 */
	UiSetLanguage((MENU_SETTINGS_DEFAULT & MENU_SETTING_ENGLISH) != 0);
	sCoverPack = NULL;
	sCoverPackSize = 0;
	memset(&sCoverHeader, 0, sizeof(sCoverHeader));
	memset(sCoverCache, 0, sizeof(sCoverCache));
	sCoverCacheStamp = 0;
	sCoverUsesEntrySlots = FALSE;
	sActivePaletteMode = 0;
	sPendingPaletteMode = 0;
	sBlissCacheReady = FALSE;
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

	UiBuildBlissWallpaper(UI_PAGE_0);
	CpuFastSet((void *)UI_PAGE_0, sBlissCache, COPY32 | BLISS_CACHE_WORDS);
	sBlissCacheReady = TRUE;
	UiApplyBootPalette();
	UiClear(UI_PAGE_0, BOOT_BG);
	UiClear(UI_PAGE_1, BOOT_BG);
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
	/* 在 VBlank 消隐期原子翻转显示页并切换对应调色板，避免画面撕裂或瞬闪。 */
	REG_DISPCNT ^= 0x0010;
	if (sPendingPaletteMode == 1) UiApplyBootPalette();
	else if (sPendingPaletteMode == 2) UiApplyWelcomePalette();
	else if (sPendingPaletteMode == 3) UiApplyDesktopPalette();
	sPendingPaletteMode = 0;
}

/* ---------------- 标志性四色波浪 Nindows 旗帜 ---------------- */
static void UiDrawNindowsFlag(volatile u16 *buffer, s16 cx, s16 cy, u8 scale, u8 c_red, u8 c_red_hi, u8 c_green, u8 c_green_hi, u8 c_blue, u8 c_blue_hi, u8 c_yellow, u8 c_yellow_hi) {
	static const s8 wave[12] = { 0, -1, -2, -2, -1, 0, 1, 2, 2, 1, 0, -1 };
	s16 pane = 10 * scale;
	s16 gap = 2 * scale;
	s16 start_x = cx - pane - gap / 2;
	s16 start_y = cy - pane - gap / 2;
	for (s16 col = 0; col < pane; col++) {
		s16 idx_l = col / scale;
		s16 idx_r = (col + 4) / scale;
		if (idx_l > 11) idx_l = 11;
		if (idx_r > 11) idx_r = 11;
		s16 wy_l = wave[idx_l] * scale;
		s16 wy_r = wave[(idx_r + 3) % 12] * scale;

		/* 左上：红 */
		UiFillRect(buffer, start_x + col, start_y + wy_l, 1, pane, col < pane / 2 ? c_red_hi : c_red);
		/* 右上：绿 */
		UiFillRect(buffer, start_x + pane + gap + col, start_y + wy_r, 1, pane, col < pane / 2 ? c_green_hi : c_green);
		/* 左下：蓝 */
		UiFillRect(buffer, start_x + col, start_y + pane + gap + wy_l, 1, pane, col < pane / 2 ? c_blue_hi : c_blue);
		/* 右下：黄 */
		UiFillRect(buffer, start_x + pane + gap + col, start_y + pane + gap + wy_r, 1, pane, col < pane / 2 ? c_yellow_hi : c_yellow);
	}
}

static void UiApplyBootPalette(void);
static void UiApplyWelcomePalette(void);
static void UiApplyDesktopPalette(void);

/* 阶段一：Nindows XP 开机黑屏画面（双缓冲各自首次绘制静态底图，绝不写入正在显示的前台页）。 */
void UiRenderBootScreen(u16 frame) {
	const s16 bar_x = 60, bar_y = 120, bar_w = 120, bar_h = 12;
	volatile u16 *buffer = UiBackBuffer();
	u8 page_idx = (buffer == UI_PAGE_1) ? 1 : 0;

	if (frame == 0) {
		sBootPageDrawn[0] = FALSE;
		sBootPageDrawn[1] = FALSE;
		sPendingPaletteMode = 1;
	}

	if (!sBootPageDrawn[page_idx]) {
		UiClear(buffer, BOOT_BG);

		/* 居中四色波浪旗（上移留足呼吸感，避免文字贴底） */
		UiDrawNindowsFlag(
			buffer, 120, 32, 2,
			BOOT_RED, BOOT_RED_HI,
			BOOT_GREEN, BOOT_GREEN_HI,
			BOOT_BLUE, BOOT_BLUE_HI,
			BOOT_YELLOW, BOOT_YELLOW_HI
		);

		/* Nindows 粗体像素徽标 + 亮橙色 XP 上标 */
		s16 logo_w = UiMeasureBigText("Nindows", 2);
		s16 logo_x = (SCREEN_WIDTH - logo_w - 22) / 2;
		UiDrawBigText(buffer, logo_x, 76, "Nindows", BOOT_WHITE, 2, FALSE, BOOT_BG);
		UiDrawBigText(buffer, logo_x + logo_w + 3, 70, "XP", BOOT_ORANGE, 1, FALSE, BOOT_BG);

		LoadFont(0);
		UiDrawUtf8Colored(buffer, 0, 61, ALIGN_CENTER, "ChisLightyear", BOOT_GRAY_LIGHT, FALSE, BOOT_BG);
		UiDrawUtf8Colored(buffer, 0, 102, ALIGN_CENTER, "Professional", BOOT_GRAY_LIGHT, FALSE, BOOT_BG);

		/* 经典圆角灰框滚动进度条边框 */
		UiFillRect(buffer, bar_x + 1, bar_y, bar_w - 2, 1, BOOT_GRAY_LIGHT);
		UiFillRect(buffer, bar_x + 1, bar_y + bar_h - 1, bar_w - 2, 1, BOOT_GRAY_LIGHT);
		UiFillRect(buffer, bar_x, bar_y + 1, 1, bar_h - 2, BOOT_GRAY_LIGHT);
		UiFillRect(buffer, bar_x + bar_w - 1, bar_y + 1, 1, bar_h - 2, BOOT_GRAY_LIGHT);
		UiFillRect(buffer, bar_x + 2, bar_y + 2, bar_w - 4, bar_h - 4, BOOT_BAR_BG);

		/* 底部版权标识 */
		UiDrawUtf8Colored(buffer, 6, 144, ALIGN_LEFT, "Copyright ChisLightyear", BOOT_GRAY_DARK, FALSE, BOOT_BG);
		UiDrawUtf8Colored(buffer, 6, 144, ALIGN_RIGHT, "Nindows", BOOT_GRAY_LIGHT, FALSE, BOOT_BG);

		sBootPageDrawn[page_idx] = TRUE;
	}

	/* 局部清空并重绘 3 格蓝色渐变滑块（起始带偏移，第 0 帧即清晰可见） */
	UiFillRect(buffer, bar_x + 2, bar_y + 2, bar_w - 4, bar_h - 4, BOOT_BAR_BG);
	s16 inner_x = bar_x + 3;
	s16 inner_w = bar_w - 6;
	s16 head = inner_x + (s16)((frame * 2 + 30) % (inner_w + 30)) - 26;
	for (u8 b = 0; b < 3; b++) {
		s16 bx = head + b * 9;
		s16 bw = 7;
		if (bx < inner_x) { bw -= (inner_x - bx); bx = inner_x; }
		if (bx + bw > inner_x + inner_w) bw = (inner_x + inner_w) - bx;
		if (bw <= 0) continue;
		UiFillRect(buffer, bx, bar_y + 3, bw, 2, BOOT_BLUE_2);
		UiFillRect(buffer, bx, bar_y + 5, bw, 2, BOOT_BLUE_1);
		UiFillRect(buffer, bx, bar_y + 7, bw, 2, BOOT_BLUE_0);
	}
}

/* ---------------- 阶段二：Nindows XP「欢迎使用 / welcome」蓝屏画面 ---------------- */
void UiRenderWelcomeScreen(u16 frame) {
	(void)frame;
	volatile u16 *buffer = UiBackBuffer();

	/* 先在后缓冲完整绘制，再统一切换调色板，彻底消除瞬闪。 */
	UiFillRect(buffer, 0, 0, SCREEN_WIDTH, 22, WEL_NAVY);
	UiFillRect(buffer, 0, 22, SCREEN_WIDTH, 1, WEL_BLUE_GLOW);
	UiFillRect(buffer, 0, 23, SCREEN_WIDTH, 1, WEL_SILVER);
	UiFillRect(buffer, 0, 24, SCREEN_WIDTH, 28, WEL_BLUE_TOP);
	UiFillRect(buffer, 0, 52, SCREEN_WIDTH, 83, WEL_BLUE_MID);
	UiFillCircle(buffer, 38, 42, 34, WEL_BLUE_GLOW);
	UiFillRect(buffer, 0, 0, SCREEN_WIDTH, 22, WEL_NAVY);
	UiFillRect(buffer, 0, 22, SCREEN_WIDTH, 1, WEL_BLUE_GLOW);
	UiFillRect(buffer, 0, 23, SCREEN_WIDTH, 1, WEL_SILVER);

	/* 标志性底边橙金光带 + 深宝蓝底栏 */
	UiFillRect(buffer, 0, 135, SCREEN_WIDTH, 1, WEL_ORANGE_0);
	UiFillRect(buffer, 0, 136, SCREEN_WIDTH, 1, WEL_ORANGE_1);
	UiFillRect(buffer, 0, 137, SCREEN_WIDTH, 23, WEL_NAVY);

	/* 居中欢迎大字与双语提示 */
	s16 wel_w = UiMeasureBigText("welcome", 2);
	UiDrawBigText(buffer, (SCREEN_WIDTH - wel_w) / 2, 58, "welcome", WEL_WHITE, 2, TRUE, WEL_BLUE_SHADOW);

	LoadFont(0);
	UiDrawUtf8Colored(
		buffer, 0, 92, ALIGN_CENTER,
		UiLanguageText("欢迎使用 Nindows XP", "Welcome to Nindows XP"),
		WEL_WHITE, TRUE, WEL_BLUE_SHADOW
	);
	UiDrawUtf8Colored(buffer, 8, 143, ALIGN_RIGHT, "Nindows XP", WEL_SILVER, FALSE, WEL_NAVY);
	sPendingPaletteMode = 2;
}

/* ---------------- 阶段三：Bliss 经典蓝天绿坡桌面 ---------------- */
static void UiBuildBlissWallpaper(volatile u16 *buffer) {
	/* 蓝天阶梯渐变 */
	UiFillRect(buffer, 0, 0, SCREEN_WIDTH, 22, XP_SKY_0);
	UiFillRect(buffer, 0, 22, SCREEN_WIDTH, 24, XP_SKY_1);
	UiFillRect(buffer, 0, 46, SCREEN_WIDTH, 24, XP_SKY_2);
	UiFillRect(buffer, 0, 70, SCREEN_WIDTH, 34, XP_SKY_3);

	/* 蓬松白云（低对比度柔和层次） */
	UiFillCircle(buffer, 38, 28, 11, XP_CLOUD_LIGHT);
	UiFillCircle(buffer, 52, 25, 13, XP_WHITE);
	UiFillCircle(buffer, 66, 29, 10, XP_CLOUD_LIGHT);
	UiFillCircle(buffer, 46, 30, 10, XP_WHITE);

	UiFillCircle(buffer, 166, 20, 10, XP_CLOUD_LIGHT);
	UiFillCircle(buffer, 180, 17, 13, XP_WHITE);
	UiFillCircle(buffer, 196, 21, 11, XP_WHITE);
	UiFillCircle(buffer, 208, 24, 8, XP_CLOUD_LIGHT);

	UiFillCircle(buffer, 118, 48, 8, XP_CLOUD_LIGHT);
	UiFillCircle(buffer, 129, 46, 10, XP_WHITE);
	UiFillCircle(buffer, 140, 49, 7, XP_CLOUD_LIGHT);

	/* 起伏青绿草坡：远山受光层 + 前景饱满草丘 */
	for (s16 x = 0; x < SCREEN_WIDTH; x++) {
		/* 远坡曲线 */
		s16 t1 = x - 75;
		s16 h_far = 82 + (t1 * t1) / 800;
		if (x > 125) {
			s16 t2 = x - 195;
			s16 h2 = 86 + (t2 * t2) / 900;
			if (h2 < h_far) h_far = h2;
		}
		if (h_far < TASKBAR_Y) {
			UiFillRect(buffer, x, h_far, 1, TASKBAR_Y - h_far, XP_HILL_BRIGHT);
		}
		/* 近坡曲线（左高右低经典 Bliss 弧度） */
		s16 t3 = x - 36;
		s16 h_near = 96 + (t3 * t3) / 1450;
		if (h_near < TASKBAR_Y) {
			s16 depth = TASKBAR_Y - h_near;
			UiFillRect(buffer, x, h_near, 1, depth > 8 ? 8 : depth, XP_HILL_MID);
			if (depth > 8) {
				UiFillRect(buffer, x, h_near + 8, 1, depth > 22 ? 14 : depth - 8, XP_HILL_DARK);
			}
			if (depth > 22) {
				UiFillRect(buffer, x, h_near + 22, 1, depth - 22, XP_HILL_SHADOW);
			}
		}
	}
}

IWRAM_CODE ARM_CODE static void UiDrawBlissWallpaper(volatile u16 *buffer) {
	if (sBlissCacheReady) {
		CpuFastSet(sBlissCache, (void *)buffer, COPY32 | BLISS_CACHE_WORDS);
	} else {
		UiBuildBlissWallpaper(buffer);
	}
}

/* 迷你 XP 快捷方式白底弯箭头徽标（7×7）。 */
static void UiDrawShortcutBadge(volatile u16 *buffer, s16 x, s16 y) {
	UiFillRect(buffer, x, y, 7, 7, XP_WHITE);
	UiDrawOutline(buffer, x, y, 7, 7, XP_BLACK);
	UiDrawPixel(buffer, x + 2, y + 4, XP_SHORTCUT_BLUE);
	UiDrawPixel(buffer, x + 3, y + 3, XP_SHORTCUT_BLUE);
	UiDrawPixel(buffer, x + 4, y + 2, XP_SHORTCUT_BLUE);
	UiFillRect(buffer, x + 2, y + 2, 3, 1, XP_SHORTCUT_BLUE);
	UiFillRect(buffer, x + 4, y + 2, 1, 3, XP_SHORTCUT_BLUE);
}

/* 无封面时绘制像素风 GBA 卡带桌面图标。 */
static void UiDrawFallbackCartIcon(volatile u16 *buffer, s16 x, s16 y, u16 item_index) {
	static const u8 palette_idx[3] = { XP_ICON_CART_0, XP_ICON_CART_1, XP_ICON_CART_2 };
	u8 accent = palette_idx[item_index % 3];
	UiFillRect(buffer, x + 3, y + 5, 32, 30, XP_GRAY_LIGHT);
	UiFillRect(buffer, x + 3, y + 3, 32, 4, XP_GRAY_BORDER);
	UiDrawOutline(buffer, x + 2, y + 3, 34, 32, XP_BLACK);
	UiFillRect(buffer, x + 6, y + 9, 26, 17, accent);
	UiFillRect(buffer, x + 6, y + 9, 26, 3, XP_WHITE);
	UiDrawOutline(buffer, x + 6, y + 9, 26, 17, XP_TEXT_DARK);
	/* 卡带底部握纹与标识条 */
	UiFillRect(buffer, x + 8, y + 29, 22, 3, XP_GRAY_BORDER);
	UiFillRect(buffer, x + 10, y + 15, 18, 6, XP_WHITE);
	UiFillRect(buffer, x + 12, y + 17, 14, 2, accent);
}

/* 经典白底黑边像素鼠标指针。 */
static void UiDrawCursorArrow(volatile u16 *buffer, s16 x, s16 y) {
	for (s16 r = 0; r < 14; r++) {
		const char *row = sCursorBitmap[r];
		for (s16 c = 0; c < 10; c++) {
			if (row[c] == 'X') UiDrawPixel(buffer, x + c, y + r, XP_BLACK);
			else if (row[c] == 'W') UiDrawPixel(buffer, x + c, y + r, XP_WHITE);
		}
	}
}

static BOOL UiIsCjk(u16 ch) {
	return (ch >= 0x3400 && ch <= 0x4DBF) || (ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0xF900 && ch <= 0xFAFF);
}

/* 构建单条桌面图标标签的字形索引与横坐标缓存（每字仅扫描 1 次 CMAP）。 */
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

/* 绘制缓存的桌面图标标签（同页移动零 CMAP 扫描、零 VRAM 后处理）。 */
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
		UiFillRect(buffer, box_x, box_y, box_w, box_h, XP_SELECT_BLUE);
		UiDrawOutline(buffer, box_x, box_y, box_w, box_h, XP_SELECT_BORDER);
	}

	for (u8 i = 0; i < entry->line_count; i++) {
		s16 tx = cell_x + (DESK_CELL_W - (s16)entry->widths[i]) / 2;
		s16 ty = label_y + i * row_h;
		if (ty + 8 >= TASKBAR_Y) break;
		DrawGlyphRunClipped(
			tx, (u8)ty,
			entry->glyph_indices[i], entry->glyph_x[i], entry->counts[i],
			font, buffer, cell_x, cell_x + DESK_CELL_W,
			XP_WHITE, !selected, XP_BLACK
		);
	}
}

IWRAM_CODE ARM_CODE static void UiDrawDesktopIcon(volatile u16 *buffer, s16 cell_x, s16 cell_y, u16 item_index, u16 entry_slot, const ItemConfig *item, const DeskLabelCacheEntry *label, BOOL selected) {
	s16 ix = cell_x + DESK_ICON_OX;
	s16 iy = cell_y + DESK_ICON_OY;

	/* 柔和投影与选中蓝框 */
	UiFillRect(buffer, ix + 2, iy + 2, DESK_ICON_SIZE, DESK_ICON_SIZE, XP_BLACK);
	if (selected) {
		UiFillRect(buffer, ix - 2, iy - 2, DESK_ICON_SIZE + 4, DESK_ICON_SIZE + 4, XP_SELECT_BLUE);
		UiDrawOutline(buffer, ix - 3, iy - 3, DESK_ICON_SIZE + 6, DESK_ICON_SIZE + 6, XP_SELECT_BORDER);
	}

	const u8 *cover = UiGetItemCover(item, entry_slot);
	if (cover != NULL) {
		UiBlitCover38(buffer, ix, iy, cover);
		UiDrawOutline(buffer, ix - 1, iy - 1, DESK_ICON_SIZE + 2, DESK_ICON_SIZE + 2, selected ? XP_WHITE : XP_BLACK);
	} else {
		UiDrawFallbackCartIcon(buffer, ix, iy, item_index);
	}

	/* 左下角迷你 XP 快捷方式弯箭头 */
	UiDrawShortcutBadge(buffer, ix, iy + DESK_ICON_SIZE - 7);
	UiDrawDesktopLabel(buffer, cell_x, cell_y, label, selected);
}

/* ---------------- Luna Blue 底部任务栏 ---------------- */
static void UiDrawTaskbar(volatile u16 *buffer, const UiDesktopView *view, const ItemConfig *selected_item) {
	/* 任务栏顶部高光 + 三段蓝色渐变 */
	UiFillRect(buffer, 0, TASKBAR_Y, SCREEN_WIDTH, 1, XP_SELECT_BORDER);
	UiFillRect(buffer, 0, TASKBAR_Y + 1, SCREEN_WIDTH, 3, XP_LUNA_TOP);
	UiFillRect(buffer, 0, TASKBAR_Y + 4, SCREEN_WIDTH, 11, XP_LUNA_MID);
	UiFillRect(buffer, 0, TASKBAR_Y + 15, SCREEN_WIDTH, 3, XP_LUNA_DARK);

	/* 左侧经典绿色「开始」按钮 */
	UiFillRect(buffer, 0, TASKBAR_Y, TASKBAR_START_W - 2, 1, XP_START_TOP);
	UiFillRect(buffer, 0, TASKBAR_Y + 1, TASKBAR_START_W - 1, 4, XP_START_TOP);
	UiFillRect(buffer, 0, TASKBAR_Y + 5, TASKBAR_START_W, 9, XP_START_MID);
	UiFillRect(buffer, 0, TASKBAR_Y + 14, TASKBAR_START_W - 1, 4, XP_START_DARK);
	UiFillRect(buffer, TASKBAR_START_W - 1, TASKBAR_Y + 2, 1, TASKBAR_H - 4, XP_START_BORDER);
	if (view->start_menu_open) {
		UiDrawOutline(buffer, 1, TASKBAR_Y + 1, TASKBAR_START_W - 2, TASKBAR_H - 2, XP_WHITE);
	}

	/* 迷你四色旗 + 开始文字 */
	UiFillRect(buffer, 5, TASKBAR_Y + 5, 4, 4, XP_RED);
	UiFillRect(buffer, 10, TASKBAR_Y + 5, 4, 4, XP_GREEN_READY);
	UiFillRect(buffer, 5, TASKBAR_Y + 10, 4, 4, XP_SKY_2);
	UiFillRect(buffer, 10, TASKBAR_Y + 10, 4, 4, XP_YELLOW);

	LoadFont(0);
	UiDrawUtf8Colored(
		buffer, 17, TASKBAR_Y + 1, ALIGN_LEFT,
		UiLanguageText("开始", "start"),
		XP_WHITE, TRUE, XP_START_BORDER
	);

	/* 中间活动窗口胶囊：显示当前选中游戏完整名 */
	UiFillRect(buffer, TASKBAR_TITLE_X, TASKBAR_Y + 3, TASKBAR_TITLE_W, 12, XP_LUNA_BTN);
	UiDrawOutline(buffer, TASKBAR_TITLE_X, TASKBAR_Y + 3, TASKBAR_TITLE_W, 12, XP_LUNA_DARK);
	if (selected_item != NULL && view->roms_total > 0) {
		LoadFont(selected_item->font);
		s16 clip_l = TASKBAR_TITLE_X + 4;
		s16 clip_r = TASKBAR_TITLE_X + TASKBAR_TITLE_W - 4;
		u16 tw = MeasureTextWidth(selected_item->title, selected_item->title_length, font);
		if (tw <= TASKBAR_TITLE_VIEW) {
			UiDrawStyledText(buffer, clip_l, TASKBAR_Y + 1, selected_item->title, selected_item->title_length, XP_WHITE, clip_l, clip_r, FALSE, XP_BLACK);
		} else {
			u16 off = view->title_scroll != NULL ? view->title_scroll->offset : 0;
			s16 fx = clip_l - off;
			UiDrawStyledText(buffer, fx, TASKBAR_Y + 1, selected_item->title, selected_item->title_length, XP_WHITE, clip_l, clip_r, FALSE, XP_BLACK);
			UiDrawStyledText(buffer, fx + tw + TITLE_SCROLL_GAP, TASKBAR_Y + 1, selected_item->title, selected_item->title_length, XP_WHITE, clip_l, clip_r, FALSE, XP_BLACK);
		}
	}

	/* 右侧淡蓝系统托盘（留足三位数 128/128 间距，避免压状态点） */
	UiFillRect(buffer, TASKBAR_TRAY_X, TASKBAR_Y + 1, TASKBAR_TRAY_W, TASKBAR_H - 1, XP_TRAY_MID);
	UiFillRect(buffer, TASKBAR_TRAY_X, TASKBAR_Y + 1, TASKBAR_TRAY_W, 3, XP_TRAY_TOP);
	UiFillRect(buffer, TASKBAR_TRAY_X, TASKBAR_Y + 1, 1, TASKBAR_H - 1, XP_LUNA_DARK);

	/* 迷你小喇叭 */
	UiFillRect(buffer, 179, TASKBAR_Y + 8, 2, 4, XP_WHITE);
	UiFillRect(buffer, 181, TASKBAR_Y + 7, 1, 6, XP_WHITE);
	UiFillRect(buffer, 182, TASKBAR_Y + 6, 1, 8, XP_WHITE);
	if (view->sound_enabled) {
		UiDrawPixel(buffer, 184, TASKBAR_Y + 8, XP_WHITE);
		UiDrawPixel(buffer, 184, TASKBAR_Y + 11, XP_WHITE);
	} else {
		UiDrawPixel(buffer, 184, TASKBAR_Y + 7, XP_RED);
		UiDrawPixel(buffer, 185, TASKBAR_Y + 8, XP_RED);
		UiDrawPixel(buffer, 184, TASKBAR_Y + 11, XP_RED);
		UiDrawPixel(buffer, 185, TASKBAR_Y + 10, XP_RED);
	}

	u8 tone_color = XP_GREEN_READY;
	if (view->status_tone == UI_STATUS_BUSY) tone_color = XP_YELLOW;
	if (view->status_tone == UI_STATUS_ERROR) tone_color = XP_RED;
	UiFillRect(buffer, 188, TASKBAR_Y + 8, 4, 4, tone_color);

	char counter[16];
	sniprintf(
		counter, sizeof(counter), "%02u/%02u",
		(unsigned int)(view->roms_total == 0 ? 0 : view->selected_index + 1),
		(unsigned int)view->roms_total
	);
	LoadFont(0);
	UiDrawUtf8Colored(buffer, 3, TASKBAR_Y + 1, ALIGN_RIGHT, counter, XP_WHITE, FALSE, XP_BLACK);
}

/* ---------------- 经典双栏「开始」菜单 ---------------- */
static void UiDrawStartMenu(volatile u16 *buffer, const UiDesktopView *view) {
	s16 mx = 0, my = 20, mw = 166, mh = 122;
	/* 外阴影与 Luna 圆角框 */
	UiFillRect(buffer, mx + mw, my + 2, 2, mh - 2, XP_BLACK);
	UiFillRect(buffer, mx, my, mw, mh, XP_LUNA_MID);
	UiFillRect(buffer, mx + 2, my + 24, 82, 78, XP_WHITE);
	UiFillRect(buffer, mx + 84, my + 24, 80, 78, XP_MENU_SIDE);
	UiFillRect(buffer, mx + 84, my + 24, 1, 78, XP_SELECT_BORDER);

	/* 顶部用户信息条 + 橙线 */
	UiFillRect(buffer, mx + 2, my + 2, mw - 4, 20, XP_TITLE_LIGHT);
	UiFillRect(buffer, mx + 2, my + 22, mw - 4, 2, XP_ORANGE);
	UiFillRect(buffer, mx + 6, my + 4, 16, 16, XP_WHITE);
	UiFillRect(buffer, mx + 7, my + 5, 14, 14, XP_YELLOW);
	UiFillRect(buffer, mx + 10, my + 8, 3, 3, XP_ORANGE);
	UiFillRect(buffer, mx + 15, my + 12, 3, 3, XP_ORANGE);
	LoadFont(0);
	UiDrawUtf8Colored(buffer, mx + 26, my + 4, ALIGN_LEFT, "ChisLightyear", XP_WHITE, TRUE, XP_TITLE_DARK);

	for (u8 r = 0; r < 4; r++) {
		s16 ry = my + 27 + r * 18;
		BOOL sel = (view->start_menu_col == 0 && view->start_menu_row == r);
		if (sel) UiFillRect(buffer, mx + 4, ry, 78, 16, XP_SELECT_BLUE);
		const char *label = "";
		if (r == 0) label = UiLanguageText("开始游戏", "Run Game");
		else if (r == 1) label = UiLanguageText("重播开机", "Replay Boot");
		else if (r == 2) label = view->sound_enabled ? UiLanguageText("音效: 开", "Sound: ON") : UiLanguageText("音效: 关", "Sound: OFF");
		else label = UiLanguageText("语言: 中文", "Lang: English");
		UiDrawUtf8Colored(buffer, mx + 7, ry, ALIGN_LEFT, label, sel ? XP_WHITE : XP_TEXT_DARK, FALSE, XP_BLACK);
	}
	for (u8 r = 0; r < 3; r++) {
		s16 ry = my + 27 + r * 20;
		BOOL sel = (view->start_menu_col == 1 && view->start_menu_row == r);
		if (sel) UiFillRect(buffer, mx + 86, ry, 76, 17, XP_SELECT_BLUE);
		const char *label = "";
		if (r == 0) label = UiLanguageText("我的电脑", "My Computer");
		else if (r == 1) label = UiLanguageText("空间映射", "Disk Map");
		else label = UiLanguageText("关于系统", "About XP");
		UiDrawUtf8Colored(buffer, mx + 90, ry, ALIGN_LEFT, label, sel ? XP_WHITE : XP_TITLE_DARK, FALSE, XP_BLACK);
	}

	/* 底部操作栏：休眠 / 重启 */
	UiFillRect(buffer, mx + 2, my + 102, mw - 4, 18, XP_LUNA_DARK);
	BOOL sel_sleep = (view->start_menu_col == 0 && view->start_menu_row == 4);
	BOOL sel_reset = (view->start_menu_col == 1 && view->start_menu_row == 3);
	if (sel_sleep) UiFillRect(buffer, mx + 12, my + 104, 66, 14, XP_SELECT_BLUE);
	if (sel_reset) UiFillRect(buffer, mx + 88, my + 104, 66, 14, XP_SELECT_BLUE);
	UiFillRect(buffer, mx + 16, my + 107, 8, 8, XP_YELLOW);
	UiDrawUtf8Colored(buffer, mx + 28, my + 103, ALIGN_LEFT, UiLanguageText("休眠", "Stand By"), XP_WHITE, FALSE, XP_BLACK);
	UiFillRect(buffer, mx + 92, my + 107, 8, 8, XP_RED);
	UiDrawUtf8Colored(buffer, mx + 104, my + 103, ALIGN_LEFT, UiLanguageText("重启", "Restart"), XP_WHITE, FALSE, XP_BLACK);
}

/* ---------------- 经典 XP 窗口（我的电脑 / 空间映射 / 关于 / 休眠） ---------------- */
static void UiDrawXpWindowFrame(volatile u16 *buffer, s16 x, s16 y, s16 w, s16 h, const char *title) {
	UiFillRect(buffer, x + 2, y + 2, w, h, XP_BLACK);
	UiFillRect(buffer, x, y, w, h, XP_LUNA_MID);
	UiFillRect(buffer, x + 2, y + 2, w - 4, 16, XP_TITLE_LIGHT);
	UiFillRect(buffer, x + 2, y + 18, w - 4, h - 20, XP_PANEL_CREAM);
	/* 右上角红底白 X 关闭按钮 */
	UiFillRect(buffer, x + w - 16, y + 4, 12, 12, XP_RED);
	UiDrawOutline(buffer, x + w - 16, y + 4, 12, 12, XP_WHITE);
	UiDrawPixel(buffer, x + w - 12, y + 8, XP_WHITE);
	UiDrawPixel(buffer, x + w - 9, y + 8, XP_WHITE);
	UiDrawPixel(buffer, x + w - 11, y + 9, XP_WHITE);
	UiDrawPixel(buffer, x + w - 10, y + 9, XP_WHITE);
	UiDrawPixel(buffer, x + w - 11, y + 10, XP_WHITE);
	UiDrawPixel(buffer, x + w - 10, y + 10, XP_WHITE);
	UiDrawPixel(buffer, x + w - 12, y + 11, XP_WHITE);
	UiDrawPixel(buffer, x + w - 9, y + 11, XP_WHITE);

	LoadFont(0);
	UiDrawUtf8Colored(buffer, x + 7, y + 2, ALIGN_LEFT, title, XP_WHITE, TRUE, XP_TITLE_DARK);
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

u8 UiMapMaxScrollRow(u16 bucket_count) {
	u8 columns = bucket_count <= 64 ? 16 : 32;
	u8 rows = (bucket_count + columns - 1) / columns;
	return rows > UI_MAP_VISIBLE_ROWS ? rows - UI_MAP_VISIBLE_ROWS : 0;
}

static void UiDrawXpWindowContent(volatile u16 *buffer, const UiDesktopView *view) {
	char line[64];
	const CartridgeProfile *c = view->cartridge;

	if (view->window == UI_WINDOW_MY_COMPUTER) {
		UiDrawXpWindowFrame(buffer, 10, 12, 220, 118, UiLanguageText("我的电脑 - 卡带属性", "My Computer - Cartridge"));
		LoadFont(0);
		sniprintf(line, sizeof(line), "%s: %s", UiLanguageText("NOR型号", "NOR Model"), UiNorModelText(c));
		UiDrawUtf8Colored(buffer, 18, 33, ALIGN_LEFT, line, XP_TEXT_DARK, FALSE, XP_BLACK);
		BOOL ausar = (c != NULL && c->backend == CART_BACKEND_AUSAR);
		if (ausar)
			sniprintf(line, sizeof(line), "%s: CHDR (USB)", UiLanguageText("映射容量", "Map Size"));
		else if (c != NULL && c->device_capacity_bytes != 0)
			sniprintf(line, sizeof(line), "%s: %u MiB", UiLanguageText("映射容量", "Map Size"), (unsigned int)(c->device_capacity_bytes >> 20));
		else
			sniprintf(line, sizeof(line), "%s: %s", UiLanguageText("映射容量", "Map Size"), UiLanguageText("未知", "Unknown"));
		UiDrawUtf8Colored(buffer, 18, 47, ALIGN_LEFT, line, XP_TEXT_DARK, FALSE, XP_BLACK);
		const char *layout = UiLanguageText("未知", "Unknown");
		if (c != NULL) {
			if (c->backend == CART_BACKEND_AUSAR) layout = "Ausar CHDR";
			else if (c->backend == CART_BACKEND_UNIVERSAL) layout = "UMMF + WLMI v2";
			else if (c->backend == CART_BACKEND_WL) layout = "WLMI v2";
			else if (c->backend == CART_BACKEND_LEGACY) layout = "Legacy";
		}
		sniprintf(line, sizeof(line), "%s: %s", UiLanguageText("目录格式", "Layout"), layout);
		UiDrawUtf8Colored(buffer, 18, 61, ALIGN_LEFT, line, XP_TEXT_DARK, FALSE, XP_BLACK);
		sniprintf(line, sizeof(line), "%s: %u  %s: %u KiB",
			UiLanguageText("游戏数", "Games"), (unsigned int)view->roms_total,
			UiLanguageText("扇区", "Sector"), (unsigned int)(c != NULL ? c->flash_sector_size >> 10 : 0));
		UiDrawUtf8Colored(buffer, 18, 75, ALIGN_LEFT, line, XP_TEXT_DARK, FALSE, XP_BLACK);
		if (view->selected_item != NULL && view->selected_item->save_type != SRAM_NONE) {
			char slot_buf[24];
			sniprintf(slot_buf, sizeof(slot_buf), UiLanguageText("槽位 %02u", "Slot %02u"), (unsigned int)view->selected_item->save_index + 1);
			sniprintf(line, sizeof(line), "%s: %s", UiLanguageText("当前存档", "Cur Save"), slot_buf);
		} else {
			sniprintf(line, sizeof(line), "%s: %s", UiLanguageText("当前存档", "Cur Save"), UiLanguageText("无存档", "None"));
		}
		UiDrawUtf8Colored(buffer, 18, 89, ALIGN_LEFT, line, XP_TEXT_DARK, FALSE, XP_BLACK);
		UiDrawUtf8Colored(buffer, 18, 108, ALIGN_LEFT, UiLanguageText("按 B 返回桌面", "Press B to close"), XP_GRAY_TEXT, FALSE, XP_BLACK);
	} else if (view->window == UI_WINDOW_STORAGE_MAP) {
		UiDrawXpWindowFrame(buffer, 8, 10, 224, 122, UiLanguageText("磁盘空间映射", "Disk Storage Map"));
		LoadFont(0);
		if (view->bucket_owners == NULL || view->bucket_count == 0) {
			UiDrawUtf8Colored(buffer, 0, 62, ALIGN_CENTER, UiLanguageText("缺少有效映射表", "No verified mapping table"), XP_TEXT_DARK, FALSE, XP_BLACK);
			UiDrawUtf8Colored(buffer, 0, 108, ALIGN_CENTER, UiLanguageText("按 B 返回桌面", "Press B to close"), XP_GRAY_TEXT, FALSE, XP_BLACK);
			return;
		}
		BOOL ausar = (c != NULL && c->backend == CART_BACKEND_AUSAR);
		/* 紧凑色块图例行 */
		UiFillRect(buffer, 28, 33, 6, 6, XP_YELLOW);
		UiDrawUtf8Colored(buffer, 37, 28, ALIGN_LEFT, UiLanguageText("系统", "SYS"), XP_TEXT_DARK, FALSE, XP_BLACK);
		UiFillRect(buffer, 88, 33, 6, 6, XP_GREEN_READY);
		UiDrawUtf8Colored(buffer, 97, 28, ALIGN_LEFT, UiLanguageText("游戏", "GAMES"), XP_TEXT_DARK, FALSE, XP_BLACK);
		UiFillRect(buffer, 152, 33, 6, 6, XP_WHITE);
		UiDrawOutline(buffer, 152, 33, 6, 6, XP_GRAY_BORDER);
		UiDrawUtf8Colored(buffer, 161, 28, ALIGN_LEFT, ausar ? UiLanguageText("未分配", "UNUSED") : UiLanguageText("空闲", "FREE"), XP_TEXT_DARK, FALSE, XP_BLACK);

		u8 cols = view->bucket_count <= 64 ? 16 : 32;
		u8 pitch = 176 / cols;
		u8 max_row = UiMapMaxScrollRow(view->bucket_count);
		u8 first_row = view->map_scroll_row > max_row ? max_row : view->map_scroll_row;
		u16 sys_c = 0, game_c = 0, free_c = 0;
		for (u16 b = 0; b < view->bucket_count; b++) {
			u16 owner = view->bucket_owners[b];
			if (owner == 0xFFFF) free_c++;
			else if (owner == 0xFFFE) sys_c++;
			else game_c++;
			u8 row = b / cols;
			if (row < first_row || row >= first_row + UI_MAP_VISIBLE_ROWS) continue;
			u8 col = b % cols;
			s16 bx = 42 + col * pitch;
			s16 by = 45 + (row - first_row) * 13;
			if (col == 0) {
				u16 row_end = b + cols;
				if (row_end > view->bucket_count) row_end = view->bucket_count;
				sniprintf(line, sizeof(line), "%uM", (unsigned int)row_end * 4);
				UiDrawUtf8Colored(buffer, 14, by - 2, ALIGN_LEFT, line, XP_TEXT_DARK, FALSE, XP_BLACK);
			}
			u8 clr = owner == 0xFFFF ? XP_WHITE : (owner == 0xFFFE ? XP_YELLOW : XP_GREEN_READY);
			UiFillRect(buffer, bx, by, pitch - 1, 9, clr);
			if (owner == 0xFFFF) UiDrawOutline(buffer, bx, by, pitch - 1, 9, XP_GRAY_BORDER);
		}
		if (max_row > 0) {
			u8 rows = max_row + UI_MAP_VISIBLE_ROWS;
			u8 thumb_h = 48 * UI_MAP_VISIBLE_ROWS / rows;
			if (thumb_h < 6) thumb_h = 6;
			UiFillRect(buffer, 224, 45, 2, 48, XP_GRAY_BORDER);
			UiFillRect(buffer, 224, 45 + (48 - thumb_h) * first_row / max_row, 2, thumb_h, XP_TITLE_LIGHT);
		}
		if (ausar) {
			sniprintf(line, sizeof(line), UiLanguageText("系统 %uM  游戏 %uM", "SYS %uM  GAMES %uM"),
				(unsigned int)sys_c * 4, (unsigned int)game_c * 4);
		} else {
			sniprintf(line, sizeof(line), UiLanguageText("系统 %uM  游戏 %uM  空闲 %uM", "SYS %uM  GAMES %uM  FREE %uM"),
				(unsigned int)sys_c * 4, (unsigned int)game_c * 4, (unsigned int)free_c * 4);
		}
		UiDrawUtf8Colored(buffer, 0, 99, ALIGN_CENTER, line, XP_TEXT_DARK, FALSE, XP_BLACK);
		UiDrawUtf8Colored(buffer, 0, 113, ALIGN_CENTER,
			max_row ? UiLanguageText("上下滚动  B 返回", "UP/DN Scroll  B Close") : UiLanguageText("按 B 返回桌面", "Press B to close"),
			XP_GRAY_TEXT, FALSE, XP_BLACK);
	} else if (view->window == UI_WINDOW_ABOUT) {
		UiDrawXpWindowFrame(buffer, 18, 18, 204, 106, UiLanguageText("关于 Nindows", "About Nindows"));
		UiFillRect(buffer, 20, 36, 200, 28, XP_TITLE_LIGHT);
		UiFillRect(buffer, 20, 64, 200, 2, XP_ORANGE);
		UiDrawNindowsFlag(buffer, 42, 50, 1, XP_RED, XP_ORANGE, XP_GREEN_READY, XP_GREEN_READY, XP_SKY_2, XP_SKY_3, XP_YELLOW, XP_YELLOW);
		UiDrawBigText(buffer, 62, 44, "Nindows XP", XP_WHITE, 1, TRUE, XP_TITLE_DARK);
		LoadFont(0);
		UiDrawUtf8Colored(buffer, 28, 70, ALIGN_LEFT, UiLanguageText("Nindows XP 专业版", "Nindows XP Professional"), XP_TEXT_DARK, FALSE, XP_BLACK);
		UiDrawUtf8Colored(buffer, 28, 86, ALIGN_LEFT, UiLanguageText("ChisLightyear 多合一合卡版", "ChisLightyear Multicart Edition"), XP_GRAY_TEXT, FALSE, XP_BLACK);
		UiDrawUtf8Colored(buffer, 28, 104, ALIGN_LEFT, UiLanguageText("按 B 返回桌面", "Press B to close"), XP_TITLE_DARK, FALSE, XP_BLACK);
	} else if (view->window == UI_WINDOW_SLEEP) {
		UiDrawXpWindowFrame(buffer, 36, 34, 168, 76, UiLanguageText("休眠模式", "Stand By"));
		LoadFont(0);
		UiDrawUtf8Colored(buffer, 0, 60, ALIGN_CENTER, UiLanguageText("进入低功耗休眠？", "Enter low-power sleep?"), XP_TEXT_DARK, FALSE, XP_BLACK);
		UiDrawUtf8Colored(buffer, 0, 84, ALIGN_CENTER, UiLanguageText("A 休眠    B 取消", "A Sleep    B Cancel"), XP_TITLE_DARK, FALSE, XP_BLACK);
	} else if (view->window == UI_WINDOW_LAUNCHING) {
		UiDrawXpWindowFrame(buffer, 46, 46, 148, 56, "Nindows XP");
		LoadFont(0);
		UiDrawUtf8Colored(buffer, 0, 72, ALIGN_CENTER, UiLanguageText("正在启动...", "Starting..."), XP_TEXT_DARK, FALSE, XP_BLACK);
	} else if (view->window == UI_WINDOW_ERROR) {
		UiDrawXpWindowFrame(buffer, 16, 36, 208, 74, UiLanguageText("启动错误", "Launch Error"));
		/* 经典 XP 红色圆形叉号错误图标 */
		UiFillCircle(buffer, 34, 70, 9, XP_RED);
		UiFillRect(buffer, 31, 67, 2, 2, XP_WHITE);
		UiFillRect(buffer, 35, 67, 2, 2, XP_WHITE);
		UiFillRect(buffer, 33, 69, 2, 2, XP_WHITE);
		UiFillRect(buffer, 31, 71, 2, 2, XP_WHITE);
		UiFillRect(buffer, 35, 71, 2, 2, XP_WHITE);
		LoadFont(0);
		UiDrawUtf8Colored(
			buffer, 50, 62, ALIGN_LEFT,
			view->error_text != NULL ? view->error_text : UiLanguageText("启动失败", "Game launch failed"),
			XP_TEXT_DARK, FALSE, XP_BLACK
		);
		UiDrawUtf8Colored(buffer, 0, 89, ALIGN_CENTER, UiLanguageText("按 B 返回桌面", "Press B to close"), XP_TITLE_DARK, FALSE, XP_BLACK);
	}
}

/* ---------------- 主桌面渲染入口 ---------------- */
IWRAM_CODE ARM_CODE void UiRenderDesktop(const UiDesktopView *view) {
	volatile u16 *buffer = UiBackBuffer();
	UiDrawBlissWallpaper(buffer);

	ItemConfig selected_item;
	const ItemConfig *selected_ptr = NULL;
	if (view->roms_total > 0) {
		u16 page_start = (view->selected_index / UI_DESKTOP_PAGE_SIZE) * UI_DESKTOP_PAGE_SIZE;
		u16 page_end = page_start + UI_DESKTOP_PAGE_SIZE;
		if (page_end > view->roms_total) page_end = view->roms_total;

		if (!sDeskLabelCache.valid ||
			sDeskLabelCache.itemlist_offset != view->itemlist_offset ||
			sDeskLabelCache.page_start != page_start ||
			sDeskLabelCache.roms_total != view->roms_total) {
			sDeskLabelCache.itemlist_offset = view->itemlist_offset;
			sDeskLabelCache.page_start = page_start;
			sDeskLabelCache.roms_total = view->roms_total;
			sDeskLabelCache.valid = TRUE;
			for (u16 idx = page_start; idx < page_end; idx++) {
				ItemConfig item;
				memcpy(&item, view->itemlist + view->itemlist_offset + ITEM_CONFIG_SIZE * idx, sizeof(item));
				UiBuildDeskLabelEntry(&sDeskLabelCache.entries[idx - page_start], &item);
			}
		}

		for (u16 idx = page_start; idx < page_end; idx++) {
			u8 local = (u8)(idx - page_start);
			u8 col = local % UI_DESKTOP_COLS;
			u8 row = local / UI_DESKTOP_COLS;
			s16 cx = DESK_ORIGIN_X + col * DESK_CELL_W;
			s16 cy = DESK_ORIGIN_Y + row * DESK_CELL_H;

			ItemConfig item;
			memcpy(&item, view->itemlist + view->itemlist_offset + ITEM_CONFIG_SIZE * idx, sizeof(item));
			BOOL sel = (idx == view->selected_index);
			if (sel) {
				selected_item = item;
				selected_ptr = &selected_item;
			}
			u16 slot = (u16)(view->itemlist_offset / ITEM_CONFIG_SIZE + idx);
			UiDrawDesktopIcon(buffer, cx, cy, idx, slot, &item, &sDeskLabelCache.entries[local], sel && !view->start_menu_open && view->window == UI_WINDOW_NONE);
		}

		/* 在当前选中图标右下角绘制经典 XP 鼠标箭头 */
		if (!view->start_menu_open && view->window == UI_WINDOW_NONE) {
			u8 local = (u8)(view->selected_index - page_start);
			s16 cx = DESK_ORIGIN_X + (local % UI_DESKTOP_COLS) * DESK_CELL_W + DESK_ICON_OX + DESK_ICON_SIZE - 4;
			s16 cy = DESK_ORIGIN_Y + (local / UI_DESKTOP_COLS) * DESK_CELL_H + DESK_ICON_OY + DESK_ICON_SIZE - 6;
			UiDrawCursorArrow(buffer, cx, cy);
		}
	} else {
		LoadFont(0);
		if (view->status_text != NULL && view->status_length > 0) {
			UiDrawStyledText(buffer, 12, 62, (u16 *)view->status_text, view->status_length, XP_WHITE, 0, SCREEN_WIDTH, TRUE, XP_BLACK);
		} else {
			UiDrawUtf8Colored(buffer, 0, 62, ALIGN_CENTER, UiLanguageText("桌面暂无游戏", "NO GAMES ON DESKTOP"), XP_WHITE, TRUE, XP_BLACK);
		}
	}

	if (view->window != UI_WINDOW_NONE) {
		UiDrawXpWindowContent(buffer, view);
	} else if (view->start_menu_open) {
		UiDrawStartMenu(buffer, view);
	}
	UiDrawTaskbar(buffer, view, selected_ptr);
	sPendingPaletteMode = 3;
}
