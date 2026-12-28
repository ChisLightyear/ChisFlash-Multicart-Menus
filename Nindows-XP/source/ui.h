#ifndef UI_H_
#define UI_H_

#include <gba_base.h>

#include "main.h"

#define UI_DESKTOP_COLS       4
#define UI_DESKTOP_ROWS       2
#define UI_DESKTOP_PAGE_SIZE  (UI_DESKTOP_COLS * UI_DESKTOP_ROWS)
#define UI_MAP_VISIBLE_ROWS   4

typedef enum UiStatusTone_
{
	UI_STATUS_NORMAL = 0,
	UI_STATUS_BUSY,
	UI_STATUS_ERROR
} UiStatusTone;

typedef enum UiScreenMode_
{
	UI_SCREEN_BOOT = 0,
	UI_SCREEN_WELCOME,
	UI_SCREEN_DESKTOP
} UiScreenMode;

typedef enum UiWindowKind_
{
	UI_WINDOW_NONE = 0,
	UI_WINDOW_MY_COMPUTER,
	UI_WINDOW_STORAGE_MAP,
	UI_WINDOW_ABOUT,
	UI_WINDOW_SLEEP,
	UI_WINDOW_LAUNCHING,
	UI_WINDOW_ERROR
} UiWindowKind;

typedef struct UiTitleScroll_
{
	u16 frame;
	u16 offset;
} UiTitleScroll;

typedef struct UiDesktopView_
{
	const u8 *itemlist;
	u16 itemlist_offset;
	u16 roms_total;
	u16 selected_index;
	const ItemConfig *selected_item;
	const u16 *status_text;
	u8 status_length;
	const char *error_text;
	UiStatusTone status_tone;
	const UiTitleScroll *title_scroll;
	BOOL start_menu_open;
	u8 start_menu_col;
	u8 start_menu_row;
	BOOL sound_enabled;
	BOOL english;
	UiWindowKind window;
	const CartridgeProfile *cartridge;
	const u16 *bucket_owners;
	u16 bucket_count;
	u8 map_scroll_row;
} UiDesktopView;

void UiInitialize(void);
void UiSetLanguage(BOOL english);
BOOL UiIsEnglish(void);
const char *UiLanguageText(const char *chinese, const char *english);
void UiTitleScrollInitialize(UiTitleScroll *scroll);
BOOL UiTitleScrollAdvance(UiTitleScroll *scroll, const ItemConfig *item);
u8 UiMapMaxScrollRow(u16 bucket_count);

void UiRenderBootScreen(u16 frame);
void UiRenderWelcomeScreen(u16 frame);
IWRAM_CODE ARM_CODE void UiRenderDesktop(const UiDesktopView *view);
void UiPresent(void);

#endif
