/*
Nindows XP - ChisFlash GBA 多合一复古桌面菜单
基于 Lesserkuma / ZaindORp 开源框架扩展
*/

#include <gba.h>
#include <gba_input.h>
#include <gba_interrupt.h>
#include <stdio.h>
#include <string.h>

#include "audio.h"
#include "flash.h"
#include "font.h"
#include "main.h"
#include "ui.h"
#include "version.h"

#define MENU_NAV_KEYS (KEY_LEFT | KEY_RIGHT | KEY_UP | KEY_DOWN)
#define MENU_ALL_KEYS 0x03FF
#define MENU_REPEAT_INITIAL_DELAY 22
#define MENU_REPEAT_INTERVAL 7

#define BOOT_SCREEN_FRAMES    90
#define WELCOME_SCREEN_FRAMES 90

extern u8 *itemlist;
extern u16 itemlist_offset;
extern u32 flash_sector_size;
extern u32 flash_status_sector_offset;

ItemConfig sItemConfig;
FlashStatus sFlashStatus;
EWRAM_BSS static u16 sBucketOwners[WL_BUCKET_COUNT];
static u16 sBucketCount;

static volatile u16 sInputHeld;
static volatile u16 sInputPressed;
static volatile u16 sNavigationEvents;
static volatile u16 sNavigationRepeatEvents;
static u8 sNavigationRepeatTimer;

static void MenuWakeInterrupt(void) {
}

static void MenuVBlankInput(void) {
	AudioVBlank();
	u16 held = (~REG_KEYINPUT) & MENU_ALL_KEYS;
	u16 pressed = held & ~sInputHeld;
	sInputHeld = held;
	sInputPressed |= pressed;

	u16 nav_held = held & MENU_NAV_KEYS;
	u16 nav_pressed = pressed & MENU_NAV_KEYS;
	if (nav_pressed != 0) {
		sNavigationEvents |= nav_pressed;
		sNavigationRepeatTimer = MENU_REPEAT_INITIAL_DELAY;
	} else if (nav_held != 0) {
		if (sNavigationRepeatTimer > 0) sNavigationRepeatTimer--;
		if (sNavigationRepeatTimer == 0) {
			sNavigationEvents |= nav_held;
			sNavigationRepeatEvents |= nav_held;
			sNavigationRepeatTimer = MENU_REPEAT_INTERVAL;
		}
	} else {
		sNavigationRepeatTimer = 0;
	}
}

static void MenuWaitForVBlank(void) {
	VBlankIntrWait();
	AudioFrame();
}

static void ReadMenuInput(u16 *held, u16 *pressed, u16 *nav_events, u16 *nav_repeat) {
	u16 ime = REG_IME;
	REG_IME = 0;
	*held = sInputHeld;
	*pressed = sInputPressed;
	*nav_events = sNavigationEvents;
	*nav_repeat = sNavigationRepeatEvents;
	sInputPressed = 0;
	sNavigationEvents = 0;
	sNavigationRepeatEvents = 0;
	REG_IME = ime;
}

static u16 GetAbsoluteEntrySlot(u16 group_offset_bytes, u16 visible_index) {
	return (group_offset_bytes / ITEM_CONFIG_SIZE) + visible_index;
}

static void LoadFlashStatusOrDefaults(u16 roms_total) {
	memcpy(&sFlashStatus, (void *)(AGB_ROM + flash_status_sector_offset * flash_sector_size), sizeof(sFlashStatus));
	if ((sFlashStatus.magic != MAGIC_FLASH_STATUS) || (sFlashStatus.last_boot_menu_index >= roms_total)) {
		if (sFlashStatus.magic != MAGIC_FLASH_STATUS) {
			sFlashStatus.battery_present = 1;
		}
		sFlashStatus.magic = MAGIC_FLASH_STATUS;
		sFlashStatus.version = 0;
		sFlashStatus.last_boot_menu_index = 0xFFFF;
		sFlashStatus.last_boot_save_index = 0xFF;
		sFlashStatus.last_boot_save_type = SRAM_NONE;
		sFlashStatus.sram_bank_type = 0;
	}
	if (sFlashStatus.settings_magic != MAGIC_MENU_SETTINGS) {
		sFlashStatus.settings_magic = MAGIC_MENU_SETTINGS;
		/* 与 NS 完整版及 NS 精简版共用默认设置（含默认语言位）。 */
		sFlashStatus.settings_flags = MENU_SETTINGS_DEFAULT;
	}
	UiSetLanguage((sFlashStatus.settings_flags & MENU_SETTING_ENGLISH) != 0);
}

static const char *BootErrorText(u8 boot_failed) {
	if (boot_failed == BOOT_GAME_ERR_UNSUPPORTED_CART)
		return UiLanguageText("不支持此卡带", "Unsupported cartridge");
	if (boot_failed == BOOT_GAME_ERR_MAPPER_NO_RESPONSE)
		return UiLanguageText("映射器无响应", "Mapper not responding");
	if (boot_failed == BOOT_GAME_ERR_WL_METADATA)
		return UiLanguageText("缺少映射表", "Mapping table missing");
	if (boot_failed == BOOT_GAME_ERR_WL_RECORD)
		return UiLanguageText("映射记录无效", "Invalid mapping record");
	if (boot_failed == BOOT_GAME_ERR_IMAGE_METADATA)
		return UiLanguageText("镜像信息错误", "Invalid image metadata");
	if (boot_failed == BOOT_GAME_ERR_ENTRY_RANGE)
		return UiLanguageText("游戏目录错误", "Invalid game entry");
	return UiLanguageText("启动失败", "Game launch failed");
}

static void SetStatusText(char *ascii, u16 *unicode, const char *text, u8 *length) {
	sniprintf(ascii, 64, "%s", text);
	memset(unicode, 0, 64 * sizeof(u16));
	*length = Utf8ToUnicode(ascii, unicode, 64);
}

static void FlushDirtySettings(BOOL *settings_dirty) {
	if (!*settings_dirty) return;
	AudioShutdown();
	FlashStoreStatus(sFlashStatus);
	AudioInitialize();
	AudioSetEnabled((sFlashStatus.settings_flags & MENU_SETTING_SOUND) != 0);
	*settings_dirty = FALSE;
}

static void MenuEnterSleep(void) {
	AudioShutdown();
	REG_DISPCNT |= 0x0080;
	REG_KEYCNT = KEY_START | KEYIRQ_ENABLE | KEYIRQ_AND;
	REG_IF = IRQ_KEYPAD;
	irqEnable(IRQ_KEYPAD);
	Stop();
	irqDisable(IRQ_KEYPAD);
	REG_KEYCNT = 0;
	REG_DISPCNT &= ~0x0080;
	/* 同步按住状态并清零挂起事件，防止唤醒键 START 误弹出开始菜单。 */
	u16 ime = REG_IME;
	REG_IME = 0;
	sInputHeld = (~REG_KEYINPUT) & MENU_ALL_KEYS;
	sInputPressed = 0;
	sNavigationEvents = 0;
	sNavigationRepeatEvents = 0;
	sNavigationRepeatTimer = 0;
	REG_IME = ime;
	AudioInitialize();
	AudioSetEnabled((sFlashStatus.settings_flags & MENU_SETTING_SOUND) != 0);
}

static void RunBootSequence(void) {
	u16 held, pressed, nav, rep;
	/* 第一阶段：黑底四色旗 Nindows XP 加载画面 */
	for (u16 frame = 0; frame < BOOT_SCREEN_FRAMES; frame++) {
		UiRenderBootScreen(frame);
		MenuWaitForVBlank();
		UiPresent();
		ReadMenuInput(&held, &pressed, &nav, &rep);
		if (pressed & (KEY_A | KEY_START)) break;
	}

	/* 第二阶段：「欢迎使用」经典蓝屏 + 播放 Nindows XP 开机音效 */
	AudioPlayStartupChime();
	for (u16 frame = 0; frame < WELCOME_SCREEN_FRAMES; frame++) {
		if (frame == 0) {
			UiRenderWelcomeScreen(frame);
			MenuWaitForVBlank();
			UiPresent();
		} else {
			MenuWaitForVBlank();
		}
		ReadMenuInput(&held, &pressed, &nav, &rep);
		if (pressed & (KEY_A | KEY_START)) break;
	}
}

static void ShowFatalMenu(const char *message) {
	char status_ascii[64];
	u16 status_unicode[64];
	u8 status_length;
	SetStatusText(status_ascii, status_unicode, message, &status_length);
	UiDesktopView view = { 0 };
	view.status_text = status_unicode;
	view.status_length = status_length;
	view.status_tone = UI_STATUS_ERROR;
	view.english = UiIsEnglish();
	view.window = UI_WINDOW_ERROR;
	view.error_text = message;
	AudioPlay(UI_SOUND_ERROR);
	UiRenderDesktop(&view);
	MenuWaitForVBlank();
	UiPresent();
	while (1) MenuWaitForVBlank();
}

static u8 LaunchSelectedGame(
	const CartridgeProfile *cartridge,
	u16 roms_total,
	u16 selected_index,
	BOOL skip_save,
	const UiTitleScroll *title_scroll
) {
	UiDesktopView launching = {
		.itemlist = itemlist,
		.itemlist_offset = itemlist_offset,
		.roms_total = roms_total,
		.selected_index = selected_index,
		.selected_item = &sItemConfig,
		.status_tone = UI_STATUS_BUSY,
		.title_scroll = title_scroll,
		.sound_enabled = (sFlashStatus.settings_flags & MENU_SETTING_SOUND) != 0,
		.english = UiIsEnglish(),
		.window = UI_WINDOW_LAUNCHING,
		.cartridge = cartridge,
		.bucket_owners = sBucketCount ? sBucketOwners : NULL,
		.bucket_count = sBucketCount
	};
	UiRenderDesktop(&launching);
	MenuWaitForVBlank();
	UiPresent();

	sFlashStatus.last_boot_menu_index = selected_index;
	if (skip_save) sFlashStatus.last_boot_save_type = SRAM_NONE;
	AudioShutdown();
	u16 slot = GetAbsoluteEntrySlot(itemlist_offset, selected_index);
	u8 err = CartridgeCanLaunch(sItemConfig, slot)
		? BootGame(sItemConfig, sFlashStatus, slot)
		: BOOT_GAME_ERR_LAUNCH_FAILED;
	REG_IE = 1;
	AudioInitialize();
	AudioSetEnabled((sFlashStatus.settings_flags & MENU_SETTING_SOUND) != 0);
	if (err != 0) AudioPlay(UI_SOUND_ERROR);
	return err;
}

int main(void) {
	char status_ascii[64];
	u16 status_unicode[64];
	u8 status_length = 0;
	u16 roms_total = 0;
	u16 selected_index = 0;
	u16 kHeld = 0, kDown = 0, kHeld_boot = 0;
	UiTitleScroll title_scroll;
	u16 title_scroll_index = 0xFFFF;
	BOOL start_menu_open = FALSE;
	u8 start_col = 0;
	u8 start_row = 0;
	BOOL settings_dirty = FALSE;
	UiWindowKind window = UI_WINDOW_NONE;
	u8 map_scroll_row = 0;
	BOOL redraw = TRUE;
	u8 boot_failed = 0;

	irqInit();
	irqSet(IRQ_KEYPAD, MenuWakeInterrupt);
	/* 在启用 Direct Sound DMA 之前完成 NOR 芯片识别。 */
	CartridgeInitialize();
	AudioInitialize();
	irqSet(IRQ_VBLANK, MenuVBlankInput);
	irqEnable(IRQ_VBLANK);

	UiInitialize();
	const CartridgeProfile *cartridge = CartridgeGetProfile();
	if (cartridge->metadata_error) ShowFatalMenu(UiLanguageText("镜像信息错误", "IMAGE ERROR"));
	if (cartridge->backend == CART_BACKEND_NONE || cartridge->flash_type == 0)
		ShowFatalMenu(UiLanguageText("卡带识别失败", "CART ERROR"));
	u16 image_entry_count = cartridge->entry_count;
	ReadCartridgeBucketOwners(sBucketOwners, WL_BUCKET_COUNT, &sBucketCount);

	scanKeys();
	kHeld = keysHeld();
	sInputHeld = kHeld;
	kHeld_boot = kHeld;
	if (kHeld != 0) {
		BOOL found_keys = FALSE;
		for (u16 entry_slot = 0; entry_slot < image_entry_count; entry_slot++) {
			itemlist_offset = entry_slot * ITEM_CONFIG_SIZE;
			memcpy(&sItemConfig, itemlist + itemlist_offset, sizeof(sItemConfig));
			if (sItemConfig.keys == kHeld) { found_keys = TRUE; break; }
		}
		if (!found_keys) { kHeld = 0; itemlist_offset = 0; }
	}

	u16 group_start_slot = itemlist_offset / ITEM_CONFIG_SIZE;
	for (roms_total = 0; group_start_slot + roms_total < image_entry_count; roms_total++) {
		memcpy(&sItemConfig, itemlist + itemlist_offset + ITEM_CONFIG_SIZE * roms_total, sizeof(sItemConfig));
		if (sItemConfig.keys != kHeld) break;
	}

	LoadFlashStatusOrDefaults(roms_total);
	AudioSetEnabled((sFlashStatus.settings_flags & MENU_SETTING_SOUND) != 0);

	if (roms_total == 1) {
		u16 entry_slot = GetAbsoluteEntrySlot(itemlist_offset, 0);
		memcpy(&sItemConfig, itemlist + itemlist_offset, sizeof(sItemConfig));
		AudioShutdown();
		boot_failed = CartridgeCanLaunch(sItemConfig, entry_slot)
			? BootGame(sItemConfig, sFlashStatus, entry_slot)
			: BOOT_GAME_ERR_LAUNCH_FAILED;
		if (boot_failed != 0) {
			REG_IE = 1;
			AudioInitialize();
			AudioSetEnabled((sFlashStatus.settings_flags & MENU_SETTING_SOUND) != 0);
			AudioPlay(UI_SOUND_ERROR);
			window = UI_WINDOW_ERROR;
		}
	}

	/* 播放 Nindows XP 开机黑屏与欢迎界面（含开机音效）。 */
	if (roms_total != 1 || boot_failed != 0) {
		RunBootSequence();
	}

	if (roms_total == 0) {
		SetStatusText(status_ascii, status_unicode,
			cartridge->backend == CART_BACKEND_AUSAR
				? UiLanguageText("请通过 USB 添加游戏", "ADD GAMES VIA USB")
				: UiLanguageText("请先用合卡器添加游戏", "USE ROM BUILDER"),
			&status_length);
		UiDesktopView empty_view = { 0 };
		empty_view.status_text = status_unicode;
		empty_view.status_length = status_length;
		empty_view.sound_enabled = (sFlashStatus.settings_flags & MENU_SETTING_SOUND) != 0;
		empty_view.english = (sFlashStatus.settings_flags & MENU_SETTING_ENGLISH) != 0;
		UiRenderDesktop(&empty_view);
		MenuWaitForVBlank();
		UiPresent();
		while (1) MenuWaitForVBlank();
	}

	if ((sFlashStatus.settings_flags & MENU_SETTING_RESUME) != 0 && sFlashStatus.last_boot_menu_index != 0xFFFF) {
		selected_index = sFlashStatus.last_boot_menu_index;
	}
	UiTitleScrollInitialize(&title_scroll);

	while (1) {
		if (redraw) {
			memcpy(&sItemConfig, itemlist + itemlist_offset + ITEM_CONFIG_SIZE * selected_index, sizeof(sItemConfig));
			if (title_scroll_index != selected_index) {
				UiTitleScrollInitialize(&title_scroll);
				title_scroll_index = selected_index;
			}
			UiDesktopView view = {
				.itemlist = itemlist,
				.itemlist_offset = itemlist_offset,
				.roms_total = roms_total,
				.selected_index = selected_index,
				.selected_item = &sItemConfig,
				.status_text = status_unicode,
				.status_length = status_length,
				.error_text = boot_failed ? BootErrorText(boot_failed) : NULL,
				.status_tone = boot_failed ? UI_STATUS_ERROR : UI_STATUS_NORMAL,
				.title_scroll = &title_scroll,
				.start_menu_open = start_menu_open,
				.start_menu_col = start_col,
				.start_menu_row = start_row,
				.sound_enabled = (sFlashStatus.settings_flags & MENU_SETTING_SOUND) != 0,
				.english = (sFlashStatus.settings_flags & MENU_SETTING_ENGLISH) != 0,
				.window = window,
				.cartridge = cartridge,
				.bucket_owners = sBucketCount ? sBucketOwners : NULL,
				.bucket_count = sBucketCount,
				.map_scroll_row = map_scroll_row
			};
			UiRenderDesktop(&view);
		}

		MenuWaitForVBlank();
		if (redraw) {
			UiPresent();
			redraw = FALSE;
		}

		u16 nav_event = 0, nav_repeat = 0;
		ReadMenuInput(&kHeld, &kDown, &nav_event, &nav_repeat);
		if (kHeld_boot == 0 || kHeld != kHeld_boot) {
			kHeld_boot = 0;
		} else {
			kHeld = 0; kDown = 0; nav_event = 0; nav_repeat = 0;
		}

		u16 key_event = (kDown & ~MENU_NAV_KEYS) | nav_event;
		if (key_event == 0) {
			if (!start_menu_open && window == UI_WINDOW_NONE && UiTitleScrollAdvance(&title_scroll, &sItemConfig)) {
				redraw = TRUE;
			}
			continue;
		}

		/* 弹窗视图（我的电脑 / 空间映射 / 关于 / 休眠） */
		if (window != UI_WINDOW_NONE) {
			if (window == UI_WINDOW_STORAGE_MAP && (nav_event & (KEY_UP | KEY_DOWN))) {
				u8 max_row = UiMapMaxScrollRow(sBucketCount);
				u8 prev = map_scroll_row;
				if ((nav_event & KEY_UP) && map_scroll_row > 0) map_scroll_row--;
				else if ((nav_event & KEY_DOWN) && map_scroll_row < max_row) map_scroll_row++;
				if (map_scroll_row != prev) {
					AudioPlayMove((nav_repeat & MENU_NAV_KEYS) != 0);
					redraw = TRUE;
				}
			} else if (window == UI_WINDOW_SLEEP && (key_event & KEY_A)) {
				MenuEnterSleep();
				window = UI_WINDOW_NONE;
				redraw = TRUE;
			} else if (key_event & (KEY_B | KEY_START)) {
				AudioPlay(UI_SOUND_BACK);
				if (window == UI_WINDOW_ERROR) boot_failed = 0;
				window = UI_WINDOW_NONE;
				redraw = TRUE;
			}
			continue;
		}

		/* 「开始」菜单视图 */
		if (start_menu_open) {
			if (key_event & (KEY_B | KEY_START)) {
				AudioPlay(UI_SOUND_BACK);
				start_menu_open = FALSE;
				FlushDirtySettings(&settings_dirty);
				redraw = TRUE;
			} else if (nav_event & KEY_LEFT) {
				if (start_col == 1) {
					start_col = 0;
					if (start_row > 4) start_row = 4;
					AudioPlayMove(FALSE);
					redraw = TRUE;
				}
			} else if (nav_event & KEY_RIGHT) {
				if (start_col == 0) {
					start_col = 1;
					if (start_row > 3) start_row = 3;
					AudioPlayMove(FALSE);
					redraw = TRUE;
				}
			} else if (nav_event & KEY_UP) {
				u8 max_r = start_col == 0 ? 4 : 3;
				start_row = start_row == 0 ? max_r : start_row - 1;
				AudioPlayMove((nav_repeat & KEY_UP) != 0);
				redraw = TRUE;
			} else if (nav_event & KEY_DOWN) {
				u8 max_r = start_col == 0 ? 4 : 3;
				start_row = start_row >= max_r ? 0 : start_row + 1;
				AudioPlayMove((nav_repeat & KEY_DOWN) != 0);
				redraw = TRUE;
			} else if (key_event & KEY_A) {
				if (start_col == 0) {
					if (start_row == 0) {
						/* 开始游戏 */
						start_menu_open = FALSE;
						FlushDirtySettings(&settings_dirty);
						AudioPlay(UI_SOUND_CONFIRM);
						boot_failed = LaunchSelectedGame(cartridge, roms_total, selected_index, FALSE, &title_scroll);
						if (boot_failed != 0) window = UI_WINDOW_ERROR;
						redraw = TRUE;
					} else if (start_row == 1) {
						/* 重播开机画面与音效 */
						start_menu_open = FALSE;
						FlushDirtySettings(&settings_dirty);
						RunBootSequence();
						redraw = TRUE;
					} else if (start_row == 2) {
						/* 切换音效 */
						sFlashStatus.settings_flags ^= MENU_SETTING_SOUND;
						AudioSetEnabled((sFlashStatus.settings_flags & MENU_SETTING_SOUND) != 0);
						AudioPlay(UI_SOUND_CONFIRM);
						settings_dirty = TRUE;
						redraw = TRUE;
					} else if (start_row == 3) {
						/* 切换语言 */
						sFlashStatus.settings_flags ^= MENU_SETTING_ENGLISH;
						UiSetLanguage((sFlashStatus.settings_flags & MENU_SETTING_ENGLISH) != 0);
						AudioPlay(UI_SOUND_CONFIRM);
						settings_dirty = TRUE;
						redraw = TRUE;
					} else if (start_row == 4) {
						/* 休眠 */
						start_menu_open = FALSE;
						FlushDirtySettings(&settings_dirty);
						window = UI_WINDOW_SLEEP;
						AudioPlay(UI_SOUND_CONFIRM);
						redraw = TRUE;
					}
				} else {
					if (start_row == 0) {
						start_menu_open = FALSE;
						FlushDirtySettings(&settings_dirty);
						window = UI_WINDOW_MY_COMPUTER;
						AudioPlay(UI_SOUND_CONFIRM);
						redraw = TRUE;
					} else if (start_row == 1) {
						start_menu_open = FALSE;
						FlushDirtySettings(&settings_dirty);
						window = UI_WINDOW_STORAGE_MAP;
						map_scroll_row = 0;
						AudioPlay(UI_SOUND_CONFIRM);
						redraw = TRUE;
					} else if (start_row == 2) {
						start_menu_open = FALSE;
						FlushDirtySettings(&settings_dirty);
						window = UI_WINDOW_ABOUT;
						AudioPlay(UI_SOUND_CONFIRM);
						redraw = TRUE;
					} else if (start_row == 3) {
						FlushDirtySettings(&settings_dirty);
						AudioPlay(UI_SOUND_BACK);
						AudioShutdown();
						SystemCall(0);
					}
				}
			}
			continue;
		}

		/* 主桌面按键 */
		if (key_event & KEY_START) {
			AudioPlay(UI_SOUND_START);
			start_menu_open = TRUE;
			start_col = 0;
			start_row = 0;
			redraw = TRUE;
		} else if (key_event & KEY_A) {
			AudioPlay(UI_SOUND_CONFIRM);
			boot_failed = LaunchSelectedGame(cartridge, roms_total, selected_index, (kHeld & KEY_SELECT) != 0, &title_scroll);
			if (boot_failed != 0) window = UI_WINDOW_ERROR;
			redraw = TRUE;
		} else if (key_event & KEY_B) {
			AudioPlay(UI_SOUND_BACK);
			AudioShutdown();
			SystemCall(0);
		} else if (nav_event & KEY_LEFT) {
			selected_index = selected_index == 0 ? roms_total - 1 : selected_index - 1;
			AudioPlayMove((nav_repeat & KEY_LEFT) != 0);
			redraw = TRUE;
		} else if (nav_event & KEY_RIGHT) {
			selected_index = selected_index + 1 >= roms_total ? 0 : selected_index + 1;
			AudioPlayMove((nav_repeat & KEY_RIGHT) != 0);
			redraw = TRUE;
		} else if (nav_event & KEY_UP) {
			if (selected_index >= UI_DESKTOP_COLS) {
				selected_index -= UI_DESKTOP_COLS;
				AudioPlayMove((nav_repeat & KEY_UP) != 0);
				redraw = TRUE;
			}
		} else if (nav_event & KEY_DOWN) {
			if (selected_index + UI_DESKTOP_COLS < roms_total) {
				selected_index += UI_DESKTOP_COLS;
				AudioPlayMove((nav_repeat & KEY_DOWN) != 0);
				redraw = TRUE;
			} else if (selected_index + 1 < roms_total) {
				selected_index = roms_total - 1;
				AudioPlayMove((nav_repeat & KEY_DOWN) != 0);
				redraw = TRUE;
			}
		} else if (key_event & KEY_L) {
			if (selected_index >= UI_DESKTOP_PAGE_SIZE) {
				selected_index -= UI_DESKTOP_PAGE_SIZE;
				AudioPlayMove(FALSE);
				redraw = TRUE;
			}
		} else if (key_event & KEY_R) {
			u16 next = selected_index + UI_DESKTOP_PAGE_SIZE;
			if (next < roms_total) {
				selected_index = next;
				AudioPlayMove(FALSE);
				redraw = TRUE;
			} else if ((selected_index / UI_DESKTOP_PAGE_SIZE) < ((roms_total - 1) / UI_DESKTOP_PAGE_SIZE)) {
				selected_index = roms_total - 1;
				AudioPlayMove(FALSE);
				redraw = TRUE;
			}
		}
	}
}
