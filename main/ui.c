#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lcd.h"
#include "lcd_init.h"
#include "lcdfont.h"
#include "lvgl_port.h"
#include "ft6336.h"
#include "wifi_scan.h"
#include "weather.h"
#include "pc_mon.h"
#include "time_sync.h"
#include "alarm.h"
#include "ble_scan.h"
#include "esp_wifi.h"
#include "driver/ledc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_system.h"      /* esp_reset_reason / esp_get_minimum_free_heap_size */
#include "esp_flash.h"       /* 系统诊断页：读取物理 Flash 容量 */
#include "esp_partition.h"   /* 系统诊断页：读取 App/storage 分区大小 */
#include "esp_heap_caps.h"   /* heap_caps_malloc PSRAM for prerender_home_bg */
#include "snake.h"            /* 贪吃蛇 */
#include "novel_text.h"
#include "file_mgr.h"         /* 文件管理（SD 卡 / SDMMC + FATFS） */
#include "sd_card.h"          /* SD_MOUNT_POINT / sd_card_mount / sd_card_is_mounted，小说扫 SD 卡电子书 */
#include "media.h"            /* 图片查看（JPG/PNG/BMP） */
#include "audio_player.h"     /* I2S → MAX98357A 真实播放 */
#include "mic_rec.h"          /* I2S1 RX 麦克风录音 → WAV */
#include "ai_chat.h"          /* AI 聊天：国内 HTTPS API（可切平台）→ 回复 */
#include "voice_asr.h"        /* 语音输入：录音 WAV → 智谱 ASR → 文字 */
#include "voice_tts.h"        /* 语音输出：AI 回复 → 智谱 TTS → WAV 播放 */
#include "usb_msc.h"          /* USB 模拟U盘：SD 卡通过 USB 暴露给电脑 */
#include "usb_uac.h"          /* USB 声卡：电脑播放/录音经 ESP32 的功放和麦克风 */
#include "usb_cdc.h"          /* USB CDC 虚拟串口：调试/上位机控制 */
#include "usb_ncm.h"          /* USB 网络共享：电脑经 ESP32 WiFi 上网 */
#include "src/widgets/ime/lv_ime_pinyin.h"  /* 拼音输入法：键盘打中文 */
#include "lv_pinyin_dict_cn.h" /* 简体拼音字典（2 万字，覆盖内置字典缺的字） */
#include <dirent.h>           /* 音乐：扫描 SD 卡音频文件（opendir/readdir） */
#include <strings.h>          /* strcasecmp，音乐扩展名判断 */
#include <sys/stat.h>         /* stat，估算音频时长 */

/* LVGL 主任务句柄, 供 lvgl_port.c 的 DMA 完成中断回调 xTaskNotifyGive 唤醒主循环。
 * 替代 vTaskDelay 固定 10ms 等待: DMA 完成立刻唤醒, 滑动 FPS 46→80+。 */
TaskHandle_t g_lvgl_task = NULL;

/* 中文字库：lv_font_cn_16.c 由 lv_font_conv 生成（16px / bpp4），
 * 覆盖 ASCII 32-127 + 界面所需的全部汉字，英文字形也来自该字体。
 * 注意：LVGL 内置 montserrat 不含汉字，凡是要显示中文的标签都必须显式设置为它。 */
LV_FONT_DECLARE(lv_font_cn_16);
/* 诊断页用 14px ASCII + 16px 中文回退，能多塞几行信息 */
LV_FONT_DECLARE(lv_font_montserrat_14);
static lv_font_t s_log_font;

/* degree 字体只含「°」一个符号，并以 lv_font_cn_16 作回退；
 * 用它作界面字体即可在中文之外正常显示「°C」，无需改动中文字库。 */
LV_FONT_DECLARE(degree);

/* 主界面背景图：由 tools/img2lvgl_rgb565.py 把 PNG 转成 RGB565 未压缩数据
 * （320×240×2 = 150KB，存在 Flash 的 rodata，不占 RAM；LVGL 直接 blit，无需运行时解码）。
 * 换背景时重跑该脚本覆盖 main/bg_home.c 即可，这里不用改。 */
LV_IMAGE_DECLARE(bg_home_img);

/* App 图标：Google Material Icons (Apache 2.0) 的 A8 位图，数据见 main/app_icons.c。
 * A8 只存透明通道（40×40×1 = 1.6KB/个），显示时用 image_recolor 染成白色，
 * 继续压在原来的彩色圆角方块上，保持现有设计语言。 */
LV_IMAGE_DECLARE(ico_wifi);
LV_IMAGE_DECLARE(ico_settings);
LV_IMAGE_DECLARE(ico_clock);
LV_IMAGE_DECLARE(ico_music);
LV_IMAGE_DECLARE(ico_game);
LV_IMAGE_DECLARE(ico_weather);
LV_IMAGE_DECLARE(ico_novel);
LV_IMAGE_DECLARE(ico_pcmon);
LV_IMAGE_DECLARE(ico_bluetooth);
LV_IMAGE_DECLARE(ico_files);   /* 文件管理 */

void lcd_test(void)
{
    LCD_Init();

    // 清屏 + 纯色渐变测试
    LCD_Fill(0, 0, LCD_W, LCD_H, BLACK);
    LCD_Flush_All();
    vTaskDelay(1000 / portTICK_PERIOD_MS);
    LCD_Fill(0, 0, LCD_W, LCD_H, RED);
    LCD_Flush_All();
    vTaskDelay(500 / portTICK_PERIOD_MS);
    LCD_Fill(0, 0, LCD_W, LCD_H, GREEN);
    LCD_Flush_All();
    vTaskDelay(500 / portTICK_PERIOD_MS);
    LCD_Fill(0, 0, LCD_W, LCD_H, BLUE);
    LCD_Flush_All();
    vTaskDelay(500 / portTICK_PERIOD_MS);
    LCD_Fill(0, 0, LCD_W, LCD_H, WHITE);
    LCD_Flush_All();
    vTaskDelay(500 / portTICK_PERIOD_MS);
    LCD_Fill(0, 0, LCD_W, LCD_H, BLACK);
    LCD_Flush_All();

    // 文字显示
    LCD_ShowString(20, 10, (const u8 *)"LCD Test", WHITE, BLACK, 24, 0);
    LCD_ShowString(20, 40, (const u8 *)"ESP32 SPI LCD", WHITE, BLACK, 16, 0);
    LCD_ShowString(20, 65, (const u8 *)"Resolution:", WHITE, BLACK, 16, 0);
    LCD_ShowIntNum(130, 65, LCD_W, 3, YELLOW, BLACK, 16);
    LCD_ShowString(160, 65, (const u8 *)"x", WHITE, BLACK, 16, 0);
    LCD_ShowIntNum(180, 65, LCD_H, 3, YELLOW, BLACK, 16);
    LCD_Flush_All();

    vTaskDelay(2000 / portTICK_PERIOD_MS);
    LCD_Fill(0, 0, LCD_W, LCD_H, BLACK);
    LCD_Flush_All();

    // 图形测试
    LCD_DrawLine(10, 10, LCD_W - 10, 10, RED);
    LCD_DrawLine(LCD_W - 10, 10, LCD_W - 10, LCD_H - 10, GREEN);
    LCD_DrawLine(LCD_W - 10, LCD_H - 10, 10, LCD_H - 10, BLUE);
    LCD_DrawLine(10, LCD_H - 10, 10, 10, CYAN);

    LCD_DrawRectangle(20, 20, LCD_W - 20, LCD_H - 20, YELLOW);
    Draw_Circle(LCD_W / 2, LCD_H / 2, 30, MAGENTA);
    LCD_Flush_All();

    vTaskDelay(2000 / portTICK_PERIOD_MS);
    LCD_Fill(0, 0, LCD_W, LCD_H, BLACK);
    LCD_Flush_All();

    // 颜色块循环 + 实时 FPS（绘制写 framebuffer，每帧全屏 flush）
    u16 fps = 0;
    while (1)
    {
        int64_t t0 = esp_timer_get_time();

        LCD_Fill(0, 0, LCD_W, LCD_H, BLACK);
        LCD_ShowString(20, 20, (const u8 *)"Color Test:", WHITE, BLACK, 24, 0);

        LCD_Fill(20, 50, 50, 80, RED);
        LCD_Fill(70, 50, 100, 80, GREEN);
        LCD_Fill(120, 50, 150, 80, BLUE);
        LCD_Fill(170, 50, 200, 80, YELLOW);
        LCD_Fill(220, 50, 240, 80, CYAN);

        LCD_Fill(20, 100, 50, 130, MAGENTA);
        LCD_Fill(70, 100, 100, 130, BROWN);
        LCD_Fill(120, 100, 150, 130, GRAY);
        LCD_Fill(170, 100, 200, 130, DARKBLUE);
        LCD_Fill(220, 100, 240, 130, LIGHTGREEN);

        // 显示上一帧测得的 fps（避免自举：本帧 fps 要等 flush 完才知道）
        LCD_ShowString(LCD_W - 90, LCD_H - 24, (const u8 *)"FPS:", WHITE, BLACK, 16, 0);
        LCD_ShowIntNum(LCD_W - 40, LCD_H - 24, fps, 3, YELLOW, BLACK, 16);

        // 真正耗时的 SPI 发送放进计时区间
        LCD_Flush_All();

        fps = (u16)(1000000 / (esp_timer_get_time() - t0));
    }
}

#if USE_LVGL
/* ----------------------------- LVGL 示例 UI ----------------------------- */

/* 详情页对象（回调里需访问，故文件级） */
static lv_obj_t *g_detail = NULL;
static lv_obj_t *g_detail_label = NULL;

/* 网络列表容器 + 副标题 */
static lv_obj_t *g_net_cont = NULL;
static lv_obj_t *g_subtitle = NULL;
static bool      g_wifi_on = true;
static lv_obj_t *g_wifi_page_switch = NULL;
static lv_obj_t *g_ble_page_switch = NULL;
static lv_obj_t *g_ble_subtitle = NULL;
static bool      g_ble_on = false;      /* BLE 开机默认关，进 App 或开关打开才初始化 */
static bool      s_radio_syncing = false;

/* 状态栏上的 WiFi 连接状态指示。
 * 每个界面都有自己的状态栏（make_status_bar 会被复用），所以这里保存所有实例统一刷新。 */
#define WIFI_ICON_MAX 8
static lv_obj_t      *g_wifi_icons[WIFI_ICON_MAX];
static int            g_wifi_icon_cnt = 0;
static bool           g_wifi_icons_dirty = true;

/* 状态栏时钟标签：每个界面都复用 make_status_bar，故会有多个实例，统一刷新 */
#define STATUS_CLK_MAX 8
static lv_obj_t      *g_status_clocks[STATUS_CLK_MAX];
static int            g_status_clock_cnt = 0;
static wifi_sta_state_t g_last_wifi_state = WIFI_STA_IDLE;

/* WiFi 详情页：当前显示的 AP、状态文字、连接按钮 */
static int       g_detail_ap_idx = -1;
static lv_obj_t *g_detail_status = NULL;
static lv_obj_t *g_detail_btn    = NULL;

/* 密码输入面板：首次用到时才创建（键盘有几十个按钮，建屏时一起建会拖慢首次进入） */
static lv_obj_t *g_pwd_panel = NULL;
static lv_obj_t *g_pwd_ta    = NULL;
static lv_obj_t *g_pwd_kb    = NULL;
static lv_obj_t *g_pwd_ssid  = NULL;
static lv_obj_t *g_pwd_ime   = NULL;   /* 拼音输入法，绑定 g_pwd_kb */
static bool      g_pending_pwd = false;
static char      g_pending_ssid[33];

/* ---------------- BLE (蓝牙) 界面状态 ---------------- */
#define BLE_LIST_ROWS 24
typedef struct {
    lv_obj_t *row;
    lv_obj_t *sig;
    lv_obj_t *name;
    int       dev_idx;
} ble_row_t;
static ble_row_t g_ble_rows[BLE_LIST_ROWS];
static lv_obj_t *g_ble_detail = NULL;
static lv_obj_t *g_ble_detail_label = NULL;
static lv_obj_t *g_ble_detail_status = NULL;
static lv_obj_t *g_ble_detail_btn = NULL;
static int       g_ble_detail_idx = -1;

/* 各屏幕对象（用于界面跳转） */
static lv_obj_t *g_home = NULL;
static lv_obj_t *g_wifi_screen = NULL;
static lv_obj_t *g_ble_screen = NULL;
static lv_obj_t *g_settings_screen = NULL;
static lv_obj_t *g_clock_screen = NULL;
static lv_obj_t *g_timer_screen = NULL;
static lv_obj_t *g_log_screen = NULL;
static lv_obj_t *g_log_label = NULL;              /* 兼容原有“是否在诊断页”的判定 */
#define DIAG_LABEL_COUNT 11
static lv_obj_t *g_diag_labels[DIAG_LABEL_COUNT] = {0};
static lv_obj_t *g_alarm_screen = NULL;
static lv_obj_t *g_music_screen = NULL;
static lv_obj_t *g_files_screen = NULL;   /* 文件管理 */
/* 2048 小游戏 */
static lv_obj_t *g_game_screen = NULL;
static lv_obj_t *g_board_bg = NULL;          /* 棋盘底框（tile 的父容器） */
static lv_obj_t *g_tile_obj[16];             /* 每个棋盘格对应的数字方块对象（NULL=空） */
static lv_obj_t *g_tile_lbl[16];             /* 方块上的数字标签 */
static lv_obj_t *g_cell_bg[16];              /* 每个格子固定的背景框（空格也显示） */
static int       g_gap = 6;                  /* 格子间隙（像素） */
static int       g_cell = 34;                /* 格子边长（像素） */
static lv_obj_t *g_game_score_label = NULL;
static uint16_t  g_board[16];      /* 0=空，其余为 2 的幂次（2,4,8...） */
static uint32_t  g_game_score = 0;
static lv_obj_t *g_weather_screen = NULL;

/* Clock 屏与 Weather 屏里的动态标签 */
static lv_obj_t *g_clock_time = NULL;
static lv_obj_t *g_clock_date = NULL;

/* 闹钟：时钟屏上的设置行，以及到点时弹出的顶层浮层（任何界面都能盖在最前面） */
static lv_obj_t *g_alarm_label     = NULL;
static lv_obj_t *g_alarm_popup     = NULL;
static lv_obj_t *g_alarm_popup_box = NULL;
static lv_obj_t *g_alarm_popup_msg = NULL;
static lv_obj_t *g_wx_city    = NULL;
static lv_obj_t *g_wx_temp    = NULL;
static lv_obj_t *g_wx_extra   = NULL;
static lv_obj_t *g_wx_air     = NULL;   /* 湿度 + 空气质量 */
static lv_obj_t *g_wx_updated = NULL;

/* AI 聊天屏：消息列表 + 输入框 + 拼音键盘 + Key 设置框 */
static lv_obj_t *g_ai_screen = NULL;
static lv_obj_t *g_ai_chat_box = NULL;    /* 消息列表（可滚动） */
static lv_obj_t *g_ai_bar = NULL;         /* 顶部 Key/清空按钮行，输入时隐藏 */
static lv_obj_t *g_ai_ta = NULL;          /* 提问输入框 */
static lv_obj_t *g_ai_kb = NULL;          /* 拼音键盘 */
static lv_obj_t *g_ai_kb_cancel = NULL;   /* 输入态的「收起键盘」按钮 */
static lv_obj_t *g_ai_ime = NULL;
static lv_obj_t *g_ai_key_panel = NULL;   /* API Key 设置浮层 */
static lv_obj_t *g_ai_key_ta = NULL;
static lv_obj_t *g_ai_key_title = NULL;   /* 标题（显示当前平台名） */
static lv_obj_t *g_ai_key_switch = NULL;  /* 切换平台按钮 */
static lv_obj_t *g_ai_key_kb = NULL;      /* Key 浮层专用键盘（可收起） */
static lv_obj_t *g_ai_thinking_bubble = NULL;  /* 「思考中」气泡，回复到了直接改文字 */
static lv_obj_t *g_ai_voice_btn = NULL;   /* 语音输入按钮（点开始/停止录音） */
static lv_obj_t *g_ai_voice_lbl = NULL;   /* 语音按钮文字（录音/识别状态） */
static uint32_t  s_ai_shown_ver = 0;
static uint32_t  s_asr_shown_ver = 0;
static bool      g_tts_auto = false;   /* AI 回复自动播报开关（设置页控制，默认关） */

/* USB 模拟U盘：开关回调只置 pending，实际 start/stop 在主循环做（阻塞操作不能卡 LVGL 回调） */
static int       s_usb_msc_pending = 0;   /* 0=无 1=请求开启 -1=请求关闭 */
static lv_obj_t *g_usb_msc_label = NULL;  /* 设置页里的状态提示 label */
static lv_obj_t *g_usb_msc_switch = NULL; /* 设置页里的 U 盘开关 */
static int       s_usb_uac_pending = 0;   /* USB 声卡：0=无 1=开 -1=关 */
static lv_obj_t *g_usb_uac_label = NULL;
static lv_obj_t *g_usb_uac_switch = NULL;
static int       s_usb_cdc_pending = 0;   /* USB CDC 调试口：0=无 1=开 -1=关 */
static lv_obj_t *g_usb_cdc_label = NULL;
static lv_obj_t *g_usb_cdc_switch = NULL;
static int       s_usb_ncm_pending = 0;   /* USB 网络共享：0=无 1=开 -1=关 */
static lv_obj_t *g_usb_ncm_label = NULL;
static lv_obj_t *g_usb_ncm_switch = NULL;

/* 电脑监控屏：传感器行标签池（最多 PC_MON_MAX_SENSORS 行，懒加载创建一次） */
static lv_obj_t *g_pcmon_screen = NULL;
static lv_obj_t *g_pcmon_labels[PC_MON_MAX_SENSORS];
static lv_obj_t *g_pcmon_status = NULL;
static uint32_t  s_pcmon_shown_ver = 0;

/* 主循环里用的状态：避免每帧重绘/重复请求 */
static uint32_t s_wx_shown_ver    = 0;          /* 已显示到界面上的天气版本号 */
static bool     s_wx_fetching     = false;      /* 上次界面显示的“请求中”状态 */
static uint32_t s_last_wx_req_ms  = 0;          /* 上次发天气请求的 tick(ms) */
static bool     s_wx_need_redraw  = false;      /* 进入天气屏时置位，强制重绘一次 */
static uint8_t  s_prev_wifi_state = WIFI_STA_IDLE;
static wifi_sta_state_t s_wx_wifi_state = WIFI_STA_CONNECTED;   /* 故意取非 IDLE, 首帧刷新即能暴露“WiFi 未连接”而非停在 -- */

/* WiFi 列表固定行池：只在初始化时创建一次，扫描结果出来后原地更新，
 * 不在主循环里反复 lv_obj_create，避免对象爆炸导致看门狗复位 */
#define WIFI_LIST_ROWS 24
typedef struct {
    lv_obj_t *row;
    lv_obj_t *sig;     // 信号强度单条指示（高度表示档位）
    lv_obj_t *lock;    // 加密指示（单个圆角小块）
    lv_obj_t *name;
    int       ap_idx;
} wifi_row_t;
static wifi_row_t g_rows[WIFI_LIST_ROWS];

/* 待跳转的 App（点击后不在事件回调里同步建屏，避免重入 + 一次性建大量对象卡死看门狗） */
static int g_pending_app = -1;
/* 当前已加载到屏幕的 App：主循环据此按活动屏门控刷新，系统信息定时器也据此按需启停 */
static app_id_t g_active_app = APP_NONE;
/* 系统信息屏 1s 刷新定时器（仅在“关于本机”屏可见时才运行，避免无谓刷新不可见标签） */
static lv_timer_t *g_sysinfo_timer = NULL;
/* 前向声明：计时器 / 系统诊断 构建函数与每帧更新（定义见文件后部） */
static void build_timer_screen(lv_obj_t *parent);
static void ui_timer_update(void);
static void build_log_screen(lv_obj_t *parent);
static void ui_log_screen_refresh(void);
static void backlight_set(uint8_t percent);
static void screen_wake(void);

/* 触摸相关：FT6336 实时坐标 + 屏幕上的红色指示点 */
static lv_obj_t      *g_red_dot = NULL;
static int32_t       g_touch_x = 0;
static int32_t       g_touch_y = 0;
static bool          g_touch_pressed = false;

/* 空闲熄屏：30 秒无触摸自动灭背光，任意触摸唤醒 */
#define SCREEN_SLEEP_MS  30000
static bool          g_sleep_enabled = true;
static bool          s_screen_sleeping = false;
static uint32_t      s_last_touch_ms = 0;
static uint8_t       s_wake_brightness = 100;   /* 唤醒时恢复的用户亮度 */


/* LVGL 输入设备回调：读取 FT6336，把坐标喂给 LVGL。
 * 优化: 先查 INT 引脚电平, 高=无触摸立即返回, 避免每帧阻塞读 I2C。
 * 滑动响应延迟从 ~1ms 降到 ~1µs, 解决滑动卡顿。 */
static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;

    /* INT 高 = 无触摸, 立即返回 released, 不读 I2C */
    if (!ft6336_touched()) {
        g_touch_pressed = false;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    touch_point_t tp;
    if (ft6336_read(&tp) == ESP_OK && tp.pressed) {
        /* 坐标裁剪到屏幕范围（FT6336 原生范围可能比 320x240 大，需按屏裁剪） */
        /* 触摸坐标定义：tp.y = 屏幕横向(0~320,屏宽), tp.x = 屏幕纵向(0~240,屏高)
         * 直接互换轴、不取反 */
        int32_t sx = (int32_t)tp.y;   // 屏 X = 触摸 Y
        int32_t sy = (int32_t)tp.x;   // 屏 Y = 触摸 X
        if (sx < 0) { sx = 0; }
        if (sx >= LCD_W) { sx = LCD_W - 1; }
        if (sy < 0) { sy = 0; }
        if (sy >= LCD_H) { sy = LCD_H - 1; }
        g_touch_x = sx;
        g_touch_y = sy;
        g_touch_pressed = true;
        screen_wake();                      /* 触摸唤醒 */
        data->point.x = sx;
        data->point.y = sy;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        g_touch_pressed = false;
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

/* 同步 App 页开关状态（程序改状态时避免回调递归） */
static void radio_sync_switches(void)
{
    s_radio_syncing = true;
    if (g_wifi_page_switch) {
        if (g_wifi_on) lv_obj_add_state(g_wifi_page_switch, LV_STATE_CHECKED);
        else           lv_obj_clear_state(g_wifi_page_switch, LV_STATE_CHECKED);
    }
    if (g_ble_page_switch) {
        if (g_ble_on) lv_obj_add_state(g_ble_page_switch, LV_STATE_CHECKED);
        else          lv_obj_clear_state(g_ble_page_switch, LV_STATE_CHECKED);
    }
    s_radio_syncing = false;
}

/* WiFi 总开关：真正启停 STA；关闭时同时停掉 USB 网络共享 */
static void apply_wifi_switch(bool on)
{
    g_wifi_on = on;
    if (on) {
        wifi_set_enabled(true);
        wifi_scan_trigger();
        if (g_subtitle) lv_label_set_text(g_subtitle, "扫描中...");
    } else {
        /* NCM 依赖 WiFi，先让主循环停掉 USB 网络共享 */
        if (usb_ncm_is_active()) {
            if (g_usb_ncm_switch) lv_obj_clear_state(g_usb_ncm_switch, LV_STATE_CHECKED);
            else                  s_usb_ncm_pending = -1;
        }
        wifi_set_enabled(false);
        if (g_subtitle) lv_label_set_text(g_subtitle, "无线已关闭");
        for (int i = 0; i < WIFI_LIST_ROWS; i++) {
            lv_obj_add_flag(g_rows[i].row, LV_OBJ_FLAG_HIDDEN);
        }
    }
    radio_sync_switches();
}

/* BLE 总开关：默认关，打开时才初始化 NimBLE 并扫描 */
static void apply_ble_switch(bool on)
{
    g_ble_on = on;
    if (on) {
        ble_scan_set_enabled(true);
        ble_scan_trigger();
        if (g_ble_subtitle) lv_label_set_text(g_ble_subtitle, "扫描中...");
    } else {
        ble_scan_set_enabled(false);
        if (g_ble_subtitle) lv_label_set_text(g_ble_subtitle, "蓝牙已关闭");
        for (int i = 0; i < BLE_LIST_ROWS; i++) {
            lv_obj_add_flag(g_ble_rows[i].row, LV_OBJ_FLAG_HIDDEN);
        }
    }
    radio_sync_switches();
}

/* WiFi / BLE App 页原有开关回调 */
static void switch_cb(lv_event_t *e)
{
    if (s_radio_syncing) return;
    lv_obj_t *sw = lv_event_get_target(e);
    apply_wifi_switch(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

static void ble_switch_cb(lv_event_t *e)
{
    if (s_radio_syncing) return;
    lv_obj_t *sw = lv_event_get_target(e);
    apply_ble_switch(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

/* 刷新所有状态栏上的 WiFi 图标 + WiFi 界面副标题。
 * 只在状态变化时改样式，避免每帧都触发重绘。 */
static void wifi_status_update(void)
{
    wifi_sta_state_t st = g_wifi_state;
    if (!g_wifi_icons_dirty && st == g_last_wifi_state) return;
    g_wifi_icons_dirty = false;
    g_last_wifi_state = st;

    uint32_t c;
    switch (st) {
    case WIFI_STA_CONNECTED:  c = 0x35D04A; break;   /* 绿：已连接 */
    case WIFI_STA_CONNECTING: c = 0xE0B02B; break;   /* 黄：连接中 */
    case WIFI_STA_FAILED:     c = 0xE0453B; break;   /* 红：失败 */
    default:                  c = 0x55556A; break;   /* 灰：未连接 */
    }
    /* 已连接时把 SSID 直接显示在图标旁边（截断到 12 字符，避免挤到电池图标） */
    char txt[40];
    if (st == WIFI_STA_CONNECTED && g_wifi_ssid[0] != '\0') {
        snprintf(txt, sizeof(txt), LV_SYMBOL_WIFI " %.12s", g_wifi_ssid);
    } else {
        snprintf(txt, sizeof(txt), "%s", LV_SYMBOL_WIFI);
    }
    for (int i = 0; i < g_wifi_icon_cnt; i++) {
        lv_obj_set_style_text_color(g_wifi_icons[i], lv_color_hex(c), 0);
        lv_label_set_text(g_wifi_icons[i], txt);
    }

    /* 副标题优先显示连接状态，空闲时才显示扫描到的网络数。
     * 仅在“主界面”或“Wi-Fi 界面”才改写副标题，避免覆盖其它 App 屏
     * （如 Weather/Clock）自己的标题。 */
    lv_obj_t *active = lv_screen_active();
    bool on_wifi_ui = (active == g_home) ||
                      (g_wifi_on && g_wifi_screen && active == g_wifi_screen);
    if (g_subtitle && on_wifi_ui) {
        if (st == WIFI_STA_CONNECTED) {
            lv_label_set_text_fmt(g_subtitle, "已连接  %s", g_wifi_ip);
        } else if (st == WIFI_STA_CONNECTING) {
            lv_label_set_text_fmt(g_subtitle, "正在连接 %s...", g_wifi_ssid);
        } else if (st == WIFI_STA_FAILED) {
            lv_label_set_text(g_subtitle, "连接失败");
        } else {
            lv_label_set_text_fmt(g_subtitle, "找到 %d 个网络", g_ap_count);
        }
    }
}

/* 刷新详情页的状态文字与按钮（连接中/已连接/未连接） */
static void update_detail_ui(void)
{
    if (!g_detail || !g_detail_status || !g_detail_btn) return;
    if (lv_obj_has_flag(g_detail, LV_OBJ_FLAG_HIDDEN)) return;
    if (g_detail_ap_idx < 0 || g_detail_ap_idx >= g_ap_count) return;

    const char *ssid = g_ap_list[g_detail_ap_idx].ssid;
    wifi_sta_state_t st = g_wifi_state;
    bool is_current = (g_wifi_ssid[0] != '\0') && (strncmp(g_wifi_ssid, ssid, 32) == 0);

    char status[64];
    const char *btn;

    if (st == WIFI_STA_CONNECTED && is_current) {
        snprintf(status, sizeof(status), "已连接\nIP: %s", g_wifi_ip);
        btn = "断开";
    } else if (st == WIFI_STA_CONNECTING && is_current) {
        snprintf(status, sizeof(status), "正在连接...");
        btn = "取消";
    } else if (st == WIFI_STA_FAILED && is_current) {
        snprintf(status, sizeof(status), "失败 - 请检查密码");
        btn = "连接";
    } else {
        snprintf(status, sizeof(status), "未连接");
        btn = "连接";
    }

    /* 内容没变就别写：主循环每圈都会调用，无条件 set_text 会导致每帧重绘 */
    static char s_last_status[64] = "";
    static char s_last_btn[16]    = "";
    if (strcmp(status, s_last_status) != 0) {
        lv_label_set_text(g_detail_status, status);
        strncpy(s_last_status, status, sizeof(s_last_status) - 1);
        s_last_status[sizeof(s_last_status) - 1] = '\0';
    }
    if (strcmp(btn, s_last_btn) != 0) {
        lv_label_set_text(lv_obj_get_child(g_detail_btn, 0), btn);
        strncpy(s_last_btn, btn, sizeof(s_last_btn) - 1);
        s_last_btn[sizeof(s_last_btn) - 1] = '\0';
    }
}

/* 详情页连接按钮：开放网络直接连，加密网络弹出密码面板 */
static void connect_btn_cb(lv_event_t *e)
{
    (void)e;
    if (g_detail_ap_idx < 0 || g_detail_ap_idx >= g_ap_count) return;

    const char *ssid = g_ap_list[g_detail_ap_idx].ssid;
    bool is_current = (g_wifi_ssid[0] != '\0') && (strncmp(g_wifi_ssid, ssid, 32) == 0);
    wifi_sta_state_t st = g_wifi_state;

    /* 已连上 / 正在连这个网络 -> 按钮当断开用 */
    if (is_current && (st == WIFI_STA_CONNECTED || st == WIFI_STA_CONNECTING)) {
        wifi_app_disconnect();
        return;
    }

    if (g_ap_list[g_detail_ap_idx].authmode == WIFI_AUTH_OPEN) {
        wifi_app_connect(ssid, "");
    } else {
        /* 只置标志，面板的创建放到主循环里做（键盘按钮多，避免在输入回调里建对象卡看门狗） */
        strncpy(g_pending_ssid, ssid, sizeof(g_pending_ssid) - 1);
        g_pending_ssid[sizeof(g_pending_ssid) - 1] = '\0';
        g_pending_pwd = true;
    }
}

/* 点击某个 AP 项：打开详情页 */
static void ap_item_cb(lv_event_t *e)
{
    int row_i = (int)(intptr_t)lv_event_get_user_data(e);
    if (row_i < 0 || row_i >= WIFI_LIST_ROWS) return;
    int idx = g_rows[row_i].ap_idx;
    if (idx < 0 || idx >= g_ap_count) return;

    ap_info_t *ap = &g_ap_list[idx];
    g_detail_ap_idx = idx;
    char mac[18];
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
             ap->bssid[0], ap->bssid[1], ap->bssid[2],
             ap->bssid[3], ap->bssid[4], ap->bssid[5]);

    const char *sec = (ap->authmode == WIFI_AUTH_OPEN) ? "Open"
                    : (ap->authmode == WIFI_AUTH_WEP)  ? "WEP"
                    : (ap->authmode == WIFI_AUTH_WPA_PSK)    ? "WPA"
                    : (ap->authmode == WIFI_AUTH_WPA2_PSK)   ? "WPA2"
                    : (ap->authmode == WIFI_AUTH_WPA_WPA2_PSK) ? "WPA/WPA2"
                    : (ap->authmode == WIFI_AUTH_WPA3_PSK)   ? "WPA3"
                    : (ap->authmode == WIFI_AUTH_WPA2_WPA3_PSK) ? "WPA2/WPA3"
                    : "?";

    char buf[256];
    snprintf(buf, sizeof(buf),
             "SSID : %s\n"
             "RSSI : %ddBm\n"
             "Ch   : %u\n"
             "Sec  : %s\n"
             "MAC  : %s",
             ap->ssid[0] ? ap->ssid : "<hidden>", ap->rssi,
             ap->channel, sec, mac);

    lv_label_set_text(g_detail_label, buf);
    lv_obj_clear_flag(g_detail, LV_OBJ_FLAG_HIDDEN);
    update_detail_ui();   /* 必须在取消隐藏之后调用 */
}

/* 返回按钮：关闭详情页 */
static void back_btn_cb(lv_event_t *e)
{
    lv_obj_t *d = (lv_obj_t *)lv_event_get_user_data(e);
    lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
}

/* 状态栏电池图标 */
static lv_obj_t *make_battery(lv_obj_t *parent)
{
    lv_obj_t *cont = lv_obj_create(parent);
    lv_obj_set_size(cont, 30, 14);
    lv_obj_set_style_bg_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(cont, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(cont, 1, 0);
    lv_obj_set_style_radius(cont, 2, 0);
    lv_obj_t *nub = lv_obj_create(cont);
    lv_obj_set_size(nub, 2, 4);
    lv_obj_align(nub, LV_ALIGN_RIGHT_MID, 2, 0);
    lv_obj_set_style_bg_color(nub, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(nub, LV_OPA_TRANSP, 0);
    lv_obj_t *fill = lv_obj_create(cont);
    lv_obj_set_size(fill, 22, 8);
    lv_obj_align(fill, LV_ALIGN_LEFT_MID, 2, 0);
    lv_obj_set_style_bg_color(fill, lv_color_hex(0x35D04A), 0);
    lv_obj_set_style_border_opa(fill, LV_OPA_TRANSP, 0);
    return cont;
}

/* 前向声明：这几个函数在文件后面定义，open_screen_cb 会用到 */
static void build_wifi_screen(lv_obj_t *scr);
static lv_obj_t *make_app_screen(const char *title);
static void add_placeholder(lv_obj_t *scr, const char *msg);
static void build_pcmon_screen(lv_obj_t *scr);
static void build_alarm_screen(lv_obj_t *scr);
static void build_ble_screen(lv_obj_t *scr);
/* AI Key 浮层：创建在顶层 layer，设置屏和聊天屏都能打开 */
static void ai_key_open_cb(lv_event_t *e);
static void build_ai_key_panel(void);

/* 返回主界面 */
static void go_home_cb(lv_event_t *e)
{
    (void)e;
    ui_go_home();   /* 内部会停掉 pc_mon 拉取 + 做收缩动画 */
}

/* ---------------- App 切换动画 ----------------
 * 结论：本硬件上只能用「整块位移」，不能用「整屏改透明度」。
 *
 * 之前试过 LV_SCREEN_LOAD_ANIM_FADE_IN，实测进 App 时屏幕明显暗一档、结束时闪一下。
 * 原因不是 LVGL 的 bug，是 PARTIAL 刷新模式的固有性质（lvgl_port.c:238 注册的是
 * PARTIAL + 两个 40 行 draw buf）：
 *   1. draw buf 里**从来不是整帧图像**，只有最近渲染过的若干行的像素，40 行缓冲区
 *      被从头到尾循环复用，所以任意时刻 buf 里装的是各种历史残留像素。
 *   2. 屏幕 opa<100% 时（lv_display.c 的 opa_scale_anim → lv_obj_set_style_opa），
 *      LVGL 渲染新屏是往 draw buf 上做 **alpha 混合**，混合对象是 buf 里那些残留像素，
 *      而不是"旧屏画面"（旧屏此时已经被标脏清除、且没有被重绘，见 lv_refr.c:1069-1078
 *      虽然遍历了 prev_scr，但对象没 invalidate 就不会画）。
 *      → 画面混合出一堆历史的暗像素 = 看着发暗、局部发花。
 *   3. 动画一结束 scr_anim_completed 立刻 lv_obj_remove_local_style_prop(scr, OPA)
 *      （lv_display.c:1535）把 opa 恢复成 255，残留像素的那份混色瞬间消失
 *      → 亮度整屏跳变一下 = 那个"闪"。
 *
 * 所以：任何依赖屏幕半透明的动画（FADE_IN / FADE_OUT）在 PARTIAL 模式下都不成立。
 * OVER_* 位移动画没有这个问题：新屏是**不透明**的，画到哪算哪，没盖住的区域不脏、
 * 不刷新，LCD 自带 GRAM 保持原画面即可，既干净又省。
 *
 * 各种动画每帧的重绘量（一屏要切成 6 块渲染+DMA）：
 *   MOVE_* : 新旧两屏同时位移，两个 anim 一起跑 → 12 块/帧（实测卡）
 *   OVER_* : 只动新屏                            →  6 块/帧  ← 用它
 *
 * 最后一个参数 auto_del 一律 false —— App 屏幕是懒加载后复用的对象，
 * 让 LVGL 自动删掉的话，下次打开这个 App 就没对象了。
 *
 * 如果你确实想要淡入淡出且不想发花，唯一干净的做法是「黑幕法」：
 * 先 lv_screen_load(scr) 原样切过去，再在整屏铺一层**不透明黑矩形**，
 * 把这个矩形的 opa 从 255 动到 0。黑幕和它下面的内容是同一个 tile 内先后绘制的，
 * alpha 混合的下层是这一帧刚画好的新屏像素，而不是 buf 残留，所以不会脏。
 * 代价同样是 6 块/帧（外加一层纯色 fill，很便宜）。把下面的
 * UI_ANIM_USE_MASK_FADE 改 1 就能用，实现在其下方。
 */

#define APP_ANIM_MS  200   /* 切换动画时长：帧数少了，掉帧也不明显 */

/* 0 = 方向滑动（当前在用，见上面分析）；1 = 黑幕淡入（实验） */
#define UI_ANIM_USE_MASK_FADE  0

#if UI_ANIM_USE_MASK_FADE
static void ui_switch_mask(lv_obj_t *scr);   /* 实现在下面 */

static lv_obj_t *s_fade_mask = NULL;   /* 正在播放的黑幕（同时只允许一个） */

static void mask_opa_anim(void *obj, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)obj, v, 0);
}

static void mask_ready_cb(lv_anim_t *a)
{
    if (a->var == (void *)s_fade_mask) s_fade_mask = NULL;
    lv_obj_delete((lv_obj_t *)a->var);
}

/* 「黑幕淡入」：不用 LV_SCREEN_LOAD_ANIM_FADE_*（那玩意儿在 PARTIAL 模式下会把
 * draw buf 里的残留像素混进来，画面发暗发花，见上面分析）。
 * 这里改成：先原样切屏，再盖一层不透明黑矩形，矩形 opa 255→0。
 * 黑幕和新屏内容在同一个 tile 内先后绘制，混合的下层是这一帧刚画好的新屏像素，
 * 不是 buf 残留 → 干净。开销同样是 6 块/帧，只多一层纯色 fill。 */
static void ui_switch_mask(lv_obj_t *scr)
{
    /* 上一次的黑幕还没播完就又切屏：直接删掉旧的，避免多个黑幕叠着变不透明 */
    if (s_fade_mask) {
        lv_anim_delete(s_fade_mask, NULL);
        lv_obj_delete(s_fade_mask);
        s_fade_mask = NULL;
    }

    lv_screen_load(scr);            /* 不带动画, 立刻生效 */

    lv_display_t *d = lv_display_get_default();
    lv_obj_t *m = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(m);
    lv_obj_remove_flag(m, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(m, 0, 0);
    lv_obj_set_size(m, lv_display_get_horizontal_resolution(d),
                       lv_display_get_vertical_resolution(d));
    lv_obj_set_style_bg_color(m, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_opa(m, LV_OPA_COVER, 0);
    s_fade_mask = m;

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, m);
    lv_anim_set_exec_cb(&a, mask_opa_anim);
    lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_duration(&a, APP_ANIM_MS);
    lv_anim_set_completed_cb(&a, mask_ready_cb);
    lv_anim_start(&a);
}
#endif

/* OVER 位移动画在 PARTIAL 模式下会留残影：动画期间透明容器（g_ai_bar / pcmon
 * cont 等）覆盖的区域不产生绘制，动画结束后 LCD GRAM 里仍是旧屏像素。
 * 动画完成后延迟一帧强制整屏 invalidate，让新屏背景(COVER)重刷一遍清掉残影。 */
static lv_obj_t *s_switch_redraw_scr = NULL;

static void switch_redraw_cb(lv_timer_t *t)
{
    (void)t;
    if (s_switch_redraw_scr && lv_obj_is_valid(s_switch_redraw_scr))
        lv_obj_invalidate(s_switch_redraw_scr);   /* 整屏标脏，下一帧重绘 */
    s_switch_redraw_scr = NULL;
}

static void ui_switch(lv_obj_t *scr, bool back)
{
#if UI_ANIM_USE_MASK_FADE
    ui_switch_mask(scr);
#else
    lv_screen_load_anim(scr,
                        back ? LV_SCREEN_LOAD_ANIM_OVER_RIGHT : LV_SCREEN_LOAD_ANIM_OVER_LEFT,
                        APP_ANIM_MS, 0, false);
    /* 动画结束 + 一点余量后整屏重绘一次，消除透明容器区域的旧屏残影 */
    lv_timer_t *t = lv_timer_create(switch_redraw_cb, APP_ANIM_MS + 40, NULL);
    lv_timer_set_repeat_count(t, 1);      /* LVGL v9：执行一次 */
    lv_timer_set_auto_delete(t, true);    /* 执行后自动删除，回调里就不必再 delete */
    s_switch_redraw_scr = scr;
#endif
}

void ui_open_screen_anim(lv_obj_t *scr, app_id_t id)
{
    if (!scr) return;
    ui_switch(scr, false);      /* 进 App：新屏从右边压进来 */
    g_active_app = id;
    /* 系统信息定时器仅在“关于本机”屏可见时运行，进出时启停避免常驻空刷 */
    if (g_sysinfo_timer) {
        if (id == APP_SYSINFO) lv_timer_resume(g_sysinfo_timer);
        else                   lv_timer_pause(g_sysinfo_timer);
    }
}

/* 供 pvz.c 等外部界面调用: 跳回主界面（往回退，方向相反） */
void ui_go_home(void) {
    pc_mon_set_active(false);   /* 离开 App 界面，停止监控数据拉取 */
    g_active_app = APP_NONE;
    if (g_sysinfo_timer) lv_timer_pause(g_sysinfo_timer);
    ui_switch(g_home, true);    /* 回主页：主页从左边推回来 */
}

/* 打开某个 App 屏幕：仅记录待跳转 id，真正的建屏/加载放到主循环里执行。
 * 不能在这里同步建屏——此回调运行在 lv_timer_handler 的输入事件里，
 * 重入时一次性创建几百个 LVGL 对象会卡 >5s 触发看门狗复位。 */
static void open_screen_cb(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    g_pending_app = id;
}

/* 顶部状态栏（时间 + 电池），可复用 */
/* 唯一实例句柄: 由 lvgl_ui_bootstrap 在 lv_layer_top() 上创建一次,
 * 供游戏等需要全屏的界面临时隐藏/恢复 (ui_set_status_bar_visible)。 */
static lv_obj_t *g_status_bar = NULL;

void ui_set_status_bar_visible(bool vis)
{
    if (!g_status_bar) return;
    if (vis) lv_obj_clear_flag(g_status_bar, LV_OBJ_FLAG_HIDDEN);
    else     lv_obj_add_flag(g_status_bar, LV_OBJ_FLAG_HIDDEN);
}

static void make_status_bar(lv_obj_t *parent)
{
    lv_obj_t *bar = lv_obj_create(parent);
    g_status_bar = bar;
    lv_obj_set_size(bar, LCD_W, 22);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x05050A), 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_border_opa(bar, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(bar, 8, 0);
    lv_obj_t *clk = lv_label_create(bar);
    lv_label_set_text(clk, "--:--");   /* 占位，连上网校时后由主循环刷新为真实本地时间 */
    lv_obj_set_style_text_font(clk, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(clk, lv_color_white(), 0);
    if (g_status_clock_cnt < STATUS_CLK_MAX) {
        g_status_clocks[g_status_clock_cnt++] = clk;
    }

    /* WiFi 连接状态指示（颜色由 wifi_status_update 按连接状态改：
     * 灰=未连接 黄=连接中 绿=已连接 红=失败） */
    lv_obj_t *w = lv_label_create(bar);
    lv_label_set_text(w, LV_SYMBOL_WIFI);
    lv_obj_set_style_text_font(w, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(w, lv_color_hex(0x55556A), 0);
    if (g_wifi_icon_cnt < WIFI_ICON_MAX) {
        g_wifi_icons[g_wifi_icon_cnt++] = w;
        g_wifi_icons_dirty = true;   /* 让新图标在下一次刷新时拿到正确颜色 */
    }

    make_battery(bar);
}

/* 通用 App 屏幕框架：状态栏 + 返回栏（标题） */
static lv_obj_t *make_app_screen(const char *title)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x101018), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    lv_obj_set_style_border_opa(scr, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);   // 固定界面，不滚动
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);
    /* 状态栏由 lvgl_ui_bootstrap 在 lv_layer_top() 上统一创建，不随 screen 切换/滚动 */

    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_set_size(bar, LCD_W, 40);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, 0, 22);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x16161F), 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_border_opa(bar, LV_OPA_TRANSP, 0);
    /* 返回栏是纯展示条，关掉滚动（否则 lv_obj_create 默认带 SCROLLABLE，
     * 整条栏会被手指拖动上下滑，既无作用又空耗 LVGL 滚动引擎） */
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(bar, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(bar, 8, 0);
    lv_obj_set_style_pad_column(bar, 8, 0);
    lv_obj_t *bk = lv_button_create(bar);
    lv_obj_set_size(bk, 80, 32);
    lv_obj_t *bkl = lv_label_create(bk);
    lv_label_set_text(bkl, "< 返回");
    lv_obj_set_style_text_font(bkl, &lv_font_cn_16, 0);
    lv_obj_center(bkl);
    lv_obj_add_event_cb(bk, go_home_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *t = lv_label_create(bar);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(t, lv_color_white(), 0);
    lv_obj_set_style_pad_left(t, 10, 0);
    return scr;
}

/* ---------------- 背光亮度：LEDC PWM 驱动 LCD_BLK 引脚 ---------------- */
/* BLK 原来是普通 GPIO 常亮，这里改成 PWM 输出，占空比即亮度 */
#define BLK_PWM_FREQ_HZ   1000
#define BLK_PWM_RES       LEDC_TIMER_10_BIT                 /* 分辨率 10bit -> 0..1023 */
#define BLK_MAX_DUTY      ((1u << LEDC_TIMER_10_BIT) - 1u)
#define BLK_MIN_PERCENT   10        /* 最低亮度，避免调到 0 后屏幕全黑 */
#define BLK_DEFAULT_PERCENT 100

static uint8_t   g_brightness = BLK_DEFAULT_PERCENT;
static lv_obj_t *g_br_label   = NULL;   /* 亮度百分比数字标签 */
static lv_obj_t *g_vol_label  = NULL;   /* 音量百分比数字标签 */

/* 直接写 PWM 占空比，允许 0%（熄屏）；不修改 g_brightness */
static void backlight_raw_set(uint8_t percent)
{
    if (percent > 100) percent = 100;
    uint32_t duty = (uint32_t)BLK_MAX_DUTY * percent / 100;
    /* 注意：不能用 ledc_set_duty_and_update()！它属于 fade 系列 API，
     * 未安装 fade 服务时会直接返回 ESP_FAIL，占空比根本不会写入。
     * ledc_set_duty + ledc_update_duty 走非 fade 通路，不需要 fade 服务。 */
    esp_err_t e1 = ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    esp_err_t e2 = ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    if (e1 != ESP_OK || e2 != ESP_OK) {
        ESP_LOGE("BLK", "duty %lu failed (set=%d upd=%d)", (unsigned long)duty, (int)e1, (int)e2);
    }
}

/* 设置背光亮度（percent: BLK_MIN_PERCENT ~ 100），同时记录用户亮度 */
static void backlight_set(uint8_t percent)
{
    if (percent < BLK_MIN_PERCENT) percent = BLK_MIN_PERCENT;
    if (percent > 100) percent = 100;
    g_brightness = percent;
    s_wake_brightness = percent;
    backlight_raw_set(percent);
}

/* 唤醒屏幕：恢复用户亮度并重置空闲计时（触摸 / 闹钟 / 关闭熄屏开关共用） */
static void screen_wake(void)
{
    s_last_touch_ms = lv_tick_get();
    if (s_screen_sleeping) {
        s_screen_sleeping = false;
        backlight_set(s_wake_brightness);
    }
}

/* 空闲熄屏轮询：30 秒无触摸则灭背光；唤醒由 screen_wake() 处理 */
static void screen_sleep_poll(void)
{
    if (!g_sleep_enabled || s_screen_sleeping) return;
    if (s_last_touch_ms && (lv_tick_get() - s_last_touch_ms) >= SCREEN_SLEEP_MS) {
        s_screen_sleeping = true;
        backlight_raw_set(0);
    }
}

/* 初始化 LEDC，把 LCD_BLK 接到 PWM 通道上 */
static void backlight_init(void)
{
    ledc_timer_config_t tcfg = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .duty_resolution = BLK_PWM_RES,
        .timer_num       = LEDC_TIMER_0,
        .freq_hz         = BLK_PWM_FREQ_HZ,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&tcfg));

    /* 注意：intr_type 在新版 IDF 已废弃，不要赋值，否则会有编译告警 */
    ledc_channel_config_t ccfg = {
        .gpio_num   = LCD_BLK_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = LEDC_CHANNEL_0,
        .timer_sel  = LEDC_TIMER_0,
        .duty       = BLK_MAX_DUTY,      /* 默认最亮 */
        .hpoint     = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ccfg));
    ESP_LOGI("BLK", "LEDC ready: GPIO%d, %luHz, %dbit",
             (int)LCD_BLK_GPIO,
             (unsigned long)ledc_get_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0),
             (int)LEDC_TIMER_10_BIT);
}

/* 亮度滑块回调 */
static void brightness_cb(lv_event_t *e)
{
    lv_obj_t *sl = lv_event_get_target(e);
    int v = lv_slider_get_value(sl);
    backlight_set((uint8_t)v);
    if (g_br_label) {
        lv_label_set_text_fmt(g_br_label, "%d%%", v);
    }
}

/* 自动熄屏开关 */
static void sleep_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    g_sleep_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    screen_wake();
}

/* 音量滑块回调：audio_player 内部是软件数字增益(sample×vol/100)，
 * set_volume 通过命令队列下发到播放任务，从 LVGL 任务调用安全。 */
static void volume_cb(lv_event_t *e)
{
    lv_obj_t *sl = lv_event_get_target(e);
    int v = lv_slider_get_value(sl);
    audio_player_set_volume((uint8_t)v);
    if (g_vol_label) lv_label_set_text_fmt(g_vol_label, "%d%%", v);
}

/* AI 回复自动播报开关 */
static void tts_auto_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    g_tts_auto = lv_obj_has_state(sw, LV_STATE_CHECKED);
}

/* USB 模式互斥：U盘 / UAC 声卡 / CDC 调试口 / 网络共享四选一（共用 USB 口） */
static void usb_msc_switch_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (on && s_usb_msc_pending == 0) {
        if (g_usb_uac_switch) lv_obj_clear_state(g_usb_uac_switch, LV_STATE_CHECKED);
        if (g_usb_cdc_switch) lv_obj_clear_state(g_usb_cdc_switch, LV_STATE_CHECKED);
        if (g_usb_ncm_switch) lv_obj_clear_state(g_usb_ncm_switch, LV_STATE_CHECKED);
        s_usb_uac_pending = -1;
        s_usb_cdc_pending = -1;
        s_usb_ncm_pending = -1;
        s_usb_msc_pending = 1;
        if (g_usb_msc_label) lv_label_set_text(g_usb_msc_label, "正在切换U盘模式...");
    } else if (!on && s_usb_msc_pending == 0) {
        s_usb_msc_pending = -1;
        if (g_usb_msc_label) lv_label_set_text(g_usb_msc_label, "正在恢复SD卡...");
    }
}

/* USB 声卡开关：只置 pending，实际切换在主循环做 */
static void usb_uac_switch_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (on && s_usb_uac_pending == 0) {
        if (g_usb_msc_switch) lv_obj_clear_state(g_usb_msc_switch, LV_STATE_CHECKED);
        if (g_usb_cdc_switch) lv_obj_clear_state(g_usb_cdc_switch, LV_STATE_CHECKED);
        if (g_usb_ncm_switch) lv_obj_clear_state(g_usb_ncm_switch, LV_STATE_CHECKED);
        s_usb_msc_pending = -1;
        s_usb_cdc_pending = -1;
        s_usb_ncm_pending = -1;
        s_usb_uac_pending = 1;
        if (g_usb_uac_label) lv_label_set_text(g_usb_uac_label, "正在切换USB声卡...");
    } else if (!on && s_usb_uac_pending == 0) {
        s_usb_uac_pending = -1;
        if (g_usb_uac_label) lv_label_set_text(g_usb_uac_label, "正在关闭USB声卡...");
    }
}

/* USB CDC 调试口开关 */
static void usb_cdc_switch_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (on && s_usb_cdc_pending == 0) {
        if (g_usb_msc_switch) lv_obj_clear_state(g_usb_msc_switch, LV_STATE_CHECKED);
        if (g_usb_uac_switch) lv_obj_clear_state(g_usb_uac_switch, LV_STATE_CHECKED);
        if (g_usb_ncm_switch) lv_obj_clear_state(g_usb_ncm_switch, LV_STATE_CHECKED);
        s_usb_msc_pending = -1;
        s_usb_uac_pending = -1;
        s_usb_ncm_pending = -1;
        s_usb_cdc_pending = 1;
        if (g_usb_cdc_label) lv_label_set_text(g_usb_cdc_label, "正在切换USB调试口...");
    } else if (!on && s_usb_cdc_pending == 0) {
        s_usb_cdc_pending = -1;
        if (g_usb_cdc_label) lv_label_set_text(g_usb_cdc_label, "正在关闭USB调试口...");
    }
}

/* USB 网络共享开关：只置 pending，实际切换在主循环做 */
static void usb_ncm_switch_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (on && s_usb_ncm_pending == 0) {
        if (g_usb_msc_switch) lv_obj_clear_state(g_usb_msc_switch, LV_STATE_CHECKED);
        if (g_usb_uac_switch) lv_obj_clear_state(g_usb_uac_switch, LV_STATE_CHECKED);
        if (g_usb_cdc_switch) lv_obj_clear_state(g_usb_cdc_switch, LV_STATE_CHECKED);
        s_usb_msc_pending = -1;
        s_usb_uac_pending = -1;
        s_usb_cdc_pending = -1;
        s_usb_ncm_pending = 1;
        if (g_usb_ncm_label) lv_label_set_text(g_usb_ncm_label, "正在切换USB网络共享...");
    } else if (!on && s_usb_ncm_pending == 0) {
        s_usb_ncm_pending = -1;
        if (g_usb_ncm_label) lv_label_set_text(g_usb_ncm_label, "正在关闭USB网络共享...");
    }
}

/* 主循环调用：执行 NCM 切换 */
static void usb_ncm_periodic(void)
{
    if (s_usb_ncm_pending == 0) return;
    int cmd = s_usb_ncm_pending;
    s_usb_ncm_pending = 0;

    esp_err_t err;
    if (cmd > 0) {
        err = usb_ncm_start();
        if (g_usb_ncm_label)
            lv_label_set_text(g_usb_ncm_label,
                err == ESP_OK ? "USB网络：电脑经ESP32的WiFi上网" : "启动失败：请先连WiFi，见串口日志");
    } else {
        err = usb_ncm_stop();
        if (g_usb_ncm_label)
            lv_label_set_text(g_usb_ncm_label, err == ESP_OK ? "USB网络：关闭" : "关闭失败");
    }
    if (g_usb_ncm_switch) {
        if (usb_ncm_is_active()) lv_obj_add_state(g_usb_ncm_switch, LV_STATE_CHECKED);
        else                    lv_obj_clear_state(g_usb_ncm_switch, LV_STATE_CHECKED);
    }
}

/* 主循环调用：执行 CDC 调试口切换 */
static void usb_cdc_periodic(void)
{
    if (s_usb_cdc_pending == 0) return;
    int cmd = s_usb_cdc_pending;
    s_usb_cdc_pending = 0;

    esp_err_t err;
    if (cmd > 0) {
        err = usb_cdc_start();
        if (g_usb_cdc_label)
            lv_label_set_text(g_usb_cdc_label,
                err == ESP_OK ? "USB调试口：电脑出现COM口，可收发" : "调试口启动失败，见串口日志");
    } else {
        err = usb_cdc_stop();
        if (g_usb_cdc_label)
            lv_label_set_text(g_usb_cdc_label, err == ESP_OK ? "USB调试口：关闭" : "关闭失败");
    }
    if (g_usb_cdc_switch) {
        if (usb_cdc_is_active()) lv_obj_add_state(g_usb_cdc_switch, LV_STATE_CHECKED);
        else                    lv_obj_clear_state(g_usb_cdc_switch, LV_STATE_CHECKED);
    }
}

/* 主循环调用：执行 UAC 声卡切换 */
static void usb_uac_periodic(void)
{
    if (s_usb_uac_pending == 0) return;
    int cmd = s_usb_uac_pending;
    s_usb_uac_pending = 0;

    esp_err_t err;
    if (cmd > 0) {
        err = usb_uac_start();
        if (g_usb_uac_label)
            lv_label_set_text(g_usb_uac_label,
                err == ESP_OK ? "USB声卡：电脑可见 喇叭+麦克风" : "声卡启动失败，见串口日志");
    } else {
        err = usb_uac_stop();
        if (g_usb_uac_label)
            lv_label_set_text(g_usb_uac_label, err == ESP_OK ? "USB声卡：关闭" : "关闭失败");
    }
    if (g_usb_uac_switch) {
        if (usb_uac_is_active()) lv_obj_add_state(g_usb_uac_switch, LV_STATE_CHECKED);
        else                    lv_obj_clear_state(g_usb_uac_switch, LV_STATE_CHECKED);
    }
}

/* 主循环调用：执行 U 盘模式切换（阻塞操作放这里，不卡 LVGL 回调） */
static void usb_msc_periodic(void)
{
    if (s_usb_msc_pending == 0) return;
    int cmd = s_usb_msc_pending;
    s_usb_msc_pending = 0;

    esp_err_t err;
    if (cmd > 0) {
        err = usb_msc_start();
        if (g_usb_msc_label)
            lv_label_set_text(g_usb_msc_label,
                err == ESP_OK ? "U盘模式：SD卡已交给电脑" : "U盘启动失败，见串口日志");
    } else {
        err = usb_msc_stop();
        if (g_usb_msc_label)
            lv_label_set_text(g_usb_msc_label,
                err == ESP_OK ? "U盘模式：关闭" : "恢复失败，请复位设备");
    }

    /* 用实际状态校正开关（失败时弹回） */
    if (g_usb_msc_switch) {
        bool active = usb_msc_is_active();
        if (active) lv_obj_add_state(g_usb_msc_switch, LV_STATE_CHECKED);
        else        lv_obj_clear_state(g_usb_msc_switch, LV_STATE_CHECKED);
    }
}

/* 设置列表里的一条手机风格分隔线（左右各留 14px 缩进） */
static void settings_add_separator(lv_obj_t *parent)
{
    lv_obj_t *sep = lv_obj_create(parent);
    lv_obj_set_width(sep, LV_PCT(100));
    lv_obj_set_height(sep, 1);
    lv_obj_set_style_margin_left(sep, 14, 0);
    lv_obj_set_style_margin_right(sep, 14, 0);
    lv_obj_set_style_bg_color(sep, lv_color_hex(0x2A2A33), 0);
    lv_obj_set_style_border_opa(sep, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(sep, 0, 0);
    lv_obj_set_style_pad_all(sep, 0, 0);
    lv_obj_clear_flag(sep, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(sep, LV_SCROLLBAR_MODE_OFF);
}

/* “关于本机”行：点开系统信息屏（复用 APP_SYSINFO，走延迟跳转避免看门狗） */
static void settings_about_cb(lv_event_t *e)
{
    (void)e;
    g_pending_app = APP_SYSINFO;
}

/* “系统诊断”行：打开环形日志缓冲查看页 */
static void settings_log_cb(lv_event_t *e)
{
    (void)e;
    g_pending_app = APP_LOG;
}

/* 设置界面：手机风格的设置列表（可滚动），亮度为其中一项 */
static void build_settings_screen(lv_obj_t *scr)
{
    /* 滚动列表容器：顶部 66px 留给 make_app_screen 的返回栏 */
    lv_obj_t *list = lv_obj_create(scr);
    lv_obj_set_size(list, LCD_W, LCD_H - 66);
    lv_obj_align(list, LV_ALIGN_TOP_LEFT, 0, 66);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(list, 0, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_pad_row(list, 0, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);

    /* ---------- 亮度 ---------- */
    lv_obj_t *br = lv_obj_create(list);
    lv_obj_set_width(br, LV_PCT(100));
    lv_obj_set_height(br, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(br, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(br, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(br, 0, 0);
    lv_obj_set_style_pad_hor(br, 14, 0);
    lv_obj_set_style_pad_top(br, 14, 0);
    lv_obj_set_style_pad_bottom(br, 14, 0);
    lv_obj_set_style_pad_row(br, 8, 0);
    lv_obj_set_flex_flow(br, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(br, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(br, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *br_head = lv_obj_create(br);
    lv_obj_set_width(br_head, LV_PCT(100));
    lv_obj_set_height(br_head, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(br_head, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(br_head, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(br_head, 0, 0);
    lv_obj_set_style_pad_all(br_head, 0, 0);
    lv_obj_set_flex_flow(br_head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(br_head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(br_head, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(br_head, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *cap = lv_label_create(br_head);
    lv_label_set_text(cap, "亮度");
    lv_obj_set_style_text_font(cap, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(cap, lv_color_white(), 0);

    g_br_label = lv_label_create(br_head);
    lv_label_set_text_fmt(g_br_label, "%d%%", g_brightness);
    lv_obj_set_style_text_font(g_br_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_br_label, lv_color_hex(0x9AA0B5), 0);
    lv_obj_clear_flag(g_br_label, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *sl = lv_slider_create(br);
    lv_obj_set_width(sl, LV_PCT(100));
    lv_obj_set_height(sl, 12);
    lv_slider_set_range(sl, BLK_MIN_PERCENT, 100);
    lv_slider_set_value(sl, g_brightness, LV_ANIM_OFF);
    lv_obj_set_scrollbar_mode(sl, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(sl, brightness_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* ---------- 自动熄屏 ---------- */
    lv_obj_t *sleeprow = lv_obj_create(list);
    lv_obj_set_width(sleeprow, LV_PCT(100));
    lv_obj_set_height(sleeprow, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(sleeprow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(sleeprow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(sleeprow, 0, 0);
    lv_obj_set_style_pad_hor(sleeprow, 14, 0);
    lv_obj_set_style_pad_top(sleeprow, 14, 0);
    lv_obj_set_style_pad_bottom(sleeprow, 14, 0);
    lv_obj_set_flex_flow(sleeprow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sleeprow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(sleeprow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(sleeprow, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *slp = lv_label_create(sleeprow);
    lv_label_set_text(slp, "自动熄屏");
    lv_obj_set_style_text_font(slp, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(slp, lv_color_white(), 0);
    lv_obj_clear_flag(slp, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *slpsw = lv_switch_create(sleeprow);
    if (g_sleep_enabled) lv_obj_add_state(slpsw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(slpsw, sleep_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *slphint = lv_label_create(list);
    lv_obj_set_width(slphint, LV_PCT(100));
    lv_label_set_text(slphint, "30 秒无触摸自动熄屏，任意触摸唤醒");
    lv_obj_set_style_text_font(slphint, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(slphint, lv_color_hex(0x9AA0B5), 0);
    lv_obj_set_style_pad_left(slphint, 14, 0);
    lv_obj_clear_flag(slphint, LV_OBJ_FLAG_CLICKABLE);

    settings_add_separator(list);

    /* ---------- 喇叭音量 ---------- */
    lv_obj_t *vol = lv_obj_create(list);
    lv_obj_set_width(vol, LV_PCT(100));
    lv_obj_set_height(vol, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(vol, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(vol, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(vol, 0, 0);
    lv_obj_set_style_pad_hor(vol, 14, 0);
    lv_obj_set_style_pad_top(vol, 14, 0);
    lv_obj_set_style_pad_bottom(vol, 14, 0);
    lv_obj_set_style_pad_row(vol, 8, 0);
    lv_obj_set_flex_flow(vol, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(vol, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(vol, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(vol, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *vol_head = lv_obj_create(vol);
    lv_obj_set_width(vol_head, LV_PCT(100));
    lv_obj_set_height(vol_head, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(vol_head, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(vol_head, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(vol_head, 0, 0);
    lv_obj_set_style_pad_all(vol_head, 0, 0);
    lv_obj_set_flex_flow(vol_head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(vol_head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(vol_head, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(vol_head, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *vcap = lv_label_create(vol_head);
    lv_label_set_text(vcap, "喇叭音量");
    lv_obj_set_style_text_font(vcap, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(vcap, lv_color_white(), 0);

    g_vol_label = lv_label_create(vol_head);
    lv_label_set_text_fmt(g_vol_label, "%d%%", (int)g_audio.volume);
    lv_obj_set_style_text_font(g_vol_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_vol_label, lv_color_hex(0x9AA0B5), 0);
    lv_obj_clear_flag(g_vol_label, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *vsl = lv_slider_create(vol);
    lv_obj_set_width(vsl, LV_PCT(100));
    lv_obj_set_height(vsl, 12);
    lv_slider_set_range(vsl, 0, 100);
    lv_slider_set_value(vsl, (int)g_audio.volume, LV_ANIM_OFF);
    lv_obj_set_scrollbar_mode(vsl, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(vsl, volume_cb, LV_EVENT_VALUE_CHANGED, NULL);

    settings_add_separator(list);

    /* ---------- AI 回复自动播报 ---------- */
    lv_obj_t *ttsrow = lv_obj_create(list);
    lv_obj_set_width(ttsrow, LV_PCT(100));
    lv_obj_set_height(ttsrow, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(ttsrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(ttsrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(ttsrow, 0, 0);
    lv_obj_set_style_pad_hor(ttsrow, 14, 0);
    lv_obj_set_style_pad_top(ttsrow, 14, 0);
    lv_obj_set_style_pad_bottom(ttsrow, 14, 0);
    lv_obj_set_flex_flow(ttsrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ttsrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(ttsrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(ttsrow, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *ttsl = lv_label_create(ttsrow);
    lv_label_set_text(ttsl, "AI回复自动播报");
    lv_obj_set_style_text_font(ttsl, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(ttsl, lv_color_white(), 0);
    lv_obj_clear_flag(ttsl, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *ttssw = lv_switch_create(ttsrow);
    /* 默认关：不 add_state；开关状态由 g_tts_auto 控制 */
    lv_obj_add_event_cb(ttssw, tts_auto_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* ---------- USB 模拟U盘 ---------- */
    lv_obj_t *usbrow = lv_obj_create(list);
    lv_obj_set_width(usbrow, LV_PCT(100));
    lv_obj_set_height(usbrow, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(usbrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(usbrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(usbrow, 0, 0);
    lv_obj_set_style_pad_hor(usbrow, 14, 0);
    lv_obj_set_style_pad_top(usbrow, 14, 0);
    lv_obj_set_style_pad_bottom(usbrow, 14, 0);
    lv_obj_set_flex_flow(usbrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(usbrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(usbrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(usbrow, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *usbl = lv_label_create(usbrow);
    lv_label_set_text(usbl, "USB模拟U盘");
    lv_obj_set_style_text_font(usbl, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(usbl, lv_color_white(), 0);
    lv_obj_clear_flag(usbl, LV_OBJ_FLAG_CLICKABLE);

    g_usb_msc_switch = lv_switch_create(usbrow);
    lv_obj_clear_state(g_usb_msc_switch, LV_STATE_CHECKED);   /* 默认关 */
    lv_obj_add_event_cb(g_usb_msc_switch, usb_msc_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* 状态提示（切换结果 / 电脑连接状态） */
    g_usb_msc_label = lv_label_create(list);
    lv_obj_set_width(g_usb_msc_label, LV_PCT(100));
    lv_label_set_text(g_usb_msc_label, "开启后SD卡交给电脑，音乐/录音/TTS暂停");
    lv_obj_set_style_text_font(g_usb_msc_label, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_usb_msc_label, lv_color_hex(0x9AA0B5), 0);
    lv_obj_set_style_pad_left(g_usb_msc_label, 14, 0);
    lv_obj_clear_flag(g_usb_msc_label, LV_OBJ_FLAG_CLICKABLE);

    /* ---------- USB 声卡（UAC）：与 U盘二选一 ---------- */
    lv_obj_t *uacrow = lv_obj_create(list);
    lv_obj_set_width(uacrow, LV_PCT(100));
    lv_obj_set_height(uacrow, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(uacrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(uacrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(uacrow, 0, 0);
    lv_obj_set_style_pad_hor(uacrow, 14, 0);
    lv_obj_set_style_pad_top(uacrow, 14, 0);
    lv_obj_set_style_pad_bottom(uacrow, 14, 0);
    lv_obj_set_flex_flow(uacrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(uacrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(uacrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(uacrow, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *uacl = lv_label_create(uacrow);
    lv_label_set_text(uacl, "USB声卡(免驱)");
    lv_obj_set_style_text_font(uacl, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(uacl, lv_color_white(), 0);
    lv_obj_clear_flag(uacl, LV_OBJ_FLAG_CLICKABLE);

    g_usb_uac_switch = lv_switch_create(uacrow);
    lv_obj_clear_state(g_usb_uac_switch, LV_STATE_CHECKED);   /* 默认关 */
    lv_obj_add_event_cb(g_usb_uac_switch, usb_uac_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    g_usb_uac_label = lv_label_create(list);
    lv_obj_set_width(g_usb_uac_label, LV_PCT(100));
    lv_label_set_text(g_usb_uac_label, "开启后电脑把ESP32当麦克风+喇叭，音乐/录音暂停");
    lv_obj_set_style_text_font(g_usb_uac_label, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_usb_uac_label, lv_color_hex(0x9AA0B5), 0);
    lv_obj_set_style_pad_left(g_usb_uac_label, 14, 0);
    lv_obj_clear_flag(g_usb_uac_label, LV_OBJ_FLAG_CLICKABLE);

    /* ---------- USB CDC 调试串口 ---------- */
    lv_obj_t *cdcrow = lv_obj_create(list);
    lv_obj_set_width(cdcrow, LV_PCT(100));
    lv_obj_set_height(cdcrow, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(cdcrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(cdcrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(cdcrow, 0, 0);
    lv_obj_set_style_pad_hor(cdcrow, 14, 0);
    lv_obj_set_style_pad_top(cdcrow, 14, 0);
    lv_obj_set_style_pad_bottom(cdcrow, 14, 0);
    lv_obj_set_flex_flow(cdcrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cdcrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(cdcrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(cdcrow, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *cdcl = lv_label_create(cdcrow);
    lv_label_set_text(cdcl, "USB调试串口");
    lv_obj_set_style_text_font(cdcl, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(cdcl, lv_color_white(), 0);
    lv_obj_clear_flag(cdcl, LV_OBJ_FLAG_CLICKABLE);

    g_usb_cdc_switch = lv_switch_create(cdcrow);
    lv_obj_clear_state(g_usb_cdc_switch, LV_STATE_CHECKED);   /* 默认关 */
    lv_obj_add_event_cb(g_usb_cdc_switch, usb_cdc_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    g_usb_cdc_label = lv_label_create(list);
    lv_obj_set_width(g_usb_cdc_label, LV_PCT(100));
    lv_label_set_text(g_usb_cdc_label, "开启后电脑出现COM口，可收发文本/查看状态");
    lv_obj_set_style_text_font(g_usb_cdc_label, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_usb_cdc_label, lv_color_hex(0x9AA0B5), 0);
    lv_obj_set_style_pad_left(g_usb_cdc_label, 14, 0);
    lv_obj_clear_flag(g_usb_cdc_label, LV_OBJ_FLAG_CLICKABLE);

    /* ---------- USB 网络共享（NCM） ---------- */
    lv_obj_t *ncmrow = lv_obj_create(list);
    lv_obj_set_width(ncmrow, LV_PCT(100));
    lv_obj_set_height(ncmrow, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(ncmrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(ncmrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(ncmrow, 0, 0);
    lv_obj_set_style_pad_hor(ncmrow, 14, 0);
    lv_obj_set_style_pad_top(ncmrow, 14, 0);
    lv_obj_set_style_pad_bottom(ncmrow, 14, 0);
    lv_obj_set_flex_flow(ncmrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ncmrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(ncmrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(ncmrow, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *ncml = lv_label_create(ncmrow);
    lv_label_set_text(ncml, "USB网络共享");
    lv_obj_set_style_text_font(ncml, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(ncml, lv_color_white(), 0);
    lv_obj_clear_flag(ncml, LV_OBJ_FLAG_CLICKABLE);

    g_usb_ncm_switch = lv_switch_create(ncmrow);
    lv_obj_clear_state(g_usb_ncm_switch, LV_STATE_CHECKED);   /* 默认关 */
    lv_obj_add_event_cb(g_usb_ncm_switch, usb_ncm_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    g_usb_ncm_label = lv_label_create(list);
    lv_obj_set_width(g_usb_ncm_label, LV_PCT(100));
    lv_label_set_text(g_usb_ncm_label, "需先连WiFi；开启后电脑经USB共享网络");
    lv_obj_set_style_text_font(g_usb_ncm_label, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_usb_ncm_label, lv_color_hex(0x9AA0B5), 0);
    lv_obj_set_style_pad_left(g_usb_ncm_label, 14, 0);
    lv_obj_clear_flag(g_usb_ncm_label, LV_OBJ_FLAG_CLICKABLE);

    settings_add_separator(list);

    /* ---------- AI 聊天 Key / 平台 ---------- */
    lv_obj_t *aikey = lv_obj_create(list);
    lv_obj_set_width(aikey, LV_PCT(100));
    lv_obj_set_height(aikey, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(aikey, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(aikey, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(aikey, 0, 0);
    lv_obj_set_style_pad_hor(aikey, 14, 0);
    lv_obj_set_style_pad_top(aikey, 14, 0);
    lv_obj_set_style_pad_bottom(aikey, 14, 0);
    lv_obj_set_flex_flow(aikey, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(aikey, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(aikey, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(aikey, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(aikey, ai_key_open_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *ait = lv_label_create(aikey);
    lv_label_set_text(ait, "AI聊天 Key / 平台");
    lv_obj_set_style_text_font(ait, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(ait, lv_color_white(), 0);
    lv_obj_clear_flag(ait, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *aichev = lv_label_create(aikey);
    lv_label_set_text(aichev, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(aichev, lv_color_hex(0x9AA0B5), 0);
    lv_obj_clear_flag(aichev, LV_OBJ_FLAG_CLICKABLE);

    settings_add_separator(list);

    /* ---------- 系统诊断 ---------- */
    lv_obj_t *logrow = lv_obj_create(list);
    lv_obj_set_width(logrow, LV_PCT(100));
    lv_obj_set_height(logrow, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(logrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(logrow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(logrow, 0, 0);
    lv_obj_set_style_pad_hor(logrow, 14, 0);
    lv_obj_set_style_pad_top(logrow, 14, 0);
    lv_obj_set_style_pad_bottom(logrow, 14, 0);
    lv_obj_set_flex_flow(logrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(logrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(logrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(logrow, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(logrow, settings_log_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lt = lv_label_create(logrow);
    lv_label_set_text(lt, "系统诊断");
    lv_obj_set_style_text_font(lt, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(lt, lv_color_white(), 0);
    lv_obj_clear_flag(lt, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *lchev = lv_label_create(logrow);
    lv_label_set_text(lchev, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(lchev, lv_color_hex(0x9AA0B5), 0);
    lv_obj_clear_flag(lchev, LV_OBJ_FLAG_CLICKABLE);

    settings_add_separator(list);

    /* ---------- 关于本机 ---------- */
    lv_obj_t *about = lv_obj_create(list);
    lv_obj_set_width(about, LV_PCT(100));
    lv_obj_set_height(about, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(about, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(about, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(about, 0, 0);
    lv_obj_set_style_pad_hor(about, 14, 0);
    lv_obj_set_style_pad_top(about, 14, 0);
    lv_obj_set_style_pad_bottom(about, 14, 0);
    lv_obj_set_flex_flow(about, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(about, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(about, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(about, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(about, settings_about_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *at = lv_label_create(about);
    lv_label_set_text(at, "关于本机");
    lv_obj_set_style_text_font(at, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(at, lv_color_white(), 0);
    lv_obj_clear_flag(at, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *chev = lv_label_create(about);
    lv_label_set_text(chev, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(chev, lv_color_hex(0x9AA0B5), 0);
    lv_obj_clear_flag(chev, LV_OBJ_FLAG_CLICKABLE);
}

/* 在 App 屏幕中央放一行占位文字 */
static void add_placeholder(lv_obj_t *scr, const char *msg)
{
    lv_obj_t *l = lv_label_create(scr);
    lv_label_set_text(l, msg);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, LCD_W - 40);
    lv_obj_set_style_text_font(l, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0x9AA0B5), 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
}

/* 主界面上的一个 App 按钮（真正的 lv_button，放在最顶层，固定且可点） */
static lv_obj_t *make_app_button(lv_obj_t *parent, const lv_image_dsc_t *app_icon, const char *name,
                                 lv_color_t color, int app_id)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 88, 88);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);     // 按钮本身透明，里面用色块当图标
    lv_obj_set_style_shadow_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(btn, 8, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1A1A24), LV_STATE_PRESSED);  // 按下时给点反馈

    lv_obj_t *icon = lv_obj_create(btn);
    lv_obj_set_size(icon, 52, 52);
    lv_obj_set_style_bg_color(icon, color, 0);
    lv_obj_set_style_radius(icon, 14, 0);
    lv_obj_set_style_border_opa(icon, LV_OPA_TRANSP, 0);
    /* 图标本身不滚动、不显示滚动条（否则按下/拖动时会出现滑动条痕迹） */
    lv_obj_clear_flag(icon, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(icon, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE);   // 图标本身不拦截，点击落到按钮上
    lv_obj_t *g = lv_image_create(icon);
    lv_image_set_src(g, app_icon);
    /* A8 只有 alpha 通道，必须指定着色颜色才会显示（recolor_opa 默认为 0，纯 A8 不会被绘制） */
    lv_obj_set_style_image_recolor(g, lv_color_white(), 0);
    lv_obj_set_style_image_recolor_opa(g, LV_OPA_COVER, 0);
    lv_obj_clear_flag(g, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(g, LV_OBJ_FLAG_CLICKABLE);   // 图标本身不拦截，点击落到按钮上
    lv_obj_center(g);

    lv_obj_t *nm = lv_label_create(btn);
    lv_label_set_text(nm, name);
    lv_obj_set_style_text_color(nm, lv_color_white(), 0);
    lv_obj_set_style_text_font(nm, &lv_font_cn_16, 0);
    lv_obj_clear_flag(nm, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(nm, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(nm, LV_OBJ_FLAG_CLICKABLE);     // 名称本身不拦截，点击落到按钮上
    /* 按钮自身也确保不滚动、不显示滚动条 */
    lv_obj_set_scrollbar_mode(btn, LV_SCROLLBAR_MODE_OFF);

    lv_obj_add_event_cb(btn, open_screen_cb, LV_EVENT_CLICKED, (void *)(intptr_t)app_id);
    return btn;
}

/* 无位图图标时，用单个汉字字形当图标（项目里 10 个 A8 图标已被首页用满，
 * 计时器这类暂无位图图标的 App 用「时」做极简图标，避免复用导致重复） */
static lv_obj_t *make_app_button_glyph(lv_obj_t *parent, const char *glyph, const char *name,
                                      lv_color_t color, int app_id)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 88, 88);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(btn, 8, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1A1A24), LV_STATE_PRESSED);

    lv_obj_t *icon = lv_obj_create(btn);
    lv_obj_set_size(icon, 52, 52);
    lv_obj_set_style_bg_color(icon, color, 0);
    lv_obj_set_style_radius(icon, 14, 0);
    lv_obj_set_style_border_opa(icon, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(icon, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(icon, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *g = lv_label_create(icon);
    lv_label_set_text(g, glyph);
    lv_obj_set_style_text_color(g, lv_color_white(), 0);
    lv_obj_set_style_text_font(g, &lv_font_cn_16, 0);
    lv_obj_clear_flag(g, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(g, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(g);

    lv_obj_t *nm = lv_label_create(btn);
    lv_label_set_text(nm, name);
    lv_obj_set_style_text_color(nm, lv_color_white(), 0);
    lv_obj_set_style_text_font(nm, &lv_font_cn_16, 0);
    lv_obj_clear_flag(nm, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(nm, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(nm, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scrollbar_mode(btn, LV_SCROLLBAR_MODE_OFF);

    lv_obj_add_event_cb(btn, open_screen_cb, LV_EVENT_CLICKED, (void *)(intptr_t)app_id);
    return btn;
}

/* 预渲染后的主界面壁纸: 把"壁纸 × 50% + 底色 0x0B0B12"预先 CPU 混合,
 * 运行时 LVGL 只 blit 这个 buffer(opa=COVER, 无 alpha 混合), 滑动 FPS 40→60+。
 * 一次性 CPU 混合 153KB, 初始化 ~30ms, 可接受。 */
static lv_image_dsc_t s_home_bg_dsc = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565,
        .flags = 0,
        .w = 320,
        .h = 240,
        .stride = 640,
        .reserved_2 = 0,
    },
    .data_size = 320 * 240 * 2,
    .data = NULL,
};

static void prerender_home_bg(void)
{
    /* 分配 PSRAM buffer, 320×240×2 = 153600 字节 */
    void *buf = heap_caps_malloc(s_home_bg_dsc.data_size, MALLOC_CAP_SPIRAM);
    if (!buf) {
        ESP_LOGE("UI", "home bg prerender alloc failed (need %u)", s_home_bg_dsc.data_size);
        return;
    }

    /* 底色 0x0B0B12 转 RGB565 (5-6-5 通道) */
    uint16_t dst_r = (0x0B >> 3) & 0x1F;
    uint16_t dst_g = (0x0B >> 2) & 0x3F;
    uint16_t dst_b = (0x12 >> 3) & 0x1F;

    /* 壁纸 RGB565 数据(小端, LV_COLOR_16_SWAP=0) */
    const uint8_t *src = bg_home_img.data;

    /* 50% alpha 混合: out = (src + dst) / 2, 用整数加法+移位避免除法 */
    for (uint32_t i = 0; i < 320 * 240; i++) {
        uint16_t px = src[i * 2] | (src[i * 2 + 1] << 8);
        uint16_t sr = (px >> 11) & 0x1F;
        uint16_t sg = (px >> 5) & 0x3F;
        uint16_t sb = px & 0x1F;

        uint16_t out_r = (sr + dst_r) >> 1;
        uint16_t out_g = (sg + dst_g) >> 1;
        uint16_t out_b = (sb + dst_b) >> 1;

        uint16_t out_px = (out_r << 11) | (out_g << 5) | out_b;
        ((uint8_t *)buf)[i * 2]     = (uint8_t)(out_px & 0xFF);
        ((uint8_t *)buf)[i * 2 + 1] = (uint8_t)((out_px >> 8) & 0xFF);
    }

    s_home_bg_dsc.data = (const uint8_t *)buf;
    ESP_LOGI("UI", "home bg prerendered: %u bytes at %p", s_home_bg_dsc.data_size, buf);
}

/* 构建主界面：状态栏 + 固定位置的 6 个 lv_button（直接挂在主界面上，
 * 主界面已设为不可滚动，所以按钮固定不动且能被正常命中点击） */
static void build_home(void)
{
    g_home = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_home, lv_color_hex(0x0B0B12), 0);
    lv_obj_set_style_bg_opa(g_home, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_home, 0, 0);
    lv_obj_set_style_border_opa(g_home, LV_OPA_TRANSP, 0);
    /* 预渲染壁纸: 把壁纸 + 底色 50% 混合预先算好, 运行时只 blit 不混合。
     * 关键: opa=COVER 让 LVGL 跳过 alpha 混合, 只 memcpy draw buf, 滑动快一倍。
     * 预渲染失败则回退到原 alpha 混合方案(慢但能显示)。 */
    prerender_home_bg();
    if (s_home_bg_dsc.data) {
        lv_obj_set_style_bg_image_src(g_home, &s_home_bg_dsc, 0);
        lv_obj_set_style_bg_image_opa(g_home, LV_OPA_COVER, 0);
    } else {
        lv_obj_set_style_bg_image_src(g_home, &bg_home_img, 0);
        lv_obj_set_style_bg_image_opa(g_home, LV_OPA_50, 0);
    }
    /* 7 个 App 排成 3 列 × 3 行，第 3 行超出 240px 屏幕，允许竖直滚动翻到 */
    lv_obj_add_flag(g_home, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(g_home, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_home, LV_SCROLLBAR_MODE_AUTO);
    /* 状态栏由 lvgl_ui_bootstrap 在 lv_layer_top() 上统一创建，不随 g_home 滚动 */

    struct { const lv_image_dsc_t *icon; const char *name; lv_color_t color; int id; const char *glyph; } apps[12] = {
        { &ico_wifi,     "无线", lv_color_hex(0x2E7DE0), APP_WIFI,     NULL },
        { &ico_bluetooth,"蓝牙", lv_color_hex(0x0082FC), APP_BLE,      NULL },
        { &ico_settings, "设置", lv_color_hex(0x6B7280), APP_SETTINGS, NULL },
        { &ico_clock,    "时钟", lv_color_hex(0x9C5FFF), APP_CLOCK,    NULL },
        { &ico_music,    "音乐", lv_color_hex(0xE0457B), APP_MUSIC,    NULL },
        { &ico_game,     "游戏", lv_color_hex(0x2BB673), APP_GAME,     NULL },
        { &ico_weather,  "天气", lv_color_hex(0xE08A2B), APP_WEATHER,  NULL },
        { &ico_novel,    "小说", lv_color_hex(0xD4A24C), APP_NOVEL,    NULL },
        { &ico_pcmon,    "监控", lv_color_hex(0x2EC4B6), APP_PCMON,    NULL },
        { &ico_files,    "文件", lv_color_hex(0xF2A33C), APP_FILES,    NULL },
        { &ico_clock,    "计时器", lv_color_hex(0x5B8DEF), APP_TIMER,   "时" },
        { NULL,          "AI聊天", lv_color_hex(0x7C5CFC), APP_AI_CHAT, "AI" },
    };
    /* 横屏 320×240：3 列 × 4 行。第 4 行靠竖直滚动翻到。 */
    const int start_x = 20, start_y = 38;
    const int gap_x = 100, gap_y = 108;   // 3 列 × 4 行
    for (int i = 0; i < (int)(sizeof(apps) / sizeof(apps[0])); i++) {
        lv_obj_t *btn;
        if (apps[i].glyph)
            btn = make_app_button_glyph(g_home, apps[i].glyph, apps[i].name, apps[i].color, apps[i].id);
        else
            btn = make_app_button(g_home, apps[i].icon, apps[i].name, apps[i].color, apps[i].id);
        int col = i % 3;
        int row = i / 3;
        lv_obj_set_pos(btn, start_x + col * gap_x, start_y + row * gap_y);
    }
}

/* 壁纸已重构为独立 obj(在 g_home_parent 里, 不随 g_home 滚动),
 * 滑动时只 invalidate 按钮覆盖的小区域, 壁纸大部分不重绘, 不需要压暗了。
 * 旧 ui_home_scroll_check 已删除。 */

/* 构建 Wi-Fi App 屏幕（手机风格 WiFi 界面） */
static void build_wifi_screen(lv_obj_t *scr)
{
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x101018), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    lv_obj_set_style_border_opa(scr, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);   // 外层不滚动，滚动交给内部列表 g_net_cont
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);

    /* 顶部栏：返回 + Wi-Fi + 开关 */
    lv_obj_t *header = lv_obj_create(scr);
    lv_obj_set_size(header, LCD_W, 44);
    lv_obj_align(header, LV_ALIGN_TOP_LEFT, 0, 22);
    lv_obj_set_style_bg_color(header, lv_color_hex(0x16161F), 0);
    lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(header, 0, 0);
    lv_obj_set_style_border_opa(header, LV_OPA_TRANSP, 0);
    /* 返回栏纯展示，关掉滚动（否则会被手指拖动上下滑，空耗 LVGL 滚动引擎） */
    lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(header, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(header, 10, 0);
    lv_obj_set_style_pad_column(header, 8, 0);
    lv_obj_t *bk = lv_button_create(header);
    lv_obj_set_size(bk, 80, 34);
    lv_obj_t *bkl = lv_label_create(bk);
    lv_label_set_text(bkl, "< 返回");
    lv_obj_set_style_text_font(bkl, &lv_font_cn_16, 0);
    lv_obj_center(bkl);
    lv_obj_add_event_cb(bk, go_home_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *htitle = lv_label_create(header);
    lv_label_set_text(htitle, "无线");
    lv_obj_set_style_text_font(htitle, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(htitle, lv_color_white(), 0);
    lv_obj_t *spacer = lv_obj_create(header);
    lv_obj_set_size(spacer, 0, 0);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_t *sw = lv_switch_create(header);
    if (g_wifi_on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, switch_cb, LV_EVENT_VALUE_CHANGED, NULL);
    g_wifi_page_switch = sw;

    /* 副标题（网络数量 / 状态） */
    g_subtitle = lv_label_create(scr);
    lv_label_set_text(g_subtitle, "扫描中...");
    lv_obj_set_style_text_font(g_subtitle, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_subtitle, lv_color_hex(0x9AA0B5), 0);
    lv_obj_align(g_subtitle, LV_ALIGN_TOP_LEFT, 14, 66);

    /* 网络列表容器（可滚动） */
    g_net_cont = lv_obj_create(scr);
    lv_obj_set_size(g_net_cont, LCD_W - 8, LCD_H - 92);
    lv_obj_align(g_net_cont, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_bg_opa(g_net_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(g_net_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(g_net_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(g_net_cont, 6, 0);
    lv_obj_set_style_pad_top(g_net_cont, 2, 0);
    lv_obj_set_scroll_dir(g_net_cont, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_net_cont, LV_SCROLLBAR_MODE_OFF);
    /* 注意：不要把 clip_corner 设 true，否则 LVGL 会为该滚动容器分配整块内容大小的
     * 离屏 layer（约 1.5MB），分配器反复申请直到看门狗触发。滚动容器默认就会裁剪。 */

    /* 一次性创建固定行池（24 行），扫描结果出来后只更新内容，不在循环里反复建对象。
     * 每行仅 5 个对象（row/信号/名称/锁/箭头），避免对象过多导致建屏过慢卡死看门狗。 */
    for (int i = 0; i < WIFI_LIST_ROWS; i++) {
        wifi_row_t *r = &g_rows[i];
        lv_obj_t *row = lv_obj_create(g_net_cont);
        lv_obj_set_size(row, lv_pct(100), 50);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x23232F), 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_border_opa(row, LV_OPA_TRANSP, 0);
        /* 关键：行本身不可滚动。
         * 之前只关了滚动条（只是不画），LV_OBJ_FLAG_SCROLLABLE 还在，
         * 拖动时 LVGL 会优先滚动最内层的可滚动对象，也就是这一行，
         * 于是每一行都能被单独上下拖动；关掉后拖动才会冒泡到外层列表统一滚动。 */
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(row, 12, 0);
        lv_obj_set_style_pad_column(row, 10, 0);

        /* 信号强度：单个圆角小块，高度表示档位（绿=强/灰=弱），刷新时改色 */
        lv_obj_t *sig = lv_obj_create(row);
        lv_obj_set_size(sig, 10, 18);
        lv_obj_set_style_bg_color(sig, lv_color_hex(0x35D04A), 0);
        lv_obj_set_style_bg_opa(sig, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(sig, 2, 0);
        lv_obj_set_style_border_opa(sig, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(sig, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(sig, LV_SCROLLBAR_MODE_OFF);
        lv_obj_clear_flag(sig, LV_OBJ_FLAG_CLICKABLE);
        r->sig = sig;

        /* SSID 名称 */
        r->name = lv_label_create(row);
        lv_label_set_text(r->name, "");
        lv_obj_set_style_text_font(r->name, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(r->name, lv_color_white(), 0);
        lv_obj_set_flex_grow(r->name, 1);
        lv_label_set_long_mode(r->name, LV_LABEL_LONG_DOT);
        lv_obj_clear_flag(r->name, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(r->name, LV_SCROLLBAR_MODE_OFF);

        /* 加密指示：单个圆角小块（加密网络才显示） */
        lv_obj_t *lock = lv_obj_create(row);
        lv_obj_set_size(lock, 14, 16);
        lv_obj_set_style_bg_opa(lock, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(lock, lv_color_hex(0xCFCFCF), 0);
        lv_obj_set_style_border_width(lock, 2, 0);
        lv_obj_set_style_radius(lock, 3, 0);
        lv_obj_clear_flag(lock, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(lock, LV_SCROLLBAR_MODE_OFF);
        lv_obj_clear_flag(lock, LV_OBJ_FLAG_CLICKABLE);
        r->lock = lock;

        /* 右箭头 */
        lv_obj_t *chev = lv_label_create(row);
        lv_label_set_text(chev, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_color(chev, lv_color_hex(0x9AA0B5), 0);
        lv_obj_clear_flag(chev, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(chev, LV_SCROLLBAR_MODE_OFF);

        /* 整行可点，user_data 为行号 */
        r->row = row;
        r->ap_idx = -1;
        lv_obj_add_event_cb(row, ap_item_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);   // 初始隐藏，扫描后显示
    }

    /* 详情页（全屏覆盖层，默认隐藏） */
    g_detail = lv_obj_create(scr);
    lv_obj_set_size(g_detail, LCD_W, LCD_H);
    lv_obj_align(g_detail, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(g_detail, lv_color_hex(0x101018), 0);
    lv_obj_set_style_bg_opa(g_detail, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_detail, 0, 0);
    lv_obj_set_style_border_opa(g_detail, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(g_detail, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(g_detail, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_detail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *dh = lv_obj_create(g_detail);
    lv_obj_set_size(dh, LCD_W, 44);
    lv_obj_align(dh, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(dh, lv_color_hex(0x16161F), 0);
    lv_obj_set_style_radius(dh, 0, 0);
    lv_obj_set_style_border_opa(dh, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(dh, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dh, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(dh, 10, 0);
    lv_obj_t *back_btn = lv_button_create(dh);
    lv_obj_set_size(back_btn, 80, 32);
    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_label_set_text(back_lbl, "< 返回");
    lv_obj_set_style_text_font(back_lbl, &lv_font_cn_16, 0);
    lv_obj_center(back_lbl);
    lv_obj_add_event_cb(back_btn, back_btn_cb, LV_EVENT_CLICKED, g_detail);
    lv_obj_t *dht = lv_label_create(dh);
    lv_label_set_text(dht, "无线");
    lv_obj_set_style_text_font(dht, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(dht, lv_color_white(), 0);
    g_detail_label = lv_label_create(g_detail);
    lv_label_set_long_mode(g_detail_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(g_detail_label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_detail_label, lv_color_white(), 0);
    lv_obj_set_width(g_detail_label, LCD_W - 24);
    lv_obj_align(g_detail_label, LV_ALIGN_TOP_LEFT, 12, 50);
    lv_label_set_text(g_detail_label, "");

    /* 连接状态文字 */
    g_detail_status = lv_label_create(g_detail);
    lv_label_set_long_mode(g_detail_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(g_detail_status, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_detail_status, lv_color_hex(0x9AA0B5), 0);
    lv_obj_set_width(g_detail_status, LCD_W - 32);
    lv_obj_align(g_detail_status, LV_ALIGN_TOP_LEFT, 16, 172);
    lv_label_set_text(g_detail_status, "");

    /* 连接 / 断开按钮（标签按需切换） */
    g_detail_btn = lv_button_create(g_detail);
    lv_obj_set_size(g_detail_btn, 140, 34);
    lv_obj_align(g_detail_btn, LV_ALIGN_TOP_LEFT, 16, 198);
    lv_obj_set_style_bg_color(g_detail_btn, lv_color_hex(0x2E7DE0), 0);
    lv_obj_t *bl = lv_label_create(g_detail_btn);
    lv_label_set_text(bl, "连接");
    lv_obj_set_style_text_font(bl, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(bl, lv_color_white(), 0);
    lv_obj_center(bl);
    lv_obj_add_event_cb(g_detail_btn, connect_btn_cb, LV_EVENT_CLICKED, NULL);
}

/* ---------------- BLE (蓝牙) 界面 ---------------- */

static lv_obj_t *g_ble_list_cont = NULL;

/* 点击某个 BLE 设备：打开详情页 */
static void ble_item_cb(lv_event_t *e)
{
    int row_i = (int)(intptr_t)lv_event_get_user_data(e);
    if (row_i < 0 || row_i >= BLE_LIST_ROWS) return;
    int idx = g_ble_rows[row_i].dev_idx;
    if (idx < 0 || idx >= g_ble_dev_count) return;

    g_ble_detail_idx = idx;
    ble_device_t *d = &g_ble_dev_list[idx];

    char mac[18];
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
             d->addr[0], d->addr[1], d->addr[2],
             d->addr[3], d->addr[4], d->addr[5]);

    const char *nm = d->name[0] ? d->name : "<unknown>";
    char info[128];
    snprintf(info, sizeof(info), "%s\nMAC: %s\nRSSI: %d dBm", nm, mac, d->rssi);
    if (g_ble_detail_label) lv_label_set_text(g_ble_detail_label, info);

    if (g_ble_detail) lv_obj_clear_flag(g_ble_detail, LV_OBJ_FLAG_HIDDEN);
}

/* BLE 详情页返回按钮 */
static void ble_back_btn_cb(lv_event_t *e)
{
    lv_obj_t *detail = (lv_obj_t *)lv_event_get_user_data(e);
    if (detail) lv_obj_add_flag(detail, LV_OBJ_FLAG_HIDDEN);
    g_ble_detail_idx = -1;
}

/* BLE 详情页连接/断开按钮 */
static void ble_connect_btn_cb(lv_event_t *e)
{
    (void)e;
    if (g_ble_detail_idx < 0 || g_ble_detail_idx >= g_ble_dev_count) return;

    ble_device_t *d = &g_ble_dev_list[g_ble_detail_idx];
    bool is_current = (g_ble_conn_name[0] != '\0') &&
                      (strncmp(g_ble_conn_name, d->name[0] ? d->name : "", 31) == 0);

    if (is_current && (g_ble_state == BLE_STATE_CONNECTED || g_ble_state == BLE_STATE_CONNECTING)) {
        ble_app_disconnect();
        return;
    }

    if (d->is_connectable) {
        ble_app_connect(d->addr, d->addr_type);
    }
}

/* 构建蓝牙 App 屏幕 */
static void build_ble_screen(lv_obj_t *scr)
{
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x101018), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    lv_obj_set_style_border_opa(scr, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);

    /* 顶部栏：返回 + 蓝牙 + 开关 */
    lv_obj_t *header = lv_obj_create(scr);
    lv_obj_set_size(header, LCD_W, 44);
    lv_obj_align(header, LV_ALIGN_TOP_LEFT, 0, 22);
    lv_obj_set_style_bg_color(header, lv_color_hex(0x16161F), 0);
    lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(header, 0, 0);
    lv_obj_set_style_border_opa(header, LV_OPA_TRANSP, 0);
    /* 返回栏纯展示，关掉滚动（否则会被手指拖动上下滑，空耗 LVGL 滚动引擎） */
    lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(header, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(header, 10, 0);
    lv_obj_set_style_pad_column(header, 8, 0);
    lv_obj_t *bk = lv_button_create(header);
    lv_obj_set_size(bk, 80, 34);
    lv_obj_t *bkl = lv_label_create(bk);
    lv_label_set_text(bkl, "< 返回");
    lv_obj_set_style_text_font(bkl, &lv_font_cn_16, 0);
    lv_obj_center(bkl);
    lv_obj_add_event_cb(bk, go_home_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *htitle = lv_label_create(header);
    lv_label_set_text(htitle, "蓝牙");
    lv_obj_set_style_text_font(htitle, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(htitle, lv_color_white(), 0);
    lv_obj_t *spacer = lv_obj_create(header);
    lv_obj_set_size(spacer, 0, 0);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_t *sw = lv_switch_create(header);
    if (g_ble_on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, ble_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);
    g_ble_page_switch = sw;

    /* 副标题 */
    g_ble_subtitle = lv_label_create(scr);
    lv_label_set_text(g_ble_subtitle, "蓝牙已关闭，请打开上方开关");
    lv_obj_set_style_text_font(g_ble_subtitle, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_ble_subtitle, lv_color_hex(0x9AA0B5), 0);
    lv_obj_align(g_ble_subtitle, LV_ALIGN_TOP_LEFT, 14, 70);

    /* 设备列表容器 */
    g_ble_list_cont = lv_obj_create(scr);
    lv_obj_set_size(g_ble_list_cont, LCD_W - 8, LCD_H - 92);
    lv_obj_align(g_ble_list_cont, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_bg_opa(g_ble_list_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(g_ble_list_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(g_ble_list_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(g_ble_list_cont, 6, 0);
    lv_obj_set_style_pad_top(g_ble_list_cont, 2, 0);
    lv_obj_set_scroll_dir(g_ble_list_cont, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_ble_list_cont, LV_SCROLLBAR_MODE_OFF);

    /* 固定行池 */
    for (int i = 0; i < BLE_LIST_ROWS; i++) {
        ble_row_t *r = &g_ble_rows[i];
        lv_obj_t *row = lv_obj_create(g_ble_list_cont);
        lv_obj_set_size(row, lv_pct(100), 50);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x23232F), 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_border_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(row, 12, 0);
        lv_obj_set_style_pad_column(row, 10, 0);

        /* 信号强度 */
        lv_obj_t *sig = lv_obj_create(row);
        lv_obj_set_size(sig, 10, 18);
        lv_obj_set_style_bg_color(sig, lv_color_hex(0x35D04A), 0);
        lv_obj_set_style_bg_opa(sig, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(sig, 2, 0);
        lv_obj_set_style_border_opa(sig, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(sig, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(sig, LV_SCROLLBAR_MODE_OFF);
        lv_obj_clear_flag(sig, LV_OBJ_FLAG_CLICKABLE);
        r->sig = sig;

        /* 设备名称 */
        r->name = lv_label_create(row);
        lv_label_set_text(r->name, "");
        lv_obj_set_style_text_font(r->name, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(r->name, lv_color_white(), 0);
        lv_obj_set_flex_grow(r->name, 1);
        lv_label_set_long_mode(r->name, LV_LABEL_LONG_DOT);
        lv_obj_clear_flag(r->name, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(r->name, LV_SCROLLBAR_MODE_OFF);

        /* 右箭头 */
        lv_obj_t *chev = lv_label_create(row);
        lv_label_set_text(chev, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_color(chev, lv_color_hex(0x9AA0B5), 0);
        lv_obj_clear_flag(chev, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(chev, LV_SCROLLBAR_MODE_OFF);

        r->row = row;
        r->dev_idx = -1;
        lv_obj_add_event_cb(row, ble_item_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
    }

    /* 详情页（全屏覆盖层，默认隐藏） */
    g_ble_detail = lv_obj_create(scr);
    lv_obj_set_size(g_ble_detail, LCD_W, LCD_H);
    lv_obj_align(g_ble_detail, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(g_ble_detail, lv_color_hex(0x101018), 0);
    lv_obj_set_style_bg_opa(g_ble_detail, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_ble_detail, 0, 0);
    lv_obj_set_style_border_opa(g_ble_detail, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(g_ble_detail, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(g_ble_detail, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_ble_detail, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *dh = lv_obj_create(g_ble_detail);
    lv_obj_set_size(dh, LCD_W, 44);
    lv_obj_align(dh, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(dh, lv_color_hex(0x16161F), 0);
    lv_obj_set_style_radius(dh, 0, 0);
    lv_obj_set_style_border_opa(dh, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(dh, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dh, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(dh, 10, 0);
    lv_obj_t *back_btn = lv_button_create(dh);
    lv_obj_set_size(back_btn, 80, 32);
    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_label_set_text(back_lbl, "< 返回");
    lv_obj_set_style_text_font(back_lbl, &lv_font_cn_16, 0);
    lv_obj_center(back_lbl);
    lv_obj_add_event_cb(back_btn, ble_back_btn_cb, LV_EVENT_CLICKED, g_ble_detail);
    lv_obj_t *dht = lv_label_create(dh);
    lv_label_set_text(dht, "蓝牙");
    lv_obj_set_style_text_font(dht, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(dht, lv_color_white(), 0);

    g_ble_detail_label = lv_label_create(g_ble_detail);
    lv_label_set_long_mode(g_ble_detail_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(g_ble_detail_label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_ble_detail_label, lv_color_white(), 0);
    lv_obj_set_width(g_ble_detail_label, LCD_W - 24);
    lv_obj_align(g_ble_detail_label, LV_ALIGN_TOP_LEFT, 12, 50);
    lv_label_set_text(g_ble_detail_label, "");

    g_ble_detail_status = lv_label_create(g_ble_detail);
    lv_label_set_long_mode(g_ble_detail_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(g_ble_detail_status, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_ble_detail_status, lv_color_hex(0x9AA0B5), 0);
    lv_obj_set_width(g_ble_detail_status, LCD_W - 32);
    lv_obj_align(g_ble_detail_status, LV_ALIGN_TOP_LEFT, 16, 172);
    lv_label_set_text(g_ble_detail_status, "");

    g_ble_detail_btn = lv_button_create(g_ble_detail);
    lv_obj_set_size(g_ble_detail_btn, 140, 34);
    lv_obj_align(g_ble_detail_btn, LV_ALIGN_TOP_LEFT, 16, 198);
    lv_obj_set_style_bg_color(g_ble_detail_btn, lv_color_hex(0x0082FC), 0);
    lv_obj_t *bl = lv_label_create(g_ble_detail_btn);
    lv_label_set_text(bl, "连接");
    lv_obj_set_style_text_font(bl, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(bl, lv_color_white(), 0);
    lv_obj_center(bl);
    lv_obj_add_event_cb(g_ble_detail_btn, ble_connect_btn_cb, LV_EVENT_CLICKED, NULL);
}

/* ---------------- 密码输入面板（首次使用时才创建） ---------------- */
static void pwd_ok_cb(lv_event_t *e)
{
    (void)e;
    const char *pw = lv_textarea_get_text(g_pwd_ta);
    lv_obj_add_flag(g_pwd_panel, LV_OBJ_FLAG_HIDDEN);
    lv_keyboard_set_textarea(g_pwd_kb, NULL);
    wifi_app_connect(g_pending_ssid, pw);
}

static void pwd_cancel_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_add_flag(g_pwd_panel, LV_OBJ_FLAG_HIDDEN);
    lv_keyboard_set_textarea(g_pwd_kb, NULL);
}

/* 创建密码面板：SSID 提示 + 密码框 + OK/Cancel + 屏幕键盘。
 * 最后创建，所以会盖在详情页之上。 */
static void build_pwd_panel(lv_obj_t *parent)
{
    g_pwd_panel = lv_obj_create(parent);
    lv_obj_set_size(g_pwd_panel, LCD_W, LCD_H);
    lv_obj_align(g_pwd_panel, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(g_pwd_panel, lv_color_hex(0x101018), 0);
    lv_obj_set_style_bg_opa(g_pwd_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_pwd_panel, 0, 0);
    lv_obj_set_style_border_opa(g_pwd_panel, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(g_pwd_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g_pwd_panel, LV_SCROLLBAR_MODE_OFF);

    g_pwd_ssid = lv_label_create(g_pwd_panel);
    lv_label_set_text(g_pwd_ssid, "");
    lv_obj_set_style_text_font(g_pwd_ssid, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_pwd_ssid, lv_color_hex(0x9AA0B5), 0);
    lv_obj_set_width(g_pwd_ssid, LCD_W - 32);
    lv_label_set_long_mode(g_pwd_ssid, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(g_pwd_ssid, 16, 6);

    g_pwd_ta = lv_textarea_create(g_pwd_panel);
    lv_obj_set_size(g_pwd_ta, 288, 26);
    lv_obj_set_pos(g_pwd_ta, 16, 26);   /* 26~52，下方留给按钮/候选栏 */
    lv_textarea_set_one_line(g_pwd_ta, true);
    lv_textarea_set_password_mode(g_pwd_ta, true);
    /* placeholder 用 ASCII：输入框主体字体是 montserrat_20（不含汉字），
     * 之前写「密码」两个汉字会显示成方框。 */
    lv_textarea_set_placeholder_text(g_pwd_ta, "Password");
    lv_obj_set_style_text_font(g_pwd_ta, &lv_font_montserrat_20, 0);

    lv_obj_t *ok = lv_button_create(g_pwd_panel);
    lv_obj_set_size(ok, 92, 28);
    lv_obj_set_pos(ok, 16, 58);   /* 58~86，候选栏从 94 起 */
    lv_obj_set_style_bg_color(ok, lv_color_hex(0x2E7DE0), 0);
    lv_obj_t *okl = lv_label_create(ok);
    lv_label_set_text(okl, "加入");
    lv_obj_set_style_text_font(okl, &lv_font_cn_16, 0);
    lv_obj_center(okl);
    lv_obj_add_event_cb(ok, pwd_ok_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *ca = lv_button_create(g_pwd_panel);
    lv_obj_set_size(ca, 92, 28);
    lv_obj_set_pos(ca, 120, 58);
    lv_obj_t *cal = lv_label_create(ca);
    lv_label_set_text(cal, "取消");
    lv_obj_set_style_text_font(cal, &lv_font_cn_16, 0);
    lv_obj_center(cal);
    lv_obj_add_event_cb(ca, pwd_cancel_cb, LV_EVENT_CLICKED, NULL);

    g_pwd_kb = lv_keyboard_create(g_pwd_panel);
    lv_obj_set_size(g_pwd_kb, LCD_W, 120);   /* 120~240，候选栏 94~120 */
    lv_obj_align(g_pwd_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(g_pwd_kb, g_pwd_ta);

    /* 拼音输入法：绑定后键盘支持中英文；候选栏自动浮在键盘上方。
     * 注意 IME 必须在 set_textarea 之后创建，且它的候选面板会挂到
     * 键盘的父容器（g_pwd_panel）上，随面板一起隐藏/显示。 */
    g_pwd_ime = lv_ime_pinyin_create(g_pwd_panel);
    lv_ime_pinyin_set_dict(g_pwd_ime, (lv_pinyin_dict_t *)lv_pinyin_dict_cn);
    lv_ime_pinyin_set_keyboard(g_pwd_ime, g_pwd_kb);
    /* 候选字按钮默认走主题字体（montserrat，不含汉字），必须显式换成中文字库，
     * 否则拼音候选全是方框。 */
    lv_obj_t *cand = lv_ime_pinyin_get_cand_panel(g_pwd_ime);
    if (cand) {
        /* 字体/颜色设在 LV_PART_ITEMS：候选字是按钮文字，设 part 0 不生效 */
        lv_obj_set_style_text_font(cand, &lv_font_cn_16, LV_PART_ITEMS);
        lv_obj_set_style_text_color(cand, lv_color_white(), LV_PART_ITEMS);
        /* 绝对定位 y=94~120，键盘从 y=120 起；按钮止于 86，留 8px 缝 */
        lv_obj_set_align(cand, LV_ALIGN_TOP_LEFT);
        lv_obj_set_pos(cand, 8, 94);
        lv_obj_set_size(cand, LCD_W - 16, 26);
        lv_obj_set_style_pad_all(cand, 1, 0);
        lv_obj_set_style_pad_gap(cand, 1, 0);
        lv_obj_set_style_bg_color(cand, lv_color_hex(0x24242F), 0);
        lv_obj_set_style_bg_opa(cand, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(cand, 1, 0);
        lv_obj_set_style_border_color(cand, lv_color_hex(0x4A4A5A), 0);
        lv_obj_set_style_radius(cand, 4, 0);
    }
    /* 默认 K26（26 键全键盘）即可；K9 九宫格需额外开 USE_K9_MODE，暂不用 */

    /* 键盘自带的“OK”键触发 textarea 的 LV_EVENT_READY、“关闭”键触发
     * LV_EVENT_CANCEL，并不会走 Join/Cancel 按钮的 LV_EVENT_CLICKED，
     * 这里补上，让点键盘的确定键也能提交密码/取消。 */
    lv_obj_add_event_cb(g_pwd_ta, pwd_ok_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(g_pwd_ta, pwd_cancel_cb, LV_EVENT_CANCEL, NULL);

    lv_obj_add_flag(g_pwd_panel, LV_OBJ_FLAG_HIDDEN);
}

/* ---------------- Clock 屏（连上网自动校时后显示本地时间） ---------------- */

/* 刷新时钟屏上的闹钟概要行：显示 3 个闹钟的开关状态 */
static void ui_alarm_update_label(void)
{
    if (!g_alarm_label) return;
    char buf[48];
    char *p = buf;
    int n = sizeof(buf);
    int used = 0;
    used += snprintf(p + used, n - used, "闹钟:");
    for (int i = 0; i < ALARM_MAX; i++) {
        const alarm_conf_t *a = alarm_get(i);
        used += snprintf(p + used, n - used, " %02d:%02d%s%s",
                         a->hour, a->minute,
                         a->enabled ? "*" : "",
                         i == ALARM_MAX - 1 ? "" : " /");
    }
    lv_label_set_text(g_alarm_label, buf);
}

/* 3 个闹钟行的 row 指针：build 时登记，回调按 idx 直接取。
 * 不用 lv_obj_get_child(screen, N) 按索引定位——make_app_screen 只建 1 个
 * 子对象(标题栏)，状态栏在独立 lv_layer_top 层，按索引会整体错位。 */
static lv_obj_t *s_alarm_rows[ALARM_MAX];

/* 闹钟屏按钮编号（user_data 编码：idx*10 + op） */
enum {
    ALARM_OP_HOUR_DEC = 0,
    ALARM_OP_HOUR_INC,
    ALARM_OP_MIN_DEC,
    ALARM_OP_MIN_INC,
    ALARM_OP_TOGGLE,
};

static void alarm_btn_cb(lv_event_t *e)
{
    int code = (int)(intptr_t)lv_event_get_user_data(e);
    int idx = code / 10;
    int op  = code % 10;
    if (idx < 0 || idx >= ALARM_MAX) return;
    const alarm_conf_t *a = alarm_get(idx);
    int  hh = a->hour, mm = a->minute;
    bool en = a->enabled;

    switch (op) {
        case ALARM_OP_HOUR_DEC: hh = (hh + 23) % 24; break;
        case ALARM_OP_HOUR_INC: hh = (hh + 1) % 24; break;
        case ALARM_OP_MIN_DEC:  mm = (mm + 59) % 60; break;
        case ALARM_OP_MIN_INC:  mm = (mm + 1) % 60; break;
        case ALARM_OP_TOGGLE:   en = !en; break;
        default: break;
    }
    alarm_set(idx, hh, mm, en);     /* 内部写 NVS，重启后保留 */
    ui_alarm_update_label();

    /* 同步刷新闹钟屏里对应行的显示 */
    if (g_alarm_screen) {
        lv_obj_t *row = (idx >= 0 && idx < ALARM_MAX) ? s_alarm_rows[idx] : NULL;
        if (row) {
            lv_obj_t *tm = lv_obj_get_child(row, 1);     /* 时间 label */
            lv_obj_t *sw = lv_obj_get_child(row, 6);     /* 开关按钮 */
            if (tm) {
                char tbuf[8];
                snprintf(tbuf, sizeof(tbuf), "%02d:%02d", hh, mm);
                lv_label_set_text(tm, tbuf);
            }
            if (sw) {
                lv_obj_t *sl = lv_obj_get_child(sw, 0);
                if (sl) lv_label_set_text(sl, en ? "开" : "关");
                lv_obj_set_style_bg_color(sw,
                    en ? lv_color_hex(0x2BB673) : lv_color_hex(0x2A2A38), 0);
            }
        }
    }
}

/* 点击时钟屏闹钟概要行：跳转到闹钟设置屏 */
static void alarm_label_click_cb(lv_event_t *e)
{
    (void)e;
    g_pending_app = APP_ALARM;
}

static void build_clock_screen(lv_obj_t *parent)
{
    g_clock_time = lv_label_create(parent);
    lv_obj_set_style_text_font(g_clock_time, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(g_clock_time, lv_color_white(), 0);
    lv_obj_align(g_clock_time, LV_ALIGN_CENTER, 0, -28);
    lv_label_set_text(g_clock_time, "--:--:--");

    g_clock_date = lv_label_create(parent);
    lv_obj_set_style_text_font(g_clock_date, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_clock_date, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(g_clock_date, LV_ALIGN_CENTER, 0, 24);
    lv_label_set_text(g_clock_date, "正在同步时间...");

    /* ---- 闹钟概要行：点击进入闹钟设置屏 ----
     * g_alarm_label 是按钮里的子 label（用于 set_text 显示文字）；
     * 按钮自己接收点击跳转。 */
    lv_obj_t *abtn = lv_button_create(parent);
    lv_obj_set_size(abtn, LCD_W - 32, 28);
    lv_obj_set_pos(abtn, 16, 168);
    lv_obj_set_style_bg_color(abtn, lv_color_hex(0x1A1A24), 0);
    lv_obj_set_style_radius(abtn, 8, 0);
    lv_obj_set_style_pad_left(abtn, 8, 0);
    lv_obj_set_style_border_opa(abtn, LV_OPA_TRANSP, 0);
    lv_obj_t *alab = lv_label_create(abtn);
    lv_obj_set_style_text_font(alab, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(alab, lv_color_hex(0xE0E0E0), 0);
    lv_obj_align(alab, LV_ALIGN_LEFT_MID, 0, 0);
    g_alarm_label = alab;
    lv_obj_add_event_cb(abtn, alarm_label_click_cb, LV_EVENT_CLICKED, NULL);
    ui_alarm_update_label();
}

/* 闹钟设置屏：3 行，每行 闹钟N + 时间 + 时-/时+/分-/分+ + 开关 */
static void build_alarm_screen(lv_obj_t *scr)
{
    /* 行容器：3 行闹钟设置 */
    static const int row_h = 50;
    int y0 = 70;     /* 状态栏 22 + 标题栏 40 + 间距 8 = 70 */
    for (int i = 0; i < ALARM_MAX; i++) {
        const alarm_conf_t *a = alarm_get(i);
        lv_obj_t *row = lv_obj_create(scr);
        s_alarm_rows[i] = row;   /* 登记，供 alarm_btn_cb 按 idx 直接定位 */
        lv_obj_set_size(row, LCD_W - 16, row_h);
        lv_obj_align(row, LV_ALIGN_TOP_MID, 0, y0 + i * (row_h + 6));
        lv_obj_set_style_bg_color(row, lv_color_hex(0x16161F), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 8, 0);
        lv_obj_set_style_border_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_all(row, 4, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 4, 0);

        /* 闹钟号 */
        lv_obj_t *nlbl = lv_label_create(row);
        char nbuf[8];
        snprintf(nbuf, sizeof(nbuf), "闹%d", i + 1);
        lv_label_set_text(nlbl, nbuf);
        lv_obj_set_style_text_font(nlbl, &lv_font_cn_16, 0);
        lv_obj_set_style_text_color(nlbl, lv_color_hex(0xE0E0E0), 0);
        lv_obj_set_width(nlbl, 36);

        /* 时间显示 */
        lv_obj_t *tlbl = lv_label_create(row);
        char tbuf[8];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", a->hour, a->minute);
        lv_label_set_text(tlbl, tbuf);
        lv_obj_set_style_text_font(tlbl, &lv_font_montserrat_24, 0);
        lv_obj_set_style_text_color(tlbl, lv_color_white(), 0);
        lv_obj_set_width(tlbl, 70);

        /* 4 个调节按钮 */
        static const char *op_txt[4] = {"时-", "时+", "分-", "分+"};
        for (int k = 0; k < 4; k++) {
            lv_obj_t *b = lv_button_create(row);
            lv_obj_set_size(b, 34, 30);
            lv_obj_set_style_bg_color(b, lv_color_hex(0x2A2A38), 0);
            lv_obj_set_style_radius(b, 6, 0);
            lv_obj_t *bl = lv_label_create(b);
            lv_label_set_text(bl, op_txt[k]);
            lv_obj_set_style_text_font(bl, &lv_font_cn_16, 0);
            lv_obj_set_style_text_color(bl, lv_color_white(), 0);
            lv_obj_center(bl);
            int code = i * 10 + k;
            lv_obj_add_event_cb(b, alarm_btn_cb, LV_EVENT_CLICKED,
                                (void *)(intptr_t)code);
        }

        /* 开关按钮 */
        lv_obj_t *sw = lv_button_create(row);
        lv_obj_set_size(sw, 38, 30);
        lv_obj_set_style_bg_color(sw,
            a->enabled ? lv_color_hex(0x2BB673) : lv_color_hex(0x2A2A38), 0);
        lv_obj_set_style_radius(sw, 6, 0);
        lv_obj_t *sl = lv_label_create(sw);
        lv_label_set_text(sl, a->enabled ? "开" : "关");
        lv_obj_set_style_text_font(sl, &lv_font_cn_16, 0);
        lv_obj_set_style_text_color(sl, lv_color_white(), 0);
        lv_obj_center(sl);
        int code = i * 10 + ALARM_OP_TOGGLE;
        lv_obj_add_event_cb(sw, alarm_btn_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)code);
    }
}

/* ---------------- Weather 屏（英文显示，连上网自动拉取） ---------------- */

/* 天气刷新间隔：数据超过这个时长即视为过期，过期才重新请求 */
#define WX_REFRESH_MS (10 * 60 * 1000)
/* 失败 / 从未成功过时的重试退避：目标服务器不可达时单次连接要等满 15s 超时，
 * 若无节流会变成「超时→立刻重试」死循环，占满网络任务并刷屏。 */
#define WX_RETRY_MS  (60 * 1000)

/* 只在「需要」时才请求天气，避免不必要的联网：
 *   - 不在天气界面时，周期刷新整个跳过（见 ui_weather_periodic）；
 *   - force=true 用于进入界面时强制拉一次，无视新鲜度（界面无手动刷新按钮）。
 * 返回是否真的发出了请求（weather_request 只是唤醒后台任务，不阻塞）。 */
static bool ui_weather_refresh_if_needed(bool force)
{
    if (g_wifi_state != WIFI_STA_CONNECTED) return false;

    /* 上一次请求还在进行中，不再重复发，避免请求排队堆积 */
    if (g_weather.fetching) return false;

    uint32_t now = lv_tick_get();
    /* 有过成功数据时按 10 分钟刷新；从未成功/上次失败时按 60 秒退避重试。
     * 旧写法是 (!stale && g_weather.valid)，valid=false 时守卫失效，
     * 导致每个 UI tick 都重发请求（15s 超时 + 立即重试的刷屏死循环）。 */
    uint32_t interval = g_weather.valid ? WX_REFRESH_MS : WX_RETRY_MS;
    if (!force && (now - s_last_wx_req_ms) < interval) return false;

    weather_request(NULL);
    s_last_wx_req_ms = now;
    return true;
}

/* ===================== 音乐播放 =====================
 * SD 卡 WAV(PCM) / MP3(minimp3) → audio_player → I2S → MAX98357A 真正出声。
 * UI 只发命令、按 g_audio.version 轮询刷新，不碰 I2S，也不需要 LVGL 锁。
 * 进度由实际解码/送出的数据推进，与真实播放速度天然一致；播完自动下一首。
 * 支持的扩展名由 audio_player_supported() 统一决定（当前 .wav / .mp3），
 * FLAC/OGG/AAC 等不支持的格式在扫描时会被过滤掉。
 * ============================================================== */
#define MUSIC_MAX_FILES   64
#define MUSIC_DIR         "/sdcard"

/* 路径表 64×384=24KB：从 PSRAM 分配，不占紧张的内部 DRAM。
 * 懒分配（首次进入音乐 App 扫描时创建一次，之后复用）。 */
static char     (*g_music_files)[384] = NULL;
static int        g_music_count = 0;
static int        g_music_cur   = -1;
static uint32_t   s_music_shown_ver = 0;   /* 上次刷新过的 g_audio.version */
static uint32_t   s_mic_shown_ver  = 0;   /* 上次刷新过的 g_mic.version */
static uint32_t   s_mic_msg_until  = 0;   /* 录音提示显示到何时，过后恢复曲名 */
static char       s_mic_msg[40]    = "";  /* 提示文本（UI 侧自有，避免被 audio 刷新冲掉） */
static lv_timer_t *s_music_timer = NULL;
static char       s_music_pending_path[384];  /* 文件管理器请求播放的路径 */
static bool       s_music_pending = false;

static lv_obj_t  *g_music_title  = NULL;
static lv_obj_t  *g_music_slider = NULL;
static lv_obj_t  *g_music_time   = NULL;
static lv_obj_t  *g_music_time_r = NULL;   /* 进度条右侧：总时长 */
static lv_obj_t  *g_music_play_btn = NULL;
static lv_obj_t  *g_music_play_lbl = NULL;
static lv_obj_t  *g_music_vol_slider = NULL;
static lv_obj_t  *g_mic_btn = NULL;
static lv_obj_t  *g_mic_btn_lbl = NULL;

static const char *music_base(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

/* 扫描 SD 卡根目录，只收当前解码器能播的文件（PCM WAV）。
 * 时长不再估算 —— 由 audio_player 从 WAV 头精确计算。 */
static void music_scan(void)
{
    g_music_count = 0;
    g_music_cur   = -1;
    /* 首次使用时从 PSRAM 分配路径表（24KB），省内部 DRAM */
    if (!g_music_files) {
        g_music_files = heap_caps_malloc(sizeof(char[MUSIC_MAX_FILES][384]),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!g_music_files) {
            ESP_LOGE("MUSIC", "PSRAM alloc failed for file list");
            return;
        }
    }
    DIR *d = opendir(MUSIC_DIR);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && g_music_count < MUSIC_MAX_FILES) {
        if (!audio_player_supported(ent->d_name)) continue;
        snprintf(g_music_files[g_music_count], sizeof(g_music_files[0]),
                 "%s/%s", MUSIC_DIR, ent->d_name);
        g_music_count++;
    }
    closedir(d);
}

/* 录音结束后重扫列表，让新录的 WAV 出现在播放列表里。
 * music_scan() 会把 g_music_cur 清成 -1，所以先记住当前曲名再按名字找回，
 * 避免用户正在听第 3 首、录完音后列表选中项莫名跳回「未播放」。 */
static void music_rescan_keep_cur(void)
{
    char cur[64] = "";
    if (g_music_cur >= 0) {
        const char *base = music_base(g_music_files[g_music_cur]);
        snprintf(cur, sizeof(cur), "%s", base);
    }
    music_scan();
    if (cur[0]) {
        for (int i = 0; i < g_music_count; i++) {
            if (strcmp(music_base(g_music_files[i]), cur) == 0) {
                g_music_cur = i;
                break;
            }
        }
    }
}

/* 把后台任务的提示文本拷到普通缓冲（g_audio.hint 是 volatile char[]，
 * 直接传给 LVGL 会有 volatile 限定符问题，且可能读到写一半的内容） */
static void music_copy_hint(char *dst, size_t cap)
{
    size_t i = 0;
    for (; i + 1 < cap && g_audio.hint[i]; i++) dst[i] = g_audio.hint[i];
    dst[i] = '\0';
}

static void music_update_time(void)
{
    uint32_t pos_s = g_audio.pos_ms / 1000;
    uint32_t dur_s = g_audio.dur_ms / 1000;
    char b1[16], b2[16];
    snprintf(b1, sizeof(b1), "%u:%02u", (unsigned)(pos_s / 60), (unsigned)(pos_s % 60));
    snprintf(b2, sizeof(b2), "%u:%02u", (unsigned)(dur_s / 60), (unsigned)(dur_s % 60));
    lv_label_set_text(g_music_time, b1);     /* 左侧：当前 */
    lv_label_set_text(g_music_time_r, b2);   /* 右侧：总时长 */
}

static void music_update_title(void)
{
    char hint[40];
    music_copy_hint(hint, sizeof(hint));
    if (hint[0]) {
        lv_label_set_text(g_music_title, hint);           /* 错误/格式提示优先 */
    } else if (g_music_cur >= 0) {
        lv_label_set_text(g_music_title, music_base(g_music_files[g_music_cur]));
    } else {
        lv_label_set_text(g_music_title, g_music_count > 0 ? "未播放" : "请放入 WAV/MP3");
    }
}

static void music_play(int idx)
{
    if (idx < 0 || idx >= g_music_count) return;
    g_music_cur = idx;
    audio_player_play(g_music_files[idx]);
    /* 此刻播放命令还在队列里，g_audio.hint 可能残留上一首的错误提示，
     * 所以直接写曲名；若本次打开失败，稍后由 music_timer_cb 刷新成错误提示。 */
    lv_label_set_text(g_music_title, music_base(g_music_files[g_music_cur]));
    music_update_time();
    lv_slider_set_value(g_music_slider, 0, LV_ANIM_OFF);
    if (g_music_play_lbl) lv_label_set_text(g_music_play_lbl, "暂停");
}

static void music_next(void)
{
    if (g_music_count == 0) return;
    int n = g_music_cur + 1;
    if (n >= g_music_count) {            /* 到末尾：停 */
        audio_player_stop();
        if (g_music_play_lbl) lv_label_set_text(g_music_play_lbl, "播放");
        return;
    }
    music_play(n);
}

static void music_slider_cb(lv_event_t *e)
{
    (void)e;
    /* 只在用户拖动时 seek（程序回写进度条时按钮不是 PRESSED 态） */
    if (lv_obj_has_state(g_music_slider, LV_STATE_PRESSED) && g_audio.dur_ms > 0) {
        audio_player_seek(lv_slider_get_value(g_music_slider));   /* 0..1000 */
    }
}

static void music_vol_cb(lv_event_t *e)
{
    (void)e;
    audio_player_set_volume((uint8_t)lv_slider_get_value(g_music_vol_slider));
}

static void music_prev_cb(lv_event_t *e)
{
    (void)e;
    if (g_music_count == 0) return;
    int p = g_music_cur - 1;
    if (p < 0) p = 0;
    music_play(p);
}

static void music_next_cb(lv_event_t *e)
{
    (void)e;
    music_next();
}

/* 录音按钮：一次点击开始、再点停止。真正的 I2S 操作在 mic_rec 后台任务里，
 * 这里只发命令，UI 靠 g_mic.version 轮询刷新。 */
static void music_rec_cb(lv_event_t *e)
{
    (void)e;
    if (!mic_rec_available()) {
        lv_label_set_text(g_music_title, "本板未引出麦克风");
        return;
    }
    bool was_rec = g_mic.recording;
    mic_rec_toggle();
    /* 开始录音时立刻给个反馈，不等后台任务首次 publish（最多 200ms）。
     * 写进 s_mic_msg + 计时窗口，music_timer_cb 会在窗口内保持显示它，
     * 不会被同一轮的 g_audio 刷新冲掉。 */
    if (!was_rec) {
        snprintf(s_mic_msg, sizeof(s_mic_msg), "正在启动录音...");
        s_mic_msg_until = lv_tick_get() + 3000;
        lv_label_set_text(g_music_title, s_mic_msg);
        if (g_mic_btn_lbl) lv_label_set_text(g_mic_btn_lbl, "停止");
    }
}

/* volatile char[] → 普通缓冲，避免把 volatile 指针传给 LVGL */
static void mic_copy_hint(char *dst, size_t cap)
{
    size_t i = 0;
    for (; i + 1 < cap && g_mic.hint[i]; i++) dst[i] = g_mic.hint[i];
    dst[i] = '\0';
}

static void music_toggle_cb(lv_event_t *e)
{
    (void)e;
    if (g_music_cur < 0) {               /* 还没选曲就按播放：播第一首 */
        if (g_music_count > 0) music_play(0);
        return;
    }
    /* 已播完或未加载时按「播放」应重头播放，否则 resume 会立刻又撞到 EOF */
    if (!g_audio.loaded || g_audio.pos_ms >= g_audio.dur_ms) {
        music_play(g_music_cur);
        return;
    }
    bool will_play = !g_audio.playing;
    if (will_play) audio_player_resume();
    else           audio_player_pause();
    if (g_music_play_lbl)
        lv_label_set_text(g_music_play_lbl, will_play ? "暂停" : "播放");
}

/* 真实播放进度：后台任务写 g_audio 并 version++，这里按 version 变化刷新 UI。
 * 只在 LVGL 任务里操作控件，不需要 LVGL 锁（与 pc_mon.c 同构）。 */
static void music_timer_cb(lv_timer_t *t)
{
    (void)t;
    bool mic_changed = (g_mic.version != s_mic_shown_ver);
    bool aud_changed = (g_audio.version != s_music_shown_ver);
    bool msg_expired = (s_mic_msg_until != 0 &&
                        (int32_t)(lv_tick_get() - s_mic_msg_until) >= 0);
    if (!mic_changed && !aud_changed && !msg_expired) return;

    /* ---- 录音状态 ---- */
    if (mic_changed) {
        s_mic_shown_ver = g_mic.version;
        if (g_mic_btn_lbl)
            lv_label_set_text(g_mic_btn_lbl, g_mic.recording ? "停止" : "录音");
        if (g_mic_btn)
            lv_obj_set_style_bg_color(g_mic_btn,
                lv_color_hex(g_mic.recording ? 0xC0392B : 0x3457A6), 0);

        if (g_mic.recording) {
            /* 正在录：曲名栏每轮显示实时状态，不需要提示窗口 */
            s_mic_msg_until = 0;
        } else {
            char h[40];
            mic_copy_hint(h, sizeof(h));
            if (h[0] && strcmp(s_mic_msg, h) != 0) {
                /* 只在提示内容变化时重置窗口。录音中 version 每 200ms 变一次，
                 * 若每次都续期，提示会永远不消失。 */
                snprintf(s_mic_msg, sizeof(s_mic_msg), "%s", h);
                s_mic_msg_until = lv_tick_get() + 3000;
            }
        }
        if (g_mic.done) {
            mic_rec_ack_done();
            music_rescan_keep_cur();   /* 新录的 WAV 加入播放列表 */
        }
    }
    if (msg_expired) s_mic_msg_until = 0;

    /* ---- 播放状态 ---- */
    if (aud_changed) {
        s_music_shown_ver = g_audio.version;
        music_update_time();
        uint32_t dur = g_audio.dur_ms;
        int pct = dur ? (int)(((uint64_t)g_audio.pos_ms * 1000) / dur) : 0;
        if (pct > 1000) pct = 1000;
        /* 拖动过程中不回写，避免进度条与手指打架；录音时进度条借作电平条 */
        if (!g_mic.recording && !lv_obj_has_state(g_music_slider, LV_STATE_PRESSED))
            lv_slider_set_value(g_music_slider, pct, LV_ANIM_OFF);
        if (g_music_play_lbl)
            lv_label_set_text(g_music_play_lbl, g_audio.playing ? "暂停" : "播放");
        /* 录音时禁止自动切歌：否则播放被停掉后的残留 eof 会把曲名栏抢走 */
        if (g_audio.eof && !g_mic.recording) {
            audio_player_ack_eof();  /* 先确认，避免重复触发自动下一首 */
            music_next();
        }
    }

    /* ---- 曲名栏：录音实时状态 > 提示窗口 > 曲名 ---- */
    if (g_mic.recording) {
        char b[40];
        unsigned sec = g_mic.elapsed_ms / 1000;
        snprintf(b, sizeof(b), "录音中 %u:%02u  电平 %u%%",
                 (unsigned)(sec / 60), (unsigned)(sec % 60), (unsigned)g_mic.peak);
        lv_label_set_text(g_music_title, b);
        lv_slider_set_value(g_music_slider, (int)g_mic.peak * 10, LV_ANIM_OFF);
    } else if (s_mic_msg_until != 0) {
        lv_label_set_text(g_music_title, s_mic_msg);
    } else {
        music_update_title();        /* 提示到期，恢复曲名 */
    }
}

static lv_obj_t *music_make_btn(lv_obj_t *parent, const char *txt, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 84, 36);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2A2A38), 0);
    lv_obj_set_style_radius(b, 18, 0);   /* 药丸形按钮 */
    lv_obj_set_style_border_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

static void build_music_screen(lv_obj_t *parent)
{
    music_scan();

    /* 正在播放：专辑封面（程序绘制的黑胶唱片，免外部素材） */
    lv_obj_t *cover = lv_obj_create(parent);
    lv_obj_set_size(cover, 96, 96);
    lv_obj_align(cover, LV_ALIGN_TOP_MID, 0, 60);
    lv_obj_set_style_radius(cover, 48, 0);                       /* 正圆 */
    lv_obj_set_style_bg_color(cover, lv_color_hex(0x3A2E5C), 0);
    lv_obj_set_style_bg_grad_color(cover, lv_color_hex(0x1F6FEB), 0);
    lv_obj_set_style_bg_grad_dir(cover, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(cover, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(cover, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_opa(cover, LV_OPA_40, 0);
    lv_obj_set_style_shadow_color(cover, lv_color_black(), 0);
    lv_obj_set_style_shadow_ofs_y(cover, 4, 0);
    lv_obj_set_style_shadow_spread(cover, -2, 0);
    lv_obj_clear_flag(cover, LV_OBJ_FLAG_SCROLLABLE);
    /* 黑胶：内圆 + 灰边 + 红心 */
    lv_obj_t *disc = lv_obj_create(cover);
    lv_obj_set_size(disc, 66, 66);
    lv_obj_center(disc);
    lv_obj_set_style_radius(disc, 33, 0);
    lv_obj_set_style_bg_color(disc, lv_color_hex(0x0E0E16), 0);
    lv_obj_set_style_bg_opa(disc, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(disc, lv_color_hex(0x4A4A5A), 0);
    lv_obj_set_style_border_width(disc, 2, 0);
    lv_obj_set_style_border_opa(disc, LV_OPA_COVER, 0);
    lv_obj_clear_flag(disc, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *hole = lv_obj_create(disc);
    lv_obj_set_size(hole, 14, 14);
    lv_obj_center(hole);
    lv_obj_set_style_radius(hole, 7, 0);
    lv_obj_set_style_bg_color(hole, lv_color_hex(0xE53935), 0);
    lv_obj_set_style_bg_opa(hole, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(hole, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(hole, LV_OBJ_FLAG_SCROLLABLE);

    /* 曲名 */
    g_music_title = lv_label_create(parent);
    lv_label_set_text(g_music_title, g_music_count > 0 ? "未播放" : "请放入 WAV/MP3");
    lv_obj_set_style_text_font(g_music_title, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_music_title, lv_color_white(), 0);
    lv_obj_align(g_music_title, LV_ALIGN_TOP_MID, 0, 162);

    /* 进度条（主题色指示 + 圆形白 thumb），两侧时间 */
    g_music_slider = lv_slider_create(parent);
    lv_obj_set_size(g_music_slider, LCD_W - 60, 10);
    lv_obj_align(g_music_slider, LV_ALIGN_TOP_MID, 0, 182);
    lv_slider_set_range(g_music_slider, 0, 1000);
    lv_obj_set_style_bg_color(g_music_slider, lv_color_hex(0x333344), 0);
    lv_obj_set_style_radius(g_music_slider, 5, 0);
    lv_obj_set_style_bg_color(g_music_slider, lv_color_hex(0x2BB673), LV_PART_INDICATOR);
    lv_obj_set_style_radius(g_music_slider, 5, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(g_music_slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_radius(g_music_slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_width(g_music_slider, 14, LV_PART_KNOB);
    lv_obj_set_style_height(g_music_slider, 14, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(g_music_slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_shadow_opa(g_music_slider, LV_OPA_30, LV_PART_KNOB);
    lv_obj_add_event_cb(g_music_slider, music_slider_cb, LV_EVENT_VALUE_CHANGED, NULL);

    g_music_time = lv_label_create(parent);     /* 左侧：当前 */
    lv_label_set_text(g_music_time, "0:00");
    lv_obj_set_style_text_font(g_music_time, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_music_time, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(g_music_time, LV_ALIGN_TOP_LEFT, 6, 182);
    g_music_time_r = lv_label_create(parent);   /* 右侧：总时长 */
    lv_label_set_text(g_music_time_r, "0:00");
    lv_obj_set_style_text_font(g_music_time_r, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_music_time_r, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(g_music_time_r, LV_ALIGN_TOP_RIGHT, -6, 182);

    /* 音量：MAX98357A 没有数字音量寄存器，由 audio_player 在 PCM 上做软件缩放 */
    g_music_vol_slider = lv_slider_create(parent);
    lv_obj_set_size(g_music_vol_slider, LCD_W - 120, 8);
    lv_obj_align(g_music_vol_slider, LV_ALIGN_TOP_MID, 0, 194);
    lv_slider_set_range(g_music_vol_slider, 0, 100);
    lv_slider_set_value(g_music_vol_slider, g_audio.volume, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(g_music_vol_slider, lv_color_hex(0x333344), 0);
    lv_obj_set_style_bg_color(g_music_vol_slider, lv_color_hex(0x1F6FEB), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(g_music_vol_slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_radius(g_music_vol_slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_width(g_music_vol_slider, 10, LV_PART_KNOB);
    lv_obj_set_style_height(g_music_vol_slider, 10, LV_PART_KNOB);
    lv_obj_add_event_cb(g_music_vol_slider, music_vol_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* 控制按钮行：上一首 / 播放暂停 / 下一首 / 录音。
     * 原来 3 个按钮是 84+104+84=272 + 16×2=304，刚好占满 320。
     * 加第 4 个后统一缩到 70 宽：70×4 + 8×3 = 304，仍是同样布局。 */
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, LCD_W, 34);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 206);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_column(row, 8, 0);

    lv_obj_t *b_tmp = music_make_btn(row, "上一首", music_prev_cb);
    lv_obj_set_width(b_tmp, 70);
    g_music_play_btn = music_make_btn(row, "播放", music_toggle_cb);
    lv_obj_set_width(g_music_play_btn, 70);
    lv_obj_set_style_bg_color(g_music_play_btn, lv_color_hex(0x2BB673), 0);  /* 主题色突出 */
    g_music_play_lbl = lv_obj_get_child(g_music_play_btn, 0);
    b_tmp = music_make_btn(row, "下一首", music_next_cb);
    lv_obj_set_width(b_tmp, 70);

    g_mic_btn = music_make_btn(row, mic_rec_available() ? "录音" : "无麦", music_rec_cb);
    lv_obj_set_width(g_mic_btn, 70);
    lv_obj_set_style_bg_color(g_mic_btn, lv_color_hex(0x3457A6), 0);
    g_mic_btn_lbl = lv_obj_get_child(g_mic_btn, 0);
    if (!mic_rec_available()) lv_obj_add_state(g_mic_btn, LV_STATE_DISABLED);

    /* 状态轮询定时器：每 200ms 检查 g_audio / g_mic 的 version，变化才刷新 */
    if (!s_music_timer) s_music_timer = lv_timer_create(music_timer_cb, 200, NULL);
}

static void build_weather_screen(lv_obj_t *parent)
{
    /* 内容容器：标题栏(22~62)之下、底部按钮之上，纵向 flex 堆叠 5 行。
     * 只留核心信息（城市/温度天气/温区风/湿度空气/更新），避免内容过多溢出。 */
    lv_obj_t *cont = lv_obj_create(parent);
    lv_obj_set_size(cont, LCD_W - 24, LV_SIZE_CONTENT);
    lv_obj_align(cont, LV_ALIGN_TOP_MID, 0, 66);
    lv_obj_set_style_bg_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(cont, 0, 0);
    lv_obj_set_style_pad_all(cont, 0, 0);
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(cont, 6, 0);   /* 5 行，间距放宽更透气 */

    g_wx_city = lv_label_create(cont);
    lv_obj_set_style_text_font(g_wx_city, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_wx_city, lv_color_white(), 0);
    lv_label_set_text(g_wx_city, "--");

    g_wx_temp = lv_label_create(cont);   /* 温度 + 天气合并一行 */
    lv_obj_set_style_text_font(g_wx_temp, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_wx_temp, lv_color_white(), 0);
    lv_label_set_text(g_wx_temp, "--.- °C  --");

    g_wx_extra = lv_label_create(cont);  /* 今日温区 + 风向风力 */
    lv_obj_set_style_text_font(g_wx_extra, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_wx_extra, lv_color_hex(0xCCCCCC), 0);
    lv_label_set_text(g_wx_extra, "今日 --~-- °C  --风 --级");

    g_wx_air = lv_label_create(cont);    /* 湿度 + 空气质量 */
    lv_obj_set_style_text_font(g_wx_air, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_wx_air, lv_color_hex(0xAAAAAA), 0);
    lv_label_set_text(g_wx_air, "湿度 --%  空气 --  PM2.5 --");

    g_wx_updated = lv_label_create(cont);
    lv_obj_set_style_text_font(g_wx_updated, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_wx_updated, lv_color_hex(0x888888), 0);
    lv_label_set_text(g_wx_updated, "尚未获取");
    /* 无刷新按钮：进入天气屏自动拉一次(见 APP_WEATHER 分支)，之后 10 分钟周期刷新 */
}

/* ===================== AI 聊天屏 =====================
 * 消息列表只显示最近一次问答（省 RAM）：上方是问题，下方是回复。
 * 输入框 + 拼音键盘复用 WiFi 密码页的方案；Key 存在 NVS，设置浮层可改。 */

/* 拷 volatile 文本（g_ai.reply 由后台任务写）到普通缓冲，保住 volatile 语义 */
static void ai_copy_volatile(const volatile char *src, char *dst, size_t cap)
{
    size_t n = 0;
    if (src) while (n < cap - 1 && src[n]) { dst[n] = (char)src[n]; n++; }
    dst[n] = '\0';
}

/* 聊天历史最多保留 5 轮问答 = 10 个气泡（每轮用户+AI 各一）。
 * 超出时删最老的，避免长时间聊天累积 LVGL 对象耗尽内存池。 */
#define AI_MAX_BUBBLES 10

/* 点击 AI 气泡朗读这条回复（手动播报）。从 label 取当前文字，
 * 传 lv_label_get_text 返回的普通 const char* 给 tts（内部拷到 PSRAM）。 */
static void ai_bubble_speak_cb(lv_event_t *e)
{
    lv_obj_t *lab = lv_event_get_user_data(e);
    if (!lab) return;
    const char *txt = lv_label_get_text(lab);
    if (txt && txt[0] && !g_tts.busy) voice_tts_speak(txt);
}

/* 微信式气泡：is_user=true 靠右绿色，false 靠左深灰。返回气泡对象供复用。
 * text 是 volatile，先拷到局部。每行一个行容器 + 一个气泡 + 一个 label，
 * 消息列表用 flex column 自动往下排，不再重叠。 */
static lv_obj_t *ai_add_bubble(const volatile char *text, bool is_user, lv_color_t text_color)
{
    if (!g_ai_chat_box) return NULL;
    char buf[512];
    ai_copy_volatile(text, buf, sizeof(buf));

    /* 超出上限删最老的气泡（child[0] 是最早那轮）。思考中气泡总是最新创建的，
     * 不会被删到；但仍校验句柄，万一被删就置空，避免刷新回调操作失效对象。 */
    while (lv_obj_get_child_count(g_ai_chat_box) >= AI_MAX_BUBBLES) {
        lv_obj_t *oldest = lv_obj_get_child(g_ai_chat_box, 0);
        if (!oldest) break;
        /* 若思考中气泡在待删子树内，先清句柄（正常不会发生，它总是最新创建的） */
        if (g_ai_thinking_bubble) {
            lv_obj_t *p = g_ai_thinking_bubble;
            while (p && p != g_ai_chat_box && p != oldest) p = lv_obj_get_parent(p);
            if (p == oldest) g_ai_thinking_bubble = NULL;
        }
        lv_obj_delete(oldest);
    }

    /* 行容器：整行宽、高自适应，透明无边框 */
    lv_obj_t *row = lv_obj_create(g_ai_chat_box);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    /* 气泡：宽度按内容自适应但设最大宽，圆角，用户/AI 不同底色 */
    lv_obj_t *bub = lv_obj_create(row);
    lv_obj_set_width(bub, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(bub, LCD_W - 60, 0);
    lv_obj_set_height(bub, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(bub, is_user ? lv_color_hex(0x2E7DE0) : lv_color_hex(0x2A2A38), 0);
    lv_obj_set_style_radius(bub, 8, 0);
    lv_obj_set_style_border_opa(bub, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(bub, 6, 0);
    lv_obj_set_style_pad_gap(bub, 0, 0);
    lv_obj_clear_flag(bub, LV_OBJ_FLAG_SCROLLABLE);
    if (is_user) lv_obj_align(bub, LV_ALIGN_RIGHT_MID, 0, 0);
    else         lv_obj_align(bub, LV_ALIGN_LEFT_MID, 0, 0);

    /* 气泡内文字：自动换行、中文字库、按传入色（错误时红） */
    lv_obj_t *lab = lv_label_create(bub);
    lv_obj_set_width(lab, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(lab, LCD_W - 72, 0);
    lv_label_set_long_mode(lab, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(lab, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(lab, text_color, 0);
    lv_label_set_text(lab, buf);

    /* AI 气泡可点朗读：点一下把这条回复读出来（自动播报关时的手动入口） */
    if (!is_user) {
        lv_obj_add_flag(bub, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(bub, ai_bubble_speak_cb, LV_EVENT_CLICKED, lab);
    }

    lv_obj_scroll_to_y(g_ai_chat_box, LV_COORD_MAX, LV_ANIM_OFF);
    return lab;   /* 返回 label 便于更新「思考中」 */
}

/* 兼容旧调用：按 who 判断左右，颜色由调用方给 */
static void ai_add_msg(const char *who, const volatile char *text, lv_color_t color)
{
    bool is_user = (who && strcmp(who, "我") == 0);
    ai_add_bubble(text, is_user, color);
}

/* 退出输入态：收起键盘、隐藏候选栏、输入框回到底部、恢复列表和按钮行。
 * 发送和「收起键盘」都走这里，保证布局一致。 */
static void ai_leave_input_mode(void)
{
    if (g_ai_kb) {
        lv_keyboard_set_textarea(g_ai_kb, NULL);
        lv_obj_add_flag(g_ai_kb, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_ai_ime) {
        lv_obj_t *cand = lv_ime_pinyin_get_cand_panel(g_ai_ime);
        if (cand) lv_obj_add_flag(cand, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_ai_kb_cancel) lv_obj_add_flag(g_ai_kb_cancel, LV_OBJ_FLAG_HIDDEN);
    if (g_ai_ta) {
        lv_obj_set_align(g_ai_ta, LV_ALIGN_BOTTOM_LEFT);
        lv_obj_set_pos(g_ai_ta, 8, -8);
    }
    if (g_ai_chat_box) lv_obj_clear_flag(g_ai_chat_box, LV_OBJ_FLAG_HIDDEN);
    if (g_ai_bar)      lv_obj_clear_flag(g_ai_bar, LV_OBJ_FLAG_HIDDEN);
}

/* 「收起键盘」按钮：放弃输入态但保留已输入的文字，方便下次接着写 */
static void ai_kb_cancel_cb(lv_event_t *e)
{
    (void)e;
    ai_leave_input_mode();
}

/* 发送按钮 / 键盘 READY 共用 */
static void ai_send_cb(lv_event_t *e)
{
    (void)e;
    if (!g_ai_ta || g_ai.busy) return;
    const char *q = lv_textarea_get_text(g_ai_ta);
    if (!q || !q[0]) return;
    ai_add_msg("我", q, lv_color_white());
    ai_chat_ask(q);                 /* 后台复制问题，异步请求 */
    lv_textarea_set_text(g_ai_ta, "");
    ai_leave_input_mode();
    /* 建一个「思考中」气泡并记住它的 label；回复到达时直接改文字，
     * 不再追加新气泡——这样才像微信的一问一答，不会越积越多。 */
    g_ai_thinking_bubble = ai_add_bubble("思考中...", false, lv_color_hex(0x9AA0B5));
}

/* Key 设置浮层：保存 / 取消 */
/* 收起 Key 浮层的键盘（保留浮层和已输入内容） */
static void ai_key_kb_hide(void)
{
    if (g_ai_key_kb) {
        lv_keyboard_set_textarea(g_ai_key_kb, NULL);
        lv_obj_add_flag(g_ai_key_kb, LV_OBJ_FLAG_HIDDEN);
    }
}

static void ai_key_kb_hide_cb(lv_event_t *e)
{
    (void)e;
    ai_key_kb_hide();
}

/* 点 Key 输入框才弹键盘，平时收起，不遮挡下方按钮 */
static void ai_key_ta_focus_cb(lv_event_t *e)
{
    (void)e;
    if (g_ai_key_kb) {
        lv_obj_clear_flag(g_ai_key_kb, LV_OBJ_FLAG_HIDDEN);
        lv_keyboard_set_textarea(g_ai_key_kb, g_ai_key_ta);
    }
}

static void ai_key_save_cb(lv_event_t *e)
{
    (void)e;
    if (!g_ai_key_ta) return;
    const char *k = lv_textarea_get_text(g_ai_key_ta);
    if (k && k[0]) {
        ai_chat_key_set(k);
        ai_chat_cfg_sync();   /* LVGL 任务栈在内部 RAM，同步给 PSRAM 后台任务 */
        ESP_LOGI("AI", "API key saved (%u chars)", (unsigned)strlen(k));
    }
    ai_key_kb_hide();
    if (g_ai_key_panel) lv_obj_add_flag(g_ai_key_panel, LV_OBJ_FLAG_HIDDEN);
}

static void ai_key_cancel_cb(lv_event_t *e)
{
    (void)e;
    ai_key_kb_hide();
    if (g_ai_key_panel) lv_obj_add_flag(g_ai_key_panel, LV_OBJ_FLAG_HIDDEN);
}

/* 刷新 Key 浮层标题（显示当前平台名） */
static void ai_key_title_refresh(void)
{
    if (!g_ai_key_title) return;
    ai_provider_t p = ai_chat_provider_get();
    lv_label_set_text_fmt(g_ai_key_title, "%s API Key", ai_chat_provider_name(p));
}

/* 点击循环切换平台：智谱 → DeepSeek → 硅基流动 → 智谱。
 * 平台立即存 NVS，每个平台的 Key 独立存储，切换后输入框载入对应 Key。 */
static void ai_key_switch_cb(lv_event_t *e)
{
    (void)e;
    ai_provider_t p = ai_chat_provider_get();
    p = (ai_provider_t)((p + 1) % AI_PROVIDER_MAX);
    ai_chat_provider_set(p);
    ai_chat_cfg_sync();   /* 同步给 PSRAM 后台任务 */
    ai_key_title_refresh();
    char key[96];
    key[0] = '\0';
    ai_chat_key_get(key, sizeof(key));
    lv_textarea_set_text(g_ai_key_ta, key);
    ESP_LOGI("AI", "provider switched to %s", ai_chat_provider_name(p));
}

static void ai_key_open_cb(lv_event_t *e)
{
    (void)e;
    if (!g_ai_key_panel) return;
    ai_key_title_refresh();
    /* 从输入态直接点 Key 时先复位聊天屏布局（Key 浮层有自己的键盘） */
    if (g_ai_kb) {
        lv_keyboard_set_textarea(g_ai_kb, NULL);
        lv_obj_add_flag(g_ai_kb, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_ai_ime) {
        lv_obj_t *cand = lv_ime_pinyin_get_cand_panel(g_ai_ime);
        if (cand) lv_obj_add_flag(cand, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_ai_chat_box) lv_obj_clear_flag(g_ai_chat_box, LV_OBJ_FLAG_HIDDEN);
    if (g_ai_bar)      lv_obj_clear_flag(g_ai_bar, LV_OBJ_FLAG_HIDDEN);
    /* 打开即显示 Key 键盘并绑定输入框：浮层里的 textarea 不会自动触发
     * LV_EVENT_FOCUSED，光靠 focus 回调会导致「键盘根本出不来」。 */
    if (g_ai_key_kb) {
        lv_obj_clear_flag(g_ai_key_kb, LV_OBJ_FLAG_HIDDEN);
        lv_keyboard_set_textarea(g_ai_key_kb, g_ai_key_ta);
        lv_obj_move_foreground(g_ai_key_kb);   /* 在浮层之上，别被浮层盖住 */
    }
    char key[96];
    key[0] = '\0';
    ai_chat_key_get(key, sizeof(key));
    lv_textarea_set_text(g_ai_key_ta, key);
    lv_obj_clear_flag(g_ai_key_panel, LV_OBJ_FLAG_HIDDEN);
}

static void ai_clear_cb(lv_event_t *e)
{
    (void)e;
    g_ai_thinking_bubble = NULL;   /* 气泡已被 clean，句柄失效 */
    if (g_ai_chat_box) lv_obj_clean(g_ai_chat_box);
}

/* 语音按钮：点一下开始录音，再点一下停止并触发识别。
 * 录音期间按钮文字变「停止」，识别期间变「识别中」，由 ui_voice_refresh 更新。 */
static void ai_voice_cb(lv_event_t *e)
{
    (void)e;
    if (!mic_rec_available()) {
        if (g_ai_voice_lbl) lv_label_set_text(g_ai_voice_lbl, "无麦克风");
        return;
    }
    if (voice_asr_is_busy()) return;   /* 识别中，忽略点击 */
    if (mic_rec_is_recording()) {
        mic_rec_stop();                /* 停止 → 录完自动写 WAV */
        if (g_ai_voice_lbl) lv_label_set_text(g_ai_voice_lbl, "处理中");
    } else {
        if (!sd_card_is_mounted()) {
            if (g_ai_voice_lbl) lv_label_set_text(g_ai_voice_lbl, "无SD卡");
            return;
        }
        mic_rec_start();               /* 开始录音 */
        if (g_ai_voice_lbl) lv_label_set_text(g_ai_voice_lbl, "停止");
    }
}

/* 主循环调用：录音完成 → 自动发 ASR；识别完成 → 文字填入输入框 */
static void ui_voice_refresh(void)
{
    if (!g_ai_screen || lv_screen_active() != g_ai_screen) return;

    /* 录音刚完成：拿 WAV 路径发识别 */
    if (g_mic.done) {
        if (g_mic.last_path[0]) {
            char path[160];
            size_t i = 0;
            while (i + 1 < sizeof(path) && g_mic.last_path[i]) {
                path[i] = (char)g_mic.last_path[i]; i++;
            }
            path[i] = '\0';
            if (g_ai_voice_lbl) lv_label_set_text(g_ai_voice_lbl, "识别中");
            voice_asr_start(path);
        }
        mic_rec_ack_done();
    }

    if (g_asr.version == s_asr_shown_ver) return;
    s_asr_shown_ver = g_asr.version;

    if (g_asr.done) {
        /* 识别文字填入输入框，用户确认/修改后再点发送 */
        char txt[sizeof(g_asr.text)];
        size_t i = 0;
        while (i + 1 < sizeof(txt) && g_asr.text[i]) { txt[i] = (char)g_asr.text[i]; i++; }
        txt[i] = '\0';
        if (g_ai_ta) lv_textarea_set_text(g_ai_ta, txt);
        voice_asr_ack_done();
        if (g_ai_voice_lbl) lv_label_set_text(g_ai_voice_lbl, "语音");
    } else if (!g_asr.busy && g_asr.hint[0] && g_ai_voice_lbl) {
        char hint[sizeof(g_asr.hint)];
        size_t i = 0;
        while (i + 1 < sizeof(hint) && g_asr.hint[i]) { hint[i] = (char)g_asr.hint[i]; i++; }
        hint[i] = '\0';
        lv_label_set_text(g_ai_voice_lbl, hint);
    }
}

/* 输入框获得焦点时进入输入态。三段式布局，全部用绝对坐标锁死、互不重叠：
 *   输入框  y=62~88  (26px)
 *   候选栏  y=94~120 (26px，独立一条，左右留边)
 *   键盘    y=120~240
 * 中间 6px 间隙把输入框和候选栏彻底隔开。 */
static void ai_ta_focus_cb(lv_event_t *e)
{
    (void)e;
    if (g_ai_bar)      lv_obj_add_flag(g_ai_bar, LV_OBJ_FLAG_HIDDEN);
    if (g_ai_chat_box) lv_obj_add_flag(g_ai_chat_box, LV_OBJ_FLAG_HIDDEN);
    if (g_ai_ta) {
        lv_obj_set_align(g_ai_ta, LV_ALIGN_TOP_LEFT);
        lv_obj_set_pos(g_ai_ta, 8, 62);
    }
    if (g_ai_kb_cancel) lv_obj_clear_flag(g_ai_kb_cancel, LV_OBJ_FLAG_HIDDEN);
    if (g_ai_kb) {
        lv_obj_clear_flag(g_ai_kb, LV_OBJ_FLAG_HIDDEN);
        lv_keyboard_set_textarea(g_ai_kb, g_ai_ta);
    }
}

static void build_ai_chat_screen(lv_obj_t *parent)
{
    /* ---- 顶部：「语音」+「清空」（Key 已移到设置页） ---- */
    lv_obj_t *bar = g_ai_bar = lv_obj_create(parent);
    lv_obj_set_size(bar, LCD_W - 16, 28);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 64);
    /* 与 scr 同色不透明：PARTIAL 模式下透明容器不绘制，切换时会透出旧屏残影 */
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x101018), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(bar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    /* 语音输入按钮：点开始录音，再点停止并识别；文字随状态变化 */
    g_ai_voice_btn = lv_button_create(bar);
    lv_obj_set_size(g_ai_voice_btn, 96, 26);
    lv_obj_align(g_ai_voice_btn, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_color(g_ai_voice_btn, lv_color_hex(0x2BB673), 0);
    g_ai_voice_lbl = lv_label_create(g_ai_voice_btn);
    lv_label_set_text(g_ai_voice_lbl, mic_rec_available() ? "语音" : "无麦");
    lv_obj_set_style_text_font(g_ai_voice_lbl, &lv_font_cn_16, 0);
    lv_obj_center(g_ai_voice_lbl);
    lv_obj_add_event_cb(g_ai_voice_btn, ai_voice_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *clr = lv_button_create(bar);
    lv_obj_set_size(clr, 72, 26);
    lv_obj_align(clr, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(clr, lv_color_hex(0x6B7280), 0);
    lv_obj_t *clrl = lv_label_create(clr);
    lv_label_set_text(clrl, "清空");
    lv_obj_set_style_text_font(clrl, &lv_font_cn_16, 0);
    lv_obj_center(clrl);
    lv_obj_add_event_cb(clr, ai_clear_cb, LV_EVENT_CLICKED, NULL);

    /* ---- 消息列表：flex column 让每条气泡自动往下排（关键：不设 flex
     * 所有 label 会堆在 (0,0) 重叠）。高 96px，可滚动。 ---- */
    g_ai_chat_box = lv_obj_create(parent);
    lv_obj_set_size(g_ai_chat_box, LCD_W - 16, 96);
    lv_obj_align(g_ai_chat_box, LV_ALIGN_TOP_MID, 0, 100);
    lv_obj_set_style_bg_color(g_ai_chat_box, lv_color_hex(0x16161F), 0);
    lv_obj_set_style_border_opa(g_ai_chat_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(g_ai_chat_box, 6, 0);
    lv_obj_set_style_pad_row(g_ai_chat_box, 6, 0);
    lv_obj_set_flex_flow(g_ai_chat_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_ai_chat_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollbar_mode(g_ai_chat_box, LV_SCROLLBAR_MODE_AUTO);

    /* 欢迎语 */
    ai_add_msg("AI", ai_chat_key_has() ? "你好，请问想聊什么？" : "请先点上方 API Key 填入密钥（默认免费智谱GLM）",
               lv_color_hex(0xCCCCCC));

    /* ---- 底部：输入框 + 发送键 ---- */
    g_ai_ta = lv_textarea_create(parent);
    lv_obj_set_size(g_ai_ta, LCD_W - 84, 26);
    lv_obj_align(g_ai_ta, LV_ALIGN_BOTTOM_LEFT, 8, -8);
    lv_textarea_set_one_line(g_ai_ta, true);
    lv_textarea_set_placeholder_text(g_ai_ta, "输入消息");
    lv_obj_set_style_text_font(g_ai_ta, &lv_font_cn_16, 0);
    lv_obj_add_event_cb(g_ai_ta, ai_send_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(g_ai_ta, ai_ta_focus_cb, LV_EVENT_FOCUSED, NULL);

    lv_obj_t *send = lv_button_create(parent);
    lv_obj_set_size(send, 64, 34);
    lv_obj_align(send, LV_ALIGN_BOTTOM_RIGHT, -8, -8);
    lv_obj_set_style_bg_color(send, lv_color_hex(0x2E7DE0), 0);
    lv_obj_t *sendl = lv_label_create(send);
    lv_label_set_text(sendl, "发送");
    lv_obj_set_style_text_font(sendl, &lv_font_cn_16, 0);
    lv_obj_center(sendl);
    lv_obj_add_event_cb(send, ai_send_cb, LV_EVENT_CLICKED, NULL);

    /* ---- 拼音键盘（默认隐藏，输入框聚焦时弹出） ---- */
    g_ai_kb = lv_keyboard_create(parent);
    lv_obj_set_size(g_ai_kb, LCD_W, 120);
    lv_obj_align(g_ai_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(g_ai_kb, LV_OBJ_FLAG_HIDDEN);
    g_ai_ime = lv_ime_pinyin_create(parent);
    lv_ime_pinyin_set_dict(g_ai_ime, (lv_pinyin_dict_t *)lv_pinyin_dict_cn);
    lv_ime_pinyin_set_keyboard(g_ai_ime, g_ai_kb);
    lv_obj_t *cand = lv_ime_pinyin_get_cand_panel(g_ai_ime);
    if (cand) {
        /* 候选字是 buttonmatrix 的按钮文字，用 LV_PART_ITEMS 的字体绘制；
         * 设在 part 0 不生效，会回退到不含汉字的默认字体 → 一片方框。 */
        lv_obj_set_style_text_font(cand, &lv_font_cn_16, LV_PART_ITEMS);
        lv_obj_set_style_text_color(cand, lv_color_white(), LV_PART_ITEMS);
        lv_obj_set_style_bg_color(cand, lv_color_hex(0x24242F), 0);
        lv_obj_set_style_bg_opa(cand, LV_OPA_COVER, 0);
        /* 绝对定位锁死候选栏 y=94~120，不依赖 align_to（它会因 set_keyboard
         * 内按 12px 算过的位置而在改高度后错位）。左右留 8px，独立成一条。 */
        lv_obj_set_align(cand, LV_ALIGN_TOP_LEFT);
        lv_obj_set_pos(cand, 8, 94);
        lv_obj_set_size(cand, LCD_W - 16, 26);
        lv_obj_set_style_pad_all(cand, 1, 0);
        lv_obj_set_style_pad_gap(cand, 1, 0);
        lv_obj_set_style_border_width(cand, 1, 0);
        lv_obj_set_style_border_color(cand, lv_color_hex(0x4A4A5A), 0);
        lv_obj_set_style_radius(cand, 4, 0);
    }

    /* 输入态的「收起键盘」按钮：放在输入框右侧，默认隐藏 */
    g_ai_kb_cancel = lv_button_create(parent);
    lv_obj_set_size(g_ai_kb_cancel, 60, 26);
    lv_obj_set_align(g_ai_kb_cancel, LV_ALIGN_TOP_LEFT);
    lv_obj_set_pos(g_ai_kb_cancel, 8 + (LCD_W - 84) + 4, 62);
    lv_obj_set_style_bg_color(g_ai_kb_cancel, lv_color_hex(0x6B7280), 0);
    lv_obj_t *kb_cancel_lbl = lv_label_create(g_ai_kb_cancel);
    lv_label_set_text(kb_cancel_lbl, "收起");
    lv_obj_set_style_text_font(kb_cancel_lbl, &lv_font_cn_16, 0);
    lv_obj_center(kb_cancel_lbl);
    lv_obj_add_event_cb(g_ai_kb_cancel, ai_kb_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(g_ai_kb_cancel, LV_OBJ_FLAG_HIDDEN);

    /* API Key 浮层已从聊天屏移出，改为全局顶层浮层 build_ai_key_panel()
     * 在 bootstrap 里创建——这样设置屏也能直接打开，不必先进入聊天屏。 */
}

/* 主循环调用：只在 AI 屏可见且 version 变化时刷新最新回复 */
static void ui_ai_screen_refresh(void)
{
    if (!g_ai_screen || lv_screen_active() != g_ai_screen || !g_ai_chat_box) return;
    if (g_ai.version == s_ai_shown_ver) return;
    s_ai_shown_ver = g_ai.version;

    char buf[512];
    ai_copy_volatile(g_ai.reply, buf, sizeof(buf));
    if (g_ai_thinking_bubble && lv_obj_is_valid(g_ai_thinking_bubble)) {
        /* 直接把「思考中」气泡改成回复文字，按错误与否换色 */
        lv_label_set_text(g_ai_thinking_bubble, buf);
        lv_obj_set_style_text_color(g_ai_thinking_bubble,
            g_ai.error ? lv_color_hex(0xFF8B85) : lv_color_white(), 0);
        g_ai_thinking_bubble = NULL;
        lv_obj_scroll_to_y(g_ai_chat_box, LV_COORD_MAX, LV_ANIM_OFF);
    } else {
        /* 没有待更新气泡（如进屏对齐后收到新消息），新建一条 AI 气泡 */
        ai_add_bubble(buf, false, g_ai.error ? lv_color_hex(0xFF8B85) : lv_color_white());
    }
    /* 自动播报：只在请求已结束(busy=false)且非错误时朗读真实回复。
     * AI 请求有两次 version++：①"思考中"(busy=true) ②真实回复(busy=false)。
     * 若不加 !g_ai.busy，会先念"思考中"，等真实回复到达时 TTS 还忙而被跳过，
     * 结果只能听到"思考中"。 */
    if (g_tts_auto && !g_ai.error && !g_ai.busy && buf[0] && !g_tts.busy)
        voice_tts_speak(buf);
}

/* API Key 设置浮层：全局挂在 lv_layer_top()，任何屏都能打开。
 * 由 lvgl_ui_bootstrap() 创建一次；入口在「设置」页，聊天屏不再放 Key 按钮。 */
static void build_ai_key_panel(void)
{
    g_ai_key_panel = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_ai_key_panel, LCD_W, LCD_H);
    lv_obj_set_pos(g_ai_key_panel, 0, 0);
    lv_obj_set_style_bg_color(g_ai_key_panel, lv_color_hex(0x101018), 0);
    lv_obj_set_style_bg_opa(g_ai_key_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_ai_key_panel, 0, 0);
    lv_obj_set_style_border_opa(g_ai_key_panel, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(g_ai_key_panel, LV_OBJ_FLAG_SCROLLABLE);

    /* 控件排在键盘上方（键盘 y=144~240），互不重叠。标题含中文平台名用中文字库。 */
    g_ai_key_title = lv_label_create(g_ai_key_panel);
    lv_label_set_text(g_ai_key_title, "API Key");
    lv_obj_set_style_text_font(g_ai_key_title, &lv_font_cn_16, 0);
    lv_obj_set_pos(g_ai_key_title, 16, 24);
    ai_key_title_refresh();

    /* 切换平台：智谱 → DeepSeek → 硅基流动 */
    g_ai_key_switch = lv_button_create(g_ai_key_panel);
    lv_obj_set_size(g_ai_key_switch, 96, 24);
    lv_obj_set_pos(g_ai_key_switch, LCD_W - 112, 20);
    lv_obj_set_style_bg_color(g_ai_key_switch, lv_color_hex(0x8B5CF6), 0);
    lv_obj_t *swl = lv_label_create(g_ai_key_switch);
    lv_label_set_text(swl, "切换平台");
    lv_obj_set_style_text_font(swl, &lv_font_cn_16, 0);
    lv_obj_center(swl);
    lv_obj_add_event_cb(g_ai_key_switch, ai_key_switch_cb, LV_EVENT_CLICKED, NULL);

    /* Key 是 ASCII，标准键盘即可（无 IME/候选栏） */
    g_ai_key_ta = lv_textarea_create(g_ai_key_panel);
    lv_obj_set_size(g_ai_key_ta, LCD_W - 32, 32);
    lv_obj_set_pos(g_ai_key_ta, 16, 46);
    lv_textarea_set_one_line(g_ai_key_ta, true);
    lv_textarea_set_text(g_ai_key_ta, "");
    lv_obj_set_style_text_font(g_ai_key_ta, &lv_font_montserrat_16, 0);
    lv_obj_add_event_cb(g_ai_key_ta, ai_key_ta_focus_cb, LV_EVENT_FOCUSED, NULL);

    lv_obj_t *ks = lv_button_create(g_ai_key_panel);
    lv_obj_set_size(ks, 120, 30);
    lv_obj_set_pos(ks, 16, 86);
    lv_obj_set_style_bg_color(ks, lv_color_hex(0x2E7DE0), 0);
    lv_obj_t *ksl = lv_label_create(ks);
    lv_label_set_text(ksl, "保存");
    lv_obj_set_style_text_font(ksl, &lv_font_cn_16, 0);
    lv_obj_center(ksl);
    lv_obj_add_event_cb(ks, ai_key_save_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *kc = lv_button_create(g_ai_key_panel);
    lv_obj_set_size(kc, 120, 30);
    lv_obj_set_pos(kc, 176, 86);
    lv_obj_t *kcl = lv_label_create(kc);
    lv_label_set_text(kcl, "取消");
    lv_obj_set_style_text_font(kcl, &lv_font_cn_16, 0);
    lv_obj_center(kcl);
    lv_obj_add_event_cb(kc, ai_key_cancel_cb, LV_EVENT_CLICKED, NULL);

    /* 收起键盘按钮：键盘弹出时仍可点（y=122~142，键盘从 144 起） */
    lv_obj_t *khh = lv_button_create(g_ai_key_panel);
    lv_obj_set_size(khh, 120, 20);
    lv_obj_set_pos(khh, 100, 122);
    lv_obj_set_style_bg_color(khh, lv_color_hex(0x6B7280), 0);
    lv_obj_t *khl = lv_label_create(khh);
    lv_label_set_text(khl, "收起键盘");
    lv_obj_set_style_text_font(khl, &lv_font_cn_16, 0);
    lv_obj_center(khl);
    lv_obj_add_event_cb(khh, ai_key_kb_hide_cb, LV_EVENT_CLICKED, NULL);

    /* 浮层专用键盘：打开时由 ai_key_open_cb 主动显示 */
    g_ai_key_kb = lv_keyboard_create(g_ai_key_panel);
    lv_obj_set_size(g_ai_key_kb, LCD_W, 96);
    lv_obj_align(g_ai_key_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(g_ai_key_kb, LV_OBJ_FLAG_HIDDEN);

    lv_obj_add_flag(g_ai_key_panel, LV_OBJ_FLAG_HIDDEN);
}

/* ---------------- 电脑监控屏（TCP 从 PC 端 AIDA64 读取，每秒刷新） ---------------- */

static void build_pcmon_screen(lv_obj_t *parent)
{
    /* 可滚动的传感器列表容器（标题栏 22~62 之下，底部状态条之上） */
    lv_obj_t *cont = lv_obj_create(parent);
    lv_obj_set_size(cont, LCD_W - 10, LCD_H - 86);
    lv_obj_align(cont, LV_ALIGN_TOP_MID, 0, 62);
    /* 与 scr 同色不透明：PARTIAL 模式下透明容器不绘制，切换时会透出旧屏残影 */
    lv_obj_set_style_bg_color(cont, lv_color_hex(0x101018), 0);
    lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(cont, 0, 0);
    lv_obj_set_style_pad_all(cont, 4, 0);
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(cont, 2, 0);
    lv_obj_add_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(cont, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(cont, LV_SCROLLBAR_MODE_AUTO);

    for (int i = 0; i < PC_MON_MAX_SENSORS; i++) {
        lv_obj_t *l = lv_label_create(cont);
        lv_obj_set_width(l, LCD_W - 22);
        lv_obj_set_style_text_font(l, &lv_font_cn_16, 0);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_text(l, "");
        g_pcmon_labels[i] = l;
    }

    /* 底部状态条（固定，不随列表滚动） */
    g_pcmon_status = lv_label_create(parent);
    lv_obj_set_width(g_pcmon_status, LCD_W - 12);
    lv_obj_align(g_pcmon_status, LV_ALIGN_BOTTOM_LEFT, 6, -4);
    lv_obj_set_style_text_font(g_pcmon_status, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_pcmon_status, lv_color_hex(0x888888), 0);
    lv_obj_set_style_text_align(g_pcmon_status, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_text(g_pcmon_status, "未连接");
}

/* ---------------- 2048 小游戏 ---------------- */

/* 在标准 4x4 棋盘上玩 2048：滑动控制方向，棋盘格存 2 的幂次。
 * 显示层用独立 tile 对象（每个数字方块一个），移动时做滑动+合并弹入动画，更流畅。 */

/* 第 idx 个格子（0..15）相对 g_board_bg 的像素坐标 */
static void cell_xy(int idx, int *x, int *y)
{
    int r = idx / 4, c = idx % 4;
    *x = g_gap + c * (g_cell + g_gap);
    *y = g_gap + r * (g_cell + g_gap);
}

/* 根据数值返回方块背景色/文字色（经典 2048 配色） */
static void tile_colors(uint16_t v, uint32_t *bg, uint32_t *fg)
{
    *fg = 0x000000;
    switch (v) {
    case 2:    *bg = 0xEEE4DA; break;
    case 4:    *bg = 0xEDE0C8; break;
    case 8:    *bg = 0xF2B179; *fg = 0xFFFFFF; break;
    case 16:   *bg = 0xF59563; *fg = 0xFFFFFF; break;
    case 32:   *bg = 0xF67C5F; *fg = 0xFFFFFF; break;
    case 64:   *bg = 0xF65E3B; *fg = 0xFFFFFF; break;
    case 128:  *bg = 0xEDCF72; *fg = 0xFFFFFF; break;
    case 256:  *bg = 0xEDCC61; *fg = 0xFFFFFF; break;
    case 512:  *bg = 0xEDC850; *fg = 0xFFFFFF; break;
    case 1024: *bg = 0xEDC53F; *fg = 0xFFFFFF; break;
    case 2048: *bg = 0xEDC22E; *fg = 0xFFFFFF; break;
    default:   *bg = 0x3C3A32; *fg = 0xFFFFFF; break;   /* 4096+ */
    }
}

/* 把数值写入方块标签，并按位数自适应字号避免溢出 */
static void tile_set_text(lv_obj_t *lbl, uint16_t v)
{
    char buf[8];
    int len = snprintf(buf, sizeof(buf), "%u", (unsigned)v);
    lv_label_set_text(lbl, buf);
    const lv_font_t *f = &lv_font_montserrat_20;
    if (len >= 4)      f = &lv_font_montserrat_14;
    else if (len == 3) f = &lv_font_montserrat_16;
    lv_obj_set_style_text_font(lbl, f, 0);
}

/* 创建一个数字方块对象并放到 idx 位置（调用方负责初始缩放/动画） */
static void tile_create(int idx, uint16_t v)
{
    int x, y; cell_xy(idx, &x, &y);
    uint32_t bg, fg; tile_colors(v, &bg, &fg);
    lv_obj_t *o = lv_obj_create(g_board_bg);
    lv_obj_set_size(o, g_cell, g_cell);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_radius(o, 6, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_shadow_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = lv_label_create(o);
    tile_set_text(l, v);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), 0);
    lv_obj_center(l);
    g_tile_obj[idx] = o;
    g_tile_lbl[idx] = l;
}

/* 在空格随机生成一个新方块，返回其索引（满则返回 -1） */
static int game_spawn(void)
{
    int empty[16], n = 0;
    for (int i = 0; i < 16; i++) if (g_board[i] == 0) empty[n++] = i;
    if (n == 0) return -1;
    int idx = empty[rand() % n];
    g_board[idx] = (rand() % 10 == 0) ? 4 : 2;
    return idx;
}

static void game_update_score(void)
{
    if (g_game_score_label) lv_label_set_text_fmt(g_game_score_label, "分数: %u", (unsigned)g_game_score);
}

/* 全量重绘：删除所有方块对象，按当前 g_board 重建 */
static void game_render(void)
{
    for (int i = 0; i < 16; i++) {
        if (g_tile_obj[i]) { lv_obj_del(g_tile_obj[i]); g_tile_obj[i] = NULL; g_tile_lbl[i] = NULL; }
        if (g_board[i] != 0) tile_create(i, g_board[i]);
    }
}

/* 开新局：清空棋盘，放两个起始方块并重绘 */
static void game_new(void)
{
    for (int i = 0; i < 16; i++) g_board[i] = 0;
    g_game_score = 0;
    game_spawn();
    game_spawn();
    game_render();
    game_update_score();
}

/* 棋盘移动的一步描述：目标值、保留源索引、被合并源索引（-1=无） */
typedef struct { uint16_t val; int keep; int merge; } nl_t;

/* 按方向滑动：先算逻辑并写回 g_board，再全量重绘 */
static void game_move(lv_dir_t dir)
{
    /* 每条线（行/列）按“方向近端->远端”排好的 4 个格子索引 */
    int lines[4][4];
    if (dir == LV_DIR_LEFT || dir == LV_DIR_RIGHT) {
        for (int r = 0; r < 4; r++)
            for (int k = 0; k < 4; k++)
                lines[r][k] = r * 4 + ((dir == LV_DIR_LEFT) ? k : 3 - k);
    } else {
        for (int c = 0; c < 4; c++)
            for (int k = 0; k < 4; k++)
                lines[c][k] = ((dir == LV_DIR_TOP) ? k : 3 - k) * 4 + c;
    }

    nl_t newlist[4][4];
    int m[4] = {0};
    bool changed = false;

    /* 1) 逻辑计算并写回 g_board */
    for (int L = 0; L < 4; L++) {
        int srcs[4], sn = 0;
        for (int k = 0; k < 4; k++) if (g_board[lines[L][k]] != 0) srcs[sn++] = lines[L][k];
        int i = 0;
        while (i < sn) {
            if (i + 1 < sn && g_board[srcs[i]] == g_board[srcs[i + 1]]) {
                uint16_t nv = (uint16_t)(g_board[srcs[i]] * 2);
                g_game_score += nv;
                newlist[L][m[L]].val   = nv;
                newlist[L][m[L]].keep  = srcs[i];
                newlist[L][m[L]].merge = srcs[i + 1];
                changed = true;
                i += 2;
            } else {
                newlist[L][m[L]].val   = g_board[srcs[i]];
                newlist[L][m[L]].keep  = srcs[i];
                newlist[L][m[L]].merge = -1;
                i += 1;
            }
            if (newlist[L][m[L]].keep != lines[L][m[L]]) changed = true;
            m[L]++;
        }
        for (int k = 0; k < 4; k++) g_board[lines[L][k]] = (k < m[L]) ? newlist[L][k].val : 0;
    }
    if (!changed) return;

    /* 2) 移动后生成一个新方块并全量重绘 */
    game_spawn();
    game_render();
    game_update_score();
}

/* 手势回调：屏幕对象上检测到滑动即移动棋盘 */
static void game_gesture_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_GESTURE) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(lv_event_get_indev(e));
    game_move(dir);
}

/* ---------------- 游戏 App 选择菜单 ----------------
 * 进入「游戏」App 时弹出一个 modal 让用户在 2048 / 贪吃蛇 之间二选一,
 * 不修改主界面 9 个 App 布局。模态挂在 lv_layer_top() 上盖住当前屏。 */
static lv_obj_t *g_game_mbox = NULL;
static void build_game_screen(lv_obj_t *scr);  /* 前置声明 */

static void game_mbox_close(void)
{
    if (!g_game_mbox) return;
    lv_obj_del(g_game_mbox);
    g_game_mbox = NULL;
}

static void game_mbox_2048_cb(lv_event_t *e)
{
    (void)e;
    game_mbox_close();
    if (!g_game_screen) { g_game_screen = make_app_screen("游戏2048"); build_game_screen(g_game_screen); }
    ui_open_screen_anim(g_game_screen, APP_GAME);
}

static void game_mbox_snake_cb(lv_event_t *e)
{
    (void)e;
    game_mbox_close();
    snake_create_screen();   /* 内部已 ui_open_screen_anim 切屏 */
}

static void game_mbox_cancel_cb(lv_event_t *e)
{
    (void)e;
    game_mbox_close();
    ui_go_home();        /* ui.h 已声明 */
}

static void show_game_chooser(void)
{
    if (g_game_mbox) { lv_obj_del(g_game_mbox); g_game_mbox = NULL; }

    lv_obj_t *m = lv_obj_create(lv_layer_top());
    g_game_mbox = m;
    lv_obj_set_size(m, 200, 210);
    lv_obj_center(m);
    lv_obj_set_style_bg_color(m, lv_color_hex(0x1A1A2E), 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(m, lv_color_hex(0x4CAF50), 0);
    lv_obj_set_style_border_width(m, 2, 0);
    lv_obj_set_style_radius(m, 12, 0);
    lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(m);
    lv_label_set_text(title, "选游戏");
    lv_obj_set_style_text_font(title, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 8);

    /* 2048 按钮 */
    lv_obj_t *b1 = lv_button_create(m);
    lv_obj_set_size(b1, 160, 36);
    lv_obj_align(b1, LV_ALIGN_TOP_MID, 0, 36);
    lv_obj_set_style_bg_color(b1, lv_color_hex(0x607D8B), 0);
    lv_obj_t *l1 = lv_label_create(b1);
    lv_label_set_text(l1, "2048");
    lv_obj_set_style_text_font(l1, &lv_font_cn_16, 0);
    lv_obj_center(l1);
    lv_obj_add_event_cb(b1, game_mbox_2048_cb, LV_EVENT_CLICKED, NULL);

    /* 贪吃蛇 按钮 */
    lv_obj_t *b2 = lv_button_create(m);
    lv_obj_set_size(b2, 160, 36);
    lv_obj_align(b2, LV_ALIGN_TOP_MID, 0, 80);
    lv_obj_set_style_bg_color(b2, lv_color_hex(0x4CAF50), 0);
    lv_obj_t *l2 = lv_label_create(b2);
    lv_label_set_text(l2, "贪吃蛇");
    lv_obj_set_style_text_font(l2, &lv_font_cn_16, 0);
    lv_obj_center(l2);
    lv_obj_add_event_cb(b2, game_mbox_snake_cb, LV_EVENT_CLICKED, NULL);

    /* 取消按钮 */
    lv_obj_t *b3 = lv_button_create(m);
    lv_obj_set_size(b3, 160, 30);
    lv_obj_align(b3, LV_ALIGN_TOP_MID, 0, 130);
    lv_obj_set_style_bg_color(b3, lv_color_hex(0x424242), 0);
    lv_obj_t *l3 = lv_label_create(b3);
    lv_label_set_text(l3, "取消");
    lv_obj_set_style_text_font(l3, &lv_font_cn_16, 0);
    lv_obj_center(l3);
    lv_obj_add_event_cb(b3, game_mbox_cancel_cb, LV_EVENT_CLICKED, NULL);
}

/* 构建 2048 游戏屏：标题栏右侧分数 + 4x4 棋盘底框（按实际尺寸预算格子大小居中） */
static void build_game_screen(lv_obj_t *scr)
{
    static bool seeded = false;
    if (!seeded) { srand((unsigned)(esp_timer_get_time() & 0xFFFFFFFF)); seeded = true; }

    /* 标题栏右侧显示分数（make_app_screen 已建好标题栏） */
    g_game_score_label = lv_label_create(scr);
    lv_label_set_text(g_game_score_label, "分数: 0");
    lv_obj_set_style_text_font(g_game_score_label, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_game_score_label, lv_color_hex(0x9AA0B5), 0);
    lv_obj_align(g_game_score_label, LV_ALIGN_TOP_RIGHT, -12, 30);

    /* 4x4 棋盘：格子边长取“宽、高可用空间”的较小者并居中，适配任意分辨率 */
    const int W = lv_obj_get_width(scr);
    const int H = lv_obj_get_height(scr);
    const int top = 66;
    const int bottom = 8;
    const int avail_w = W - 24;
    const int avail_h = H - top - bottom;
    g_gap = 6;
    g_cell = ((avail_w < avail_h ? avail_w : avail_h) - 5 * g_gap) / 4;
    const int board_total = 4 * g_cell + 5 * g_gap;
    const int ox = (W - board_total) / 2;
    const int oy = top + (avail_h - board_total) / 2;

    g_board_bg = lv_obj_create(scr);
    lv_obj_set_size(g_board_bg, board_total, board_total);
    lv_obj_set_pos(g_board_bg, ox - g_gap, oy - g_gap);
    lv_obj_set_style_bg_color(g_board_bg, lv_color_hex(0xBBADA0), 0);
    lv_obj_set_style_radius(g_board_bg, 8, 0);
    lv_obj_set_style_border_opa(g_board_bg, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_board_bg, 0, 0);
    lv_obj_set_style_pad_all(g_board_bg, 0, 0);
    lv_obj_set_style_shadow_opa(g_board_bg, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(g_board_bg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g_board_bg, LV_SCROLLBAR_MODE_OFF);

    /* 16 个固定单元格背景框（空格也显示，作为数字块的底色） */
    for (int i = 0; i < 16; i++) {
        int x, y; cell_xy(i, &x, &y);
        lv_obj_t *c = lv_obj_create(g_board_bg);
        lv_obj_set_size(c, g_cell, g_cell);
        lv_obj_set_pos(c, x, y);
        lv_obj_set_style_bg_color(c, lv_color_hex(0xCDC1B4), 0);
        lv_obj_set_style_radius(c, 6, 0);
        lv_obj_set_style_border_opa(c, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(c, 0, 0);
        lv_obj_set_style_pad_all(c, 0, 0);
        lv_obj_set_style_shadow_opa(c, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_OFF);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE);
        g_cell_bg[i] = c;
    }

    /* 在屏幕对象上检测滑动手势控制方向 */
    lv_obj_add_event_cb(scr, game_gesture_cb, LV_EVENT_GESTURE, NULL);

    game_new();
}

/* ===================================================================
 * 主循环周期性刷新逻辑（抽出独立函数，保持 lvgl_task 主循环简洁易读）
 * =================================================================== */

/* 触摸初始化：FT6336 注册为 LVGL 指针输入设备 */
/* ---------------- 小说阅读器 ----------------
 * 支持多本书：g_novel_books[] 由 novel_text.h 提供（书名 + 正文指针）。
 * 文本是 const 数组，常驻 Flash，不进 RAM；翻页时只把当前页那一小段
 * 拷进栈上缓冲再交给 LVGL（LVGL 会自行复制一份），因此内存开销极小。
 * 小说屏有两层：书单（列表）-> 点书名进入阅读器（正文 + 翻页）。
 * -------------------------------------------- */
#define NOVEL_LINES_PER_PAGE  13    /* 每页渲染行数 */
#define NOVEL_LINE_CHARS      13    /* 每行中文字数 */

static lv_obj_t *g_novel_screen  = NULL;
static lv_obj_t *g_novel_list    = NULL;   /* 书单容器 */
static lv_obj_t *g_novel_reader  = NULL;   /* 阅读器容器（初始隐藏） */
static lv_obj_t *g_novel_label   = NULL;
static lv_obj_t *g_novel_page_lb = NULL;
static lv_obj_t *g_novel_title   = NULL;   /* 顶栏标题（书单="小说"，阅读=书名） */
static bool      g_novel_in_reader = false;
static int       g_cur_book  = 0;
static int       g_cur_page  = 0;
static int       g_cur_pages = 0;

/* 小说：扫描 SD 卡固定文件夹 NOVEL_DIR 下的 .txt/.md 作书单；
 * 内置 g_novel_books[]（Flash）始终在书单最前。 */
#define NOVEL_DIR        SD_MOUNT_POINT "/novels"   /* 内存卡里放电子书的文件夹 */
#define NOVEL_SD_MAX     32
#define NOVEL_PATH_LEN   300
typedef struct {
    char  title[128];
    char  path[NOVEL_PATH_LEN];
    FILE *fp;              /* 当前打开的流（阅读时）；NULL=未打开 */
    long *page_off;        /* 每页起始字节偏移，长度 pages+1（阅读前构建） */
    int   pages;           /* 总页数 */
    int   fbytes;          /* 文件字节数（日志用） */
} novel_sd_book_t;

/* SD 书单 32×sizeof(novel_sd_book_t)≈14KB：从 PSRAM 分配，省内部 DRAM */
static novel_sd_book_t *g_sd_books = NULL;
static int              g_sd_count = 0;

/* 当前阅读的书（统一访问层）：Flash 书用 flash_text，SD 书用 fp+page_off 流式读 */
static struct {
    bool        is_sd;
    int         sd_idx;     /* SD 书在 g_sd_books 的索引（关闭 fp 用） */
    const char *flash_text; /* Flash 书正文 */
    FILE       *fp;         /* SD 书流 */
    long       *page_off;   /* SD 书页偏移表 */
    int         pages;      /* 总页数 */
} g_cur = {0};

/* 书单行池：内置书 + SD 书上限，进入时由 novel_refresh_list 填充 */
static lv_obj_t *g_novel_rows[NOVEL_BOOK_COUNT + NOVEL_SD_MAX];
static lv_obj_t *g_novel_row_name[NOVEL_BOOK_COUNT + NOVEL_SD_MAX];

/* UTF-8：把 pos 移到下一个字符起始，避免按字节截断汉字 */
static size_t novel_utf8_next(const char *s, size_t pos)
{
    while (s[pos] != '\0' && ((unsigned char)s[pos] & 0xC0u) == 0x80u) pos++;
    return pos;
}

/* 从第 pos 个字节起，前进 n 个「渲染行」（硬换行 \n 算一行，满 NOVEL_LINE_CHARS 字自动折行算一行）。
 * 返回新字节位置。用于按「屏幕行」分页，避免换行多的文本被固定字符数分页裁掉/跳过。 */
static size_t novel_skip_lines(const char *s, size_t pos, int n_lines)
{
    int line = 1, col = 0;
    size_t i = pos;
    while (s[i] != '\0') {
        unsigned char c = (unsigned char)s[i];
        if (c == '\r') { i++; continue; }
        if (c == '\n') {
            line++; col = 0;
            if (line > n_lines) return i + 1;   /* 下一行起点（\n 之后） */
            i++; continue;
        }
        if ((c & 0xC0u) != 0x80u) {              /* 新字符起始 */
            col++;
            if (col > NOVEL_LINE_CHARS) {        /* 软换行（自动折行） */
                line++; col = 1;
                if (line > n_lines) return i;    /* 当前字是新行首 */
            }
        }
        i = novel_utf8_next(s, i + 1);
    }
    return i;
}

static int novel_page_count(const char *text)
{
    int pages = 0;
    size_t pos = 0;
    while (text[pos] != '\0') {
        pos = novel_skip_lines(text, pos, NOVEL_LINES_PER_PAGE);
        pages++;
    }
    return pages;
}

/* 打开 SD 书并构建「页偏移表」（按渲染行分页，记录每页起始字节）。
 * 只遍历一次文件统计字符边界，不把整本载入内存；之后显示时按页 fseek+fread。
 * 返回 true 表示可用（fp 保持打开，page_off 常驻）。 */
static bool novel_sd_open(int j)
{
    novel_sd_book_t *b = &g_sd_books[j];
    const char *path = b->path;
    if (b->page_off) {                         /* 已构建过，恢复流即可 */
        if (!b->fp) b->fp = fopen(path, "rb");
        return b->fp != NULL;
    }
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 0) { fclose(f); return false; }
    b->fbytes = (int)fsize;

    int maxp = (int)(fsize / (NOVEL_LINE_CHARS * NOVEL_LINES_PER_PAGE * 2)) + 16;  /* 页数上限（保守估算，留余量） */
    long *off = (long *)heap_caps_malloc(sizeof(long) * (size_t)(maxp + 1), MALLOC_CAP_SPIRAM);
    if (!off) off = (long *)heap_caps_malloc(sizeof(long) * (size_t)(maxp + 1), MALLOC_CAP_DEFAULT);
    if (!off) { fclose(f); return false; }

    int  pages = 0;
    off[0] = 0;
    long pos = 0;          /* 当前字节偏移（下一字节待读位置） */
    int  line = 1, col = 0;/* 按「渲染行」分页：硬换行 + 满 NOVEL_LINE_CHARS 字软换行 */
    char tmp[4096];
    size_t got;
    int   recover = 0;     /* SD 读失败时重挂 SD 卡并续读的次数 */
    while (1) {
        got = fread(tmp, 1, sizeof(tmp), f);
        if (got == 0) {
            if (feof(f)) break;
            if (recover++ < 3) {                     /* 卡掉线：重挂 SD + 重开文件，从 pos 续读 */
                ESP_LOGW("NOVEL", "read error, remount SD (try %d)", recover);
                fclose(f);
                sd_card_unmount();
                sd_card_mount(true);
                f = fopen(path, "rb");
                if (!f) { heap_caps_free(off); return false; }
                fseek(f, pos, SEEK_SET);
                continue;
            }
            ESP_LOGW("NOVEL", "read error while indexing '%s', abort", b->title);
            heap_caps_free(off); fclose(f); return false;
        }
        recover = 0;
        for (size_t k = 0; k < got; k++) {
            unsigned char c = (unsigned char)tmp[k];
            if (c == '\r') { pos++; continue; }          /* \r 不占行 */
            if (c == '\n') {                             /* 硬换行：新行 */
                line++; col = 0; pos++;
                if (line > NOVEL_LINES_PER_PAGE) { pages++; off[pages] = pos; line = 1; }
                continue;
            }
            if ((c & 0xC0u) != 0x80u) {                  /* 新字符起始 */
                col++;
                if (col > NOVEL_LINE_CHARS) {            /* 软换行（自动折行） */
                    line++; col = 1;
                    if (line > NOVEL_LINES_PER_PAGE) { pages++; off[pages] = pos; line = 1; }
                }
            }
            pos++;
        }
    }
    if (pages == 0 || pos > off[pages]) { pages++; off[pages] = pos; }   /* 末页边界 */

    b->pages    = pages;
    b->page_off = off;
    b->fp       = f;                                     /* 保持打开，阅读时复用 */
    ESP_LOGI("NOVEL", "open '%s' %d bytes, %d pages", b->title, b->fbytes, pages);
    return true;
}

/* 扫描 SD 卡小说文件夹 NOVEL_DIR 下的 .txt/.md，填入 g_sd_books */
static void novel_scan_sd(void)
{
    g_sd_count = 0;
    /* 首次使用时从 PSRAM 分配书单（≈14KB），省内部 DRAM */
    if (!g_sd_books) {
        g_sd_books = heap_caps_malloc(NOVEL_SD_MAX * sizeof(novel_sd_book_t),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!g_sd_books) {
            ESP_LOGE("NOVEL", "PSRAM alloc failed for SD book list");
            return;
        }
    }
    if (!sd_card_is_mounted()) {
        ESP_LOGI("NOVEL", "SD not mounted, try mount...");
        (void)sd_card_mount(true);
    }
    ESP_LOGI("NOVEL", "scan %s, mounted=%d", NOVEL_DIR, sd_card_is_mounted());
    DIR *d = opendir(NOVEL_DIR);
    if (!d) {
        ESP_LOGW("NOVEL", "opendir failed: %s missing or SD not mounted", NOVEL_DIR);
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (g_sd_count >= NOVEL_SD_MAX) break;
        const char *nm = e->d_name;
        size_t L = strlen(nm);
        if (L < 4) continue;
        bool is_txt = (L >= 5 && strcasecmp(nm + L - 4, ".txt") == 0);
        bool is_md  = (L >= 4 && strcasecmp(nm + L - 3, ".md") == 0);
        if (!is_txt && !is_md) continue;
        novel_sd_book_t *b = &g_sd_books[g_sd_count];
        size_t ext = is_txt ? 4 : 3;
        size_t tl = L - ext;
        if (tl >= sizeof(b->title)) tl = sizeof(b->title) - 1;
        memcpy(b->title, nm, tl);
        b->title[tl] = '\0';
        snprintf(b->path, sizeof(b->path), "%s/%s", NOVEL_DIR, nm);
        b->fp = NULL; b->page_off = NULL; b->pages = 0;
        ESP_LOGI("NOVEL", "  + %s", b->title);
        g_sd_count++;
    }
    closedir(d);
    ESP_LOGI("NOVEL", "total %d book(s)", g_sd_count);
}

/* 进入小说界面时刷新书单（每次都扫，处理 SD 卡刚挂载 / 新增书） */
static void novel_refresh_list(void)
{
    if (!g_novel_list) return;
    novel_scan_sd();
    int total = NOVEL_BOOK_COUNT + g_sd_count;
    int pool  = NOVEL_BOOK_COUNT + NOVEL_SD_MAX;
    for (int i = 0; i < pool; i++) {
        lv_obj_t *row = g_novel_rows[i];
        if (!row) continue;
        if (i < total) {
            const char *t = (i < NOVEL_BOOK_COUNT) ? g_novel_books[i].title
                                                  : g_sd_books[i - NOVEL_BOOK_COUNT].title;
            lv_label_set_text(g_novel_row_name[i], t);
            lv_obj_set_user_data(row, (void *)(intptr_t)i);
            lv_obj_clear_flag(row, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        }
    }
    lv_obj_scroll_to_y(g_novel_list, 0, LV_ANIM_OFF);
}

/* 精确分页：用 LVGL 真实排版行数，从当前位置动态累积文本到铺满一屏再停。
 * 换行多会自动借后续内容铺满；密文本超屏会回退到上一个换行处，绝不裁切/吞字。 */
#define NOVEL_LINE_W       208   /* 每行宽度阈值(px)：216宽/16px中文，每行≤13字，确定性分页用 */
static char   s_rd_buf[2048];
static char   s_rd_disp[2048];  /* 显示文本（压缩空行后） */
static long   s_rd_posmap[2048];
static long   g_rd_pos  = 0;    /* 当前页首：SD=字节偏移，Flash=字符索引 */
static long   g_rd_end  = 0;    /* 当前页末（下一页首） */
static long   g_hist[64];       /* 翻页历史（支持左滑上一页） */
static int    g_hist_n  = 0;

/* 从 pos 取一段文本写入 buf（去 \r），返回写入长度；pos 更新为读取后的原始位置。
 * posmap[i] = buf[i] 对应的原始偏移，用于回退到换行处时定位页末。 */
static size_t novel_fetch_sd(char *buf, size_t cap, long *pos, long *posmap)
{
    if (!g_cur.fp) return 0;
    fseek(g_cur.fp, *pos, SEEK_SET);
    size_t w = 0;
    char tmp[256];
    while (w < cap) {
        size_t to = (cap - w < 256) ? (cap - w) : 256;
        size_t rd = fread(tmp, 1, to, g_cur.fp);
        if (rd == 0) {
            if (feof(g_cur.fp)) break;
            fclose(g_cur.fp); g_cur.fp = NULL;          /* SD 偶发错：重挂续读 */
            sd_card_unmount(); sd_card_mount(true);
            FILE *nf = fopen(g_sd_books[g_cur.sd_idx].path, "rb");
            if (!nf) break;
            g_cur.fp = nf; g_sd_books[g_cur.sd_idx].fp = nf;
            fseek(nf, *pos, SEEK_SET);
            continue;
        }
        long base = *pos;
        for (size_t i = 0; i < rd && w < cap; i++) {
            if (tmp[i] == '\r') continue;
            buf[w] = tmp[i]; posmap[w] = base + (long)i; w++;
        }
        *pos += (long)rd;
    }
    return w;
}

static size_t novel_fetch_flash(const char *text, char *buf, size_t cap, long *pos, long *posmap)
{
    size_t w = 0; size_t i = (size_t)(*pos);
    while (w < cap && text[i] != '\0') {
        buf[w] = text[i]; posmap[w] = (long)i; w++; i++;
    }
    *pos = (long)i;
    return w;
}

/* 字体子集大概率缺这些标点，渲染前换成字体里有的近似字符，避免显示成占位符(tofu) */
static uint32_t novel_fix_cp(uint32_t cp)
{
    switch (cp) {
        case 0x201C: case 0x201D: return '"';   /* “ ” 弯双引号 */
        case 0x2018: case 0x2019: return '\'';  /* ‘ ’ 弯单引号 */
        case 0x2014: case 0x2013: return '-';   /* — – 破折号/连字符 */
        case 0xFF5E: return '~';                /* ～ 全角波浪号 */
        default: return cp;
    }
}

/* 用真实字体测量：每行高 = 字体 line_height + 行距(2)，可用高度来自阅读器尺寸。
 * 这样每页行数随真实字号自适应，物理屏能显示几行就分几行，绝不被裁。 */
static int novel_lines_per_page(void)
{
    if (!g_novel_reader || !g_novel_label) return 13;
    int lh    = (int)lv_font_cn_16.line_height + 2;          /* 行距与创建时 line_space=2 一致 */
    int avail = lv_obj_get_height(g_novel_reader) - 8 - 28;  /* 顶偏移8 + 底页码区留白 */
    int n = avail / lh;
    return (n < 1) ? 1 : n;
}

static void novel_show_page(int page)
{
    (void)page;   /* 实际基于 g_rd_pos 流式翻页 */
    if (!g_novel_label) return;
    if (g_cur_pages <= 0) g_cur_pages = g_cur.pages;

    int lines_per_page = novel_lines_per_page();
    int label_w = lv_obj_get_width(g_novel_label);
    if (label_w < 1) label_w = LCD_W - 24;

    /* 1) 读一段原始文本（去 \r）到 s_rd_buf，posmap 记录每个字符的原始偏移 */
    long pos = g_rd_pos;
    size_t got = g_cur.is_sd
        ? novel_fetch_sd(s_rd_buf, sizeof(s_rd_buf) - 1, &pos, s_rd_posmap)
        : novel_fetch_flash(g_cur.flash_text, s_rd_buf, sizeof(s_rd_buf) - 1, &pos, s_rd_posmap);
    s_rd_buf[got] = '\0';

    /* 2) 按真实字形宽度累计 lines_per_page 行（压缩连续空行），找本页结束位置 */
    size_t end = got;
    int line = 0, wsum = 0, prev_nl = 0;
    size_t i = 0;
    while (i < got) {
        unsigned char c0 = (unsigned char)s_rd_buf[i];
        if (c0 == '\n') {
            if (prev_nl) { i++; continue; }          /* 压缩连续空行 */
            line++; wsum = 0; prev_nl = 1; i++;
            if (line >= lines_per_page) { end = i; break; }   /* 含此 \n */
            continue;
        }
        prev_nl = 0;
        /* UTF-8 解码 + 真实字形宽度（与 LVGL LONG_WRAP 一致，杜绝超屏/吞字/跳页） */
        uint32_t cp = c0; int clen = 1;
        if (c0 >= 0x80) {
            if ((c0 & 0xE0) == 0xC0)      { cp = ((c0 & 0x1F) << 6)  | (s_rd_buf[i+1] & 0x3F); clen = 2; }
            else if ((c0 & 0xF0) == 0xE0) { cp = ((c0 & 0x0F) << 12) | ((s_rd_buf[i+1] & 0x3F) << 6)  | (s_rd_buf[i+2] & 0x3F); clen = 3; }
            else if ((c0 & 0xF8) == 0xF0) { cp = ((c0 & 0x07) << 18) | ((s_rd_buf[i+1] & 0x3F) << 12) | ((s_rd_buf[i+2] & 0x3F) << 6) | (s_rd_buf[i+3] & 0x3F); clen = 4; }
        }
        int cw = lv_font_get_glyph_width(&lv_font_cn_16, cp, 0);
        if (cw <= 0) cw = 8;
        if (wsum + cw > label_w) {                   /* 软换行 */
            line++; wsum = cw;
            if (line >= lines_per_page) { end = i; break; }  /* 本字作下页首 */
        } else {
            wsum += cw;
        }
        i += clen;
    }

    /* 3) 按字符解码 → 把字体缺失标点替换 → 重编码到 s_rd_disp，并压缩连续空行 */
    size_t d = 0; int pnl = 0; size_t s = 0;
    while (s < end) {
        unsigned char b0 = (unsigned char)s_rd_buf[s];
        uint32_t cp = b0; int clen = 1;
        if (b0 >= 0x80) {
            if ((b0 & 0xE0) == 0xC0) {                 /* 2 字节 */
                if (s + 2 > end) { s = end; continue; }
                cp = ((b0 & 0x1F) << 6)  | (s_rd_buf[s+1] & 0x3F); clen = 2;
            } else if ((b0 & 0xF0) == 0xE0) {          /* 3 字节 */
                if (s + 3 > end) { s = end; continue; }
                cp = ((b0 & 0x0F) << 12) | ((s_rd_buf[s+1] & 0x3F) << 6)  | (s_rd_buf[s+2] & 0x3F); clen = 3;
            } else if ((b0 & 0xF8) == 0xF0) {          /* 4 字节 */
                if (s + 4 > end) { s = end; continue; }
                cp = ((b0 & 0x07) << 18) | ((s_rd_buf[s+1] & 0x3F) << 12) | ((s_rd_buf[s+2] & 0x3F) << 6) | (s_rd_buf[s+3] & 0x3F); clen = 4;
            } else { s += 1; continue; }              /* 非法续字节，跳过 */
        }
        if (cp == '\n') {
            if (pnl) { s += clen; continue; }         /* 压缩连续空行 */
            pnl = 1;
            s_rd_disp[d++] = '\n';
            s += clen;
            continue;
        }
        pnl = 0;
        cp = novel_fix_cp(cp);                        /* 字体缺失标点 → 字体里有的字符 */
        if (cp < 0x80) s_rd_disp[d++] = (char)cp;
        else if (cp < 0x800)   { s_rd_disp[d++] = (char)(0xC0 | (cp >> 6));      s_rd_disp[d++] = (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { s_rd_disp[d++] = (char)(0xE0 | (cp >> 12));     s_rd_disp[d++] = (char)(0x80 | ((cp >> 6) & 0x3F)); s_rd_disp[d++] = (char)(0x80 | (cp & 0x3F)); }
        else                   { s_rd_disp[d++] = (char)(0xF0 | (cp >> 18));     s_rd_disp[d++] = (char)(0x80 | ((cp >> 12) & 0x3F)); s_rd_disp[d++] = (char)(0x80 | ((cp >> 6) & 0x3F)); s_rd_disp[d++] = (char)(0x80 | (cp & 0x3F)); }
        s += clen;
    }
    s_rd_disp[d] = '\0';

    /* 4) 下一页首：用 posmap 把显示位置映射回原始文件偏移（含 \r） */
    g_rd_end = (end > 0) ? (s_rd_posmap[end - 1] + 1) : g_rd_pos;

    if (g_hist_n == 0 || g_hist[g_hist_n - 1] != g_rd_pos) {   /* 记录翻页历史 */
        if (g_hist_n < 64) g_hist[g_hist_n++] = g_rd_pos;
    }

    lv_label_set_text(g_novel_label, s_rd_disp);

    int pno = 1;
    if (g_cur.is_sd && g_cur.page_off) {
        for (int k = 0; k < g_cur.pages; k++) {
            if (g_cur.page_off[k] <= g_rd_end) pno = k + 1; else break;
        }
    } else {
        size_t total = strlen(g_cur.flash_text);
        if (total > 0) pno = (int)((double)g_rd_end / total * g_cur.pages) + 1;
    }
    if (g_novel_page_lb) {
        lv_label_set_text_fmt(g_novel_page_lb, "%d / %d", pno, g_cur_pages);
    }
}

/* 手动滑动翻页（不依赖 LVGL 手势识别，更稳）：
 * 按下时记起点，松开时按水平位移判断：左滑下一页，右滑上一页 */
static int32_t g_swipe_x0 = 0;
static int32_t g_swipe_y0 = 0;

static void novel_press_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_event_get_indev(e);
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    g_swipe_x0 = p.x;
    g_swipe_y0 = p.y;
}

static void novel_release_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_event_get_indev(e);
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    int32_t dx  = p.x - g_swipe_x0;
    int32_t dy  = p.y - g_swipe_y0;
    int32_t adx = dx < 0 ? -dx : dx;
    int32_t ady = dy < 0 ? -dy : dy;
    if (adx > 30 && adx > ady * 2) {          // 明显水平滑动才算翻页
        if (dx < 0) {                          // 左滑：下一页
            g_rd_pos = g_rd_end;
            novel_show_page(0);
        } else {                               // 右滑：上一页
            if (g_hist_n >= 2) { g_hist_n--; g_rd_pos = g_hist[g_hist_n - 1]; novel_show_page(0); }
        }
    }
}

/* 点书名 -> 进入阅读器 */
static void novel_book_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < NOVEL_BOOK_COUNT) {
        g_cur.is_sd      = false;
        g_cur.flash_text = g_novel_books[idx].text;
        g_cur.pages      = novel_page_count(g_cur.flash_text);
        lv_label_set_text(g_novel_title, g_novel_books[idx].title);
    } else {
        int j = idx - NOVEL_BOOK_COUNT;
        if (j < 0 || j >= g_sd_count) return;
        if (!novel_sd_open(j)) return;           /* 打开/建表失败 */
        g_cur.is_sd    = true;
        g_cur.sd_idx   = j;
        g_cur.fp       = g_sd_books[j].fp;
        g_cur.page_off = g_sd_books[j].page_off;
        g_cur.pages    = g_sd_books[j].pages;
        lv_label_set_text(g_novel_title, g_sd_books[j].title);
    }
    g_cur_book  = idx;
    g_cur_page  = 0;
    g_cur_pages = g_cur.pages;
    { int _lpp = novel_lines_per_page(); if (_lpp > 0 && _lpp < NOVEL_LINES_PER_PAGE) g_cur_pages = (g_cur_pages * NOVEL_LINES_PER_PAGE) / _lpp; }
    g_rd_pos    = 0;            /* 进入新书，从开头流式分页 */
    g_hist_n    = 0;
    g_novel_in_reader = true;
    lv_obj_add_flag(g_novel_list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_novel_reader, LV_OBJ_FLAG_HIDDEN);
    novel_show_page(0);
}

/* 顶栏返回：阅读中 -> 回书单；书单中 -> 回主界面 */
static void novel_top_back_cb(lv_event_t *e)
{
    if (g_novel_in_reader) {
        g_novel_in_reader = false;
        if (g_cur.is_sd && g_cur.sd_idx >= 0 && g_cur.sd_idx < g_sd_count) {
            FILE *fp = g_sd_books[g_cur.sd_idx].fp;   /* 关闭当前书流，释放句柄（页表保留） */
            if (fp) { fclose(fp); g_sd_books[g_cur.sd_idx].fp = NULL; }
        }
        g_cur.is_sd = false; g_cur.fp = NULL; g_cur.page_off = NULL;
        lv_label_set_text(g_novel_title, "小说");
        lv_obj_clear_flag(g_novel_list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_novel_reader, LV_OBJ_FLAG_HIDDEN);
    } else {
        go_home_cb(e);
    }
}

static void build_novel_screen(lv_obj_t *scr)
{
    /* 状态栏由 lvgl_ui_bootstrap 在 lv_layer_top() 上统一创建 */

    /* 顶栏：返回 + 标题 */
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_set_size(bar, LCD_W, 40);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, 0, 22);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x16161F), 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_border_opa(bar, LV_OPA_TRANSP, 0);
    /* 返回栏是纯展示条，关掉滚动（否则 lv_obj_create 默认带 SCROLLABLE，
     * 整条栏会被手指拖动上下滑，既无作用又空耗 LVGL 滚动引擎） */
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(bar, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(bar, 8, 0);
    lv_obj_set_style_pad_column(bar, 8, 0);
    lv_obj_t *bk = lv_button_create(bar);
    lv_obj_set_size(bk, 80, 32);
    lv_obj_t *bkl = lv_label_create(bk);
    lv_label_set_text(bkl, "< 返回");
    lv_obj_set_style_text_font(bkl, &lv_font_cn_16, 0);
    lv_obj_center(bkl);
    lv_obj_add_event_cb(bk, novel_top_back_cb, LV_EVENT_CLICKED, NULL);
    g_novel_title = lv_label_create(bar);
    lv_label_set_text(g_novel_title, "小说");
    lv_obj_set_style_text_font(g_novel_title, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_novel_title, lv_color_white(), 0);
    lv_obj_set_style_pad_left(g_novel_title, 10, 0);

    /* 书单（可滚动列表） */
    g_novel_list = lv_obj_create(scr);
    lv_obj_set_size(g_novel_list, LCD_W, LCD_H - 62);
    lv_obj_align(g_novel_list, LV_ALIGN_TOP_LEFT, 0, 62);
    lv_obj_set_style_bg_color(g_novel_list, lv_color_hex(0x101018), 0);
    lv_obj_set_style_radius(g_novel_list, 0, 0);
    lv_obj_set_style_border_opa(g_novel_list, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(g_novel_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(g_novel_list, 6, 0);
    lv_obj_set_style_pad_row(g_novel_list, 8, 0);
    lv_obj_set_scroll_dir(g_novel_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_novel_list, LV_SCROLLBAR_MODE_AUTO);
    /* 书单行池：内置书 + SD 书上限；标题/可见性由 novel_refresh_list 填充 */
    int pool = NOVEL_BOOK_COUNT + NOVEL_SD_MAX;
    for (int i = 0; i < pool; i++) {
        lv_obj_t *row = lv_button_create(g_novel_list);
        lv_obj_set_width(row, lv_pct(100));
        lv_obj_set_height(row, 46);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x23232F), 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_border_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);   // 行不可单独滚动
        lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);
        lv_obj_t *nm = lv_label_create(row);
        lv_label_set_text(nm, "");
        lv_obj_set_style_text_font(nm, &lv_font_cn_16, 0);
        lv_obj_set_style_text_color(nm, lv_color_white(), 0);
        lv_obj_center(nm);
        lv_obj_clear_flag(nm, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, novel_book_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        g_novel_rows[i] = row;
        g_novel_row_name[i] = nm;
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);   /* 进入时由 novel_refresh_list 填充 */
    }

    /* 阅读器（初始隐藏） */
    g_novel_reader = lv_obj_create(scr);
    lv_obj_set_size(g_novel_reader, LCD_W, LCD_H - 62);
    lv_obj_align(g_novel_reader, LV_ALIGN_TOP_LEFT, 0, 62);
    lv_obj_set_style_bg_color(g_novel_reader, lv_color_hex(0x101018), 0);
    lv_obj_set_style_radius(g_novel_reader, 0, 0);
    lv_obj_set_style_border_opa(g_novel_reader, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(g_novel_reader, LV_OBJ_FLAG_SCROLLABLE);   // 不可滚动，拖动才算翻页手势
    lv_obj_set_scrollbar_mode(g_novel_reader, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(g_novel_reader, LV_OBJ_FLAG_CLICKABLE);       // 可点击，手势事件才会派发到阅读器
    lv_obj_add_flag(g_novel_reader, LV_OBJ_FLAG_HIDDEN);

    /* 正文：取消翻页按钮后占满阅读区，不再被遮挡 */
    g_novel_label = lv_label_create(g_novel_reader);
    lv_obj_clear_flag(g_novel_label, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g_novel_label, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_text_font(g_novel_label, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_novel_label, lv_color_hex(0xDDDDDD), 0);
    lv_obj_set_style_text_line_space(g_novel_label, 2, 0);
    lv_label_set_long_mode(g_novel_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_novel_label, LCD_W - 24);          // 宽度固定，高度自适应内容
    lv_obj_set_height(g_novel_label, LV_SIZE_CONTENT);    // 避免末行被固定高度裁掉
    lv_obj_align(g_novel_label, LV_ALIGN_TOP_LEFT, 12, 8);

    /* 页码（底部居中；翻页靠滑动：左滑下一页 / 右滑上一页） */
    g_novel_page_lb = lv_label_create(g_novel_reader);
    lv_obj_set_style_text_font(g_novel_page_lb, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_novel_page_lb, lv_color_hex(0x888888), 0);
    lv_obj_align(g_novel_page_lb, LV_ALIGN_BOTTOM_MID, 0, -6);

    /* 滑动翻页（手动计算，左滑下一页 / 右滑上一页；只在阅读器上，书单不受影响） */
    lv_obj_add_event_cb(g_novel_reader, novel_press_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_novel_reader, novel_release_cb, LV_EVENT_RELEASED, NULL);
}

static void lvgl_touch_setup(void)
{
    if (ft6336_init() == ESP_OK) {
        lv_indev_t *indev = lv_indev_create();
        lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(indev, touch_read_cb);
        ESP_LOGI("TOUCH", "FT6336 indev registered");
    } else {
        ESP_LOGE("TOUCH", "FT6336 init failed");
    }
}

/* 主界面 + 触摸红点 + 进入主界面 */
static void lvgl_home_setup(void)
{
    /* 仅构建主界面；其它 App 屏幕首次点击时再懒加载，避免启动时一次性创建
     * 大量对象导致 lvgl 任务卡 >5s 触发看门狗 */
    build_home();

    /* 触摸红点放在最顶层 layer 上，任何界面都可见且始终在最前 */
    lv_obj_t *top_layer = lv_layer_top();
    /* 关键：让顶层 layer 本身不拦截触摸，否则它会盖在所有界面之上吞掉点击 */
    lv_obj_clear_flag(top_layer, LV_OBJ_FLAG_CLICKABLE);
    g_red_dot = lv_obj_create(top_layer);
    lv_obj_remove_style_all(g_red_dot);
    lv_obj_set_size(g_red_dot, 18, 18);
    lv_obj_set_style_bg_color(g_red_dot, lv_color_hex(0xFF0000), 0);
    lv_obj_set_style_bg_opa(g_red_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_red_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_flag(g_red_dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_red_dot, LV_OBJ_FLAG_CLICKABLE);   // 关键：不拦截触摸事件

    /* 启动后进入主界面 */
    lv_screen_load(g_home);
}

/* ---------------- 诊断用：FPS 显示 ----------------
 * 在顶层 layer 放一个 FPS 标签，统计每秒 lv_timer_handler() 的执行次数。
 * 与触摸红点同样处理：不拦截触摸，任何界面上都可见。确认问题后可整段删除。
 * -------------------------------------------------- */
static lv_obj_t *g_fps_label   = NULL;
static uint32_t  g_fps_frames  = 0;
static uint32_t  g_fps_last_ms = 0;
static uint32_t  s_fps_value   = 0;   /* 供系统诊断页显示 */

static void lvgl_fps_setup(void)
{
    g_fps_label = lv_label_create(lv_layer_top());
    lv_obj_set_style_text_font(g_fps_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_fps_label, lv_color_hex(0x00FF00), 0);
    lv_obj_set_style_bg_color(g_fps_label, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_fps_label, LV_OPA_60, 0);
    lv_obj_set_style_pad_all(g_fps_label, 2, 0);
    lv_label_set_text(g_fps_label, "-- fps");
    /* 放右下角，避开状态栏与各屏标题栏；不拦截触摸，避免吞掉点击 */
    lv_obj_align(g_fps_label, LV_ALIGN_BOTTOM_RIGHT, -2, -2);
    lv_obj_clear_flag(g_fps_label, LV_OBJ_FLAG_CLICKABLE);
}

/* 每秒读 g_flush_cnt 差值, 显示真实刷屏 FPS(不是主循环圈数)。
 * g_flush_cnt 由 lvgl_port.c 的 disp_flush_cb 每次 DMA 完成时 ++,
 * 静止时几乎不增加(没脏区), 滑动时持续增加 → 真实反映屏幕刷新率。 */
extern uint32_t g_flush_cnt;   /* lvgl_port.c 全局 */

static void ui_fps_update(void)
{
    if (!g_fps_label) return;

    uint32_t now = lv_tick_get();
    uint32_t dt  = now - g_fps_last_ms;
    if (dt < 1000) return;

    /* 读 g_flush_cnt 差值 = 这一秒内的真实刷屏次数 */
    uint32_t cur  = g_flush_cnt;
    uint32_t diff = cur - g_fps_frames;   /* g_fps_frames 复用作"上次计数" */
    uint32_t fps  = (uint32_t)((uint64_t)diff * 1000U / dt);
    s_fps_value = fps;
    lv_label_set_text_fmt(g_fps_label, "%u fps", (unsigned)fps);
    g_fps_frames  = cur;   /* 保存当前计数, 下次差值用 */
    g_fps_last_ms = now;
}

static void ui_alarm_popup_create(void);  /* 前置声明：定义在文件后部 */

/* LVGL 启动初始化：端口、背光、触摸、WiFi、天气后台任务、主界面与触摸红点 */
static void lvgl_ui_bootstrap(void)
{
    lvgl_port_init();                       /* LVGL 显示端口 */
    backlight_init();                       /* 背光 PWM */
    backlight_set(g_brightness);            /* 默认全亮 */
    s_last_touch_ms = lv_tick_get();        /* 开机后重新计空闲时间 */
    lvgl_touch_setup();                     /* 触摸输入 */
    weather_init();                         /* 天气后台任务：栈用 PSRAM，不占内部 RAM，避免和 draw_buf 互挤 */
    pc_mon_init();                          /* 电脑监控后台任务 */
    /* 闹钟：从 NVS 载入上次设置。必须排在 wifi_scan_init() 之后，
     * 因为 nvs_flash_init() 是由它内部完成的 */
    alarm_init();
    /* BLE 默认不初始化：进入蓝牙 App 或设置页开关打开时才 ble_scan_init() */
    lvgl_home_setup();                      /* 主界面 + 触摸红点 */
    make_status_bar(lv_layer_top());        /* 状态栏统一挂在顶层 layer，不随任何 screen 滚动/切换 */
    lvgl_fps_setup();                       /* 诊断：FPS 显示 */
    ui_alarm_popup_create();                /* 闹钟弹窗（挂在顶层 layer） */
    build_ai_key_panel();                   /* AI Key 浮层（全局顶层，设置页入口） */
}

/* 周期刷新天气：只有当前正停留在天气界面才发请求，
 * 在其它界面（主界面、监控、小说…）一个请求都不发，避免白白联网。 */
static void ui_weather_periodic(void)
{
    if (g_wifi_state == WIFI_STA_CONNECTED && s_prev_wifi_state != WIFI_STA_CONNECTED) {
        /* 刚连上：只重置时间戳，真正的请求交给「进入天气界面」触发，
         * 避免用户其实不在看天气时白拉一次 */
        s_last_wx_req_ms = lv_tick_get();
    }
    s_prev_wifi_state = g_wifi_state;

    /* 不在天气界面：直接跳过，不做任何网络请求 */
    if (!g_weather_screen || lv_screen_active() != g_weather_screen) return;

    ui_weather_refresh_if_needed(false);
}

/* Clock 屏：连上网自动校时后显示本地时间（每秒刷新一次） */
static void ui_clock_refresh(void)
{
    static uint64_t s_clock_ms = 0;
    uint64_t now_ms = esp_timer_get_time() / 1000;
    if (!g_clock_screen || !g_clock_time) return;
    if (now_ms - s_clock_ms < 1000) return;
    s_clock_ms = now_ms;

    struct tm tm;
    if (time_sync_localtime(&tm)) {
        char buf[48];
        strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
        lv_label_set_text(g_clock_time, buf);

        /* 日期中文化：strftime 的 %a/%b 只输出英文缩写（如 "Sat Sep 12 2026"），
         * newlib 也没有可用的中文 locale，所以这里手动拼装成
         * "2026年9月12日 星期六" 这种格式。 */
        static const char *wd_cn[] = {"星期日", "星期一", "星期二", "星期三",
                                      "星期四", "星期五", "星期六"};
        int wd = tm.tm_wday;                 /* tm_wday: 0=周日 .. 6=周六 */
        if (wd < 0) wd = 0;
        if (wd > 6) wd = 6;
        snprintf(buf, sizeof(buf), "%d年%d月%d日 %s",
                 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, wd_cn[wd]);
        lv_label_set_text(g_clock_date, buf);
    } else {
        lv_label_set_text(g_clock_time, "--:--:--");
        lv_label_set_text(g_clock_date, "正在同步时间...");
    }
}

/* 点「停止」：关掉弹窗，并通知 alarm 模块本次已处理，本分钟不再重复弹 */
static void alarm_stop_cb(lv_event_t *e)
{
    (void)e;
    alarm_dismiss();
    if (g_alarm_popup) lv_obj_add_flag(g_alarm_popup, LV_OBJ_FLAG_HIDDEN);
}

/* 闹钟弹窗：挂在 lv_layer_top() 上，所以无论当前停在哪个界面都能盖在最前面。
 * 顶层 layer 本身已在 lvgl_home_setup() 里清掉 CLICKABLE（否则会吞掉所有点击），
 * 但弹窗自己是可点击的，显示时会拦住背后界面的操作——这正是模态想要的效果。
 *
 * 布局（box 240×150）：
 *   ┌────────────────────┐
 *   │      闹钟 N         ← 标题 16pt（上方 ~12..30）
 *   │      07:30          ← 时间 24pt（中段 ~53..77）
 *   │                      ← 留 ~27px 间距，确保按钮不挡时间
 *   │      [ 停止 ]        ← 按钮 100×34（底部 ~104..138）
 *   └────────────────────┘
 */
static lv_obj_t *g_alarm_popup_title = NULL;   /* 标题 label：触发时设为「闹钟 N」 */

static void ui_alarm_popup_create(void)
{
    g_alarm_popup = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(g_alarm_popup);
    lv_obj_set_size(g_alarm_popup, LCD_W, LCD_H);
    lv_obj_align(g_alarm_popup, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(g_alarm_popup, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_alarm_popup, LV_OPA_70, 0);
    lv_obj_add_flag(g_alarm_popup, LV_OBJ_FLAG_HIDDEN);

    g_alarm_popup_box = lv_obj_create(g_alarm_popup);
    lv_obj_set_size(g_alarm_popup_box, 240, 150);
    lv_obj_align(g_alarm_popup_box, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(g_alarm_popup_box, lv_color_hex(0x1A1A24), 0);
    lv_obj_set_style_bg_opa(g_alarm_popup_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_alarm_popup_box, 12, 0);
    lv_obj_set_style_border_width(g_alarm_popup_box, 3, 0);
    lv_obj_set_style_border_color(g_alarm_popup_box, lv_color_hex(0xE08A2B), 0);
    lv_obj_clear_flag(g_alarm_popup_box, LV_OBJ_FLAG_SCROLLABLE);

    g_alarm_popup_title = lv_label_create(g_alarm_popup_box);
    lv_label_set_text(g_alarm_popup_title, "闹钟");
    lv_obj_set_style_text_font(g_alarm_popup_title, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_alarm_popup_title, lv_color_hex(0xE08A2B), 0);
    lv_obj_align(g_alarm_popup_title, LV_ALIGN_TOP_MID, 0, 10);

    g_alarm_popup_msg = lv_label_create(g_alarm_popup_box);
    lv_label_set_text(g_alarm_popup_msg, "--:--");
    lv_obj_set_style_text_font(g_alarm_popup_msg, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(g_alarm_popup_msg, lv_color_white(), 0);
    /* 时间 label 居中略偏上（-10），下方留出空间放按钮，不再被按钮挡住 */
    lv_obj_align(g_alarm_popup_msg, LV_ALIGN_CENTER, 0, -10);

    lv_obj_t *btn = lv_button_create(g_alarm_popup_box);
    lv_obj_set_size(btn, 100, 34);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x2E7DE0), 0);
    lv_obj_t *bl = lv_label_create(btn);
    lv_label_set_text(bl, "停止");
    lv_obj_set_style_text_font(bl, &lv_font_cn_16, 0);
    lv_obj_center(bl);
    lv_obj_add_event_cb(btn, alarm_stop_cb, LV_EVENT_CLICKED, NULL);
}

/* 闹钟检查：每秒一次，到点弹窗；弹窗可见时闪烁边框吸引注意
 * （板上没有蜂鸣器，只能做视觉提醒） */
static void ui_alarm_refresh(void)
{
    static uint64_t s_ms = 0;
    static bool     s_blink = false;
    uint64_t now_ms = esp_timer_get_time() / 1000;
    if (now_ms - s_ms < 1000) return;
    s_ms = now_ms;

    struct tm tm;
    if (!time_sync_localtime(&tm)) return;   /* 还没校时，无法判断是否到点 */

    int idx = -1;
    if (alarm_poll(&tm, &idx)) {
        const alarm_conf_t *a = alarm_get(idx);
        char tbuf[8];   /* "07:30" + NUL */
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", a->hour, a->minute);
        if (g_alarm_popup_msg) lv_label_set_text(g_alarm_popup_msg, tbuf);
        if (g_alarm_popup_title) {
            char nbuf[24];   /* gcc 按 int 最坏情况算：%d 11B + 前缀 7B + NUL = 19B */
            snprintf(nbuf, sizeof(nbuf), "闹钟 %d", idx + 1);
            lv_label_set_text(g_alarm_popup_title, nbuf);
        }
        if (g_alarm_popup) {
            lv_obj_clear_flag(g_alarm_popup, LV_OBJ_FLAG_HIDDEN);
            screen_wake();   /* 闹钟触发时自动点亮，否则看不见弹窗 */
        }
    }

    /* 弹窗可见时每秒切换一次边框颜色，形成闪烁 */
    if (g_alarm_popup && !lv_obj_has_flag(g_alarm_popup, LV_OBJ_FLAG_HIDDEN)) {
        s_blink = !s_blink;
        if (g_alarm_popup_box) {
            lv_obj_set_style_border_color(g_alarm_popup_box,
                s_blink ? lv_color_hex(0xE0453B) : lv_color_hex(0x2A2A38), 0);
        }
    }
}

/* 状态栏时钟：所有界面复用的状态栏时间，统一每秒刷新 */
static void ui_status_clocks_refresh(void)
{
    static uint64_t s_status_ms = 0;
    uint64_t now_ms = esp_timer_get_time() / 1000;
    if (now_ms - s_status_ms < 1000) return;
    s_status_ms = now_ms;

    struct tm tm;
    if (time_sync_localtime(&tm)) {
        char buf[16];
        strftime(buf, sizeof(buf), "%H:%M", &tm);
        for (int i = 0; i < g_status_clock_cnt; i++) {
            lv_label_set_text(g_status_clocks[i], buf);
        }
    }
}

/* Weather 屏：数据有变化才刷新界面 */
static void ui_weather_screen_refresh(void)
{
    lv_obj_t *active = lv_screen_active();
    if (!g_weather_screen || active != g_weather_screen || !g_wx_temp) return;

    /* 「X 秒前更新」需要每秒重绘，但下面的 changed 只在数据/状态变化时为真，
     * 时间流逝不在其中，label 会永远停在 0。这里用独立每秒 tick 只更新这一行，
     * 不触发整屏重绘；仅在正常数据态(valid 且非 fetching)下接管，避免覆盖
     * 「更新中...」「获取失败」等临时文案。 */
    {
        static uint64_t s_ago_ms = 0;
        uint64_t now_ms = esp_timer_get_time() / 1000;
        if (g_weather.valid && !g_weather.fetching && now_ms - s_ago_ms >= 1000) {
            s_ago_ms = now_ms;
            int64_t diff_ms = (int64_t)now_ms - g_weather.updated_ms;  /* 两侧同符号，防时间回拨溢出 */
            int ago_s = (int)(diff_ms / 1000);
            if (ago_s < 0) ago_s = 0;
            char b[24];
            snprintf(b, sizeof(b), "%d 秒前更新", ago_s);
            lv_label_set_text(g_wx_updated, b);
        }
    }

    bool changed = (g_weather.version != s_wx_shown_ver) ||
                   (g_weather.fetching != s_wx_fetching) ||
                   s_wx_need_redraw ||
                   (g_wifi_state != s_wx_wifi_state);
    if (!changed) return;

    s_wx_need_redraw = false;
    s_wx_shown_ver = g_weather.version;
    s_wx_fetching  = g_weather.fetching;
    s_wx_wifi_state = g_wifi_state;

    if (g_wifi_state != WIFI_STA_CONNECTED) {
        lv_label_set_text(g_wx_city, "--");
        lv_label_set_text(g_wx_temp, "--.- °C");
        lv_label_set_text(g_wx_extra, "WiFi 未连接");
        lv_label_set_text(g_wx_air, "请先连接 WiFi 后点刷新");
        lv_label_set_text(g_wx_updated, "");
        return;
    }
    char buf[96];
    if (g_weather.fetching) {
        lv_label_set_text(g_wx_updated, "更新中...");
    } else if (g_weather.valid) {
        lv_label_set_text(g_wx_city, g_weather.city);
        /* 温度 + 天气合并一行 */
        snprintf(buf, sizeof(buf), "%.1f °C  %s", g_weather.temp, g_weather.desc);
        lv_label_set_text(g_wx_temp, buf);
        /* 今日温区 + 风向风力 */
        if (g_weather.high[0] && g_weather.low[0])
            snprintf(buf, sizeof(buf), "今日 %s~%s °C  %s%s",
                     g_weather.low, g_weather.high, g_weather.wind_dir, g_weather.wind_level);
        else
            snprintf(buf, sizeof(buf), "%s%s", g_weather.wind_dir, g_weather.wind_level);
        lv_label_set_text(g_wx_extra, buf);
        /* 湿度 + 空气质量 */
        if (g_weather.pm25 >= 0)
            snprintf(buf, sizeof(buf), "湿度 %d%%  空气%s  PM2.5 %d",
                     g_weather.humidity, g_weather.air_quality, g_weather.pm25);
        else
            snprintf(buf, sizeof(buf), "湿度 %d%%  空气%s",
                     g_weather.humidity, g_weather.air_quality);
        lv_label_set_text(g_wx_air, buf);
        int ago_s = (int)((esp_timer_get_time() / 1000 - g_weather.updated_ms) / 1000);
        if (ago_s < 0) ago_s = 0;
        snprintf(buf, sizeof(buf), "%d 秒前更新", ago_s);
        lv_label_set_text(g_wx_updated, buf);
    } else if (g_weather.error) {
        lv_label_set_text(g_wx_temp, "获取失败");
        lv_label_set_text(g_wx_updated, "请检查网络");
    }
}

/* 电脑监控屏：数据有变化才刷新界面（每秒一次） */
static void ui_pcmon_screen_refresh(void)
{
    lv_obj_t *active = lv_screen_active();
    if (!g_pcmon_screen || active != g_pcmon_screen) return;

    if (g_pcmon.version == s_pcmon_shown_ver && !g_pcmon.error) return;
    s_pcmon_shown_ver = g_pcmon.version;

    char buf[64];
    for (int i = 0; i < PC_MON_MAX_SENSORS; i++) {
        if (i < g_pcmon.count) {
            const pc_sensor_t *s = &g_pcmon.sensors[i];
            if (s->unit[0])
                snprintf(buf, sizeof(buf), "%s: %s %s", s->label, s->value, s->unit);
            else
                snprintf(buf, sizeof(buf), "%s: %s", s->label, s->value);
            lv_label_set_text(g_pcmon_labels[i], buf);
        } else {
            lv_label_set_text(g_pcmon_labels[i], "");
        }
    }

    if (g_pcmon.error) {
        lv_label_set_text(g_pcmon_status, "连接失败，请检查 PC 服务端");
    } else if (g_pcmon.valid) {
        int ago_s = (int)((esp_timer_get_time() / 1000 - g_pcmon.updated_ms) / 1000);
        if (ago_s < 0) ago_s = 0;
        snprintf(buf, sizeof(buf), "已连接 · %d 秒前更新", ago_s);
        lv_label_set_text(g_pcmon_status, buf);
    } else {
        lv_label_set_text(g_pcmon_status, "等待连接...");
    }
}

/* 需要输密码：键盘按钮很多，在这里（而非输入回调里）创建并弹出面板 */
static void ui_handle_pending_password(void)
{
    if (!g_pending_pwd) return;
    g_pending_pwd = false;
    if (!g_pwd_panel) {
        build_pwd_panel(g_wifi_screen);
    }
    lv_label_set_text_fmt(g_pwd_ssid, "%s 的密码", g_pending_ssid);
    lv_textarea_set_text(g_pwd_ta, "");
    lv_keyboard_set_textarea(g_pwd_kb, g_pwd_ta);
    lv_obj_clear_flag(g_pwd_panel, LV_OBJ_FLAG_HIDDEN);
}

/* ================= 内存/App 调试打印总开关 =================
 * 默认 0 = 全部关闭(不参与编译)。改成 1 重新编译，即可开启：
 *   LVMEM/HEAP(系统堆)、APPMEM(各 App 内存增量)、lv_timer_handler 耗时。
 * 平时保持 0，避免串口刷屏与额外开销。 */
#define UI_MEM_DEBUG 0

#if UI_MEM_DEBUG
/* ---------- App 内存占用对比：进入每个 App 自动算增量 ----------
 * 进 App 前存快照，渲染稳定后(主循环延时 ~800ms)再取一次，差值即该 App 占用。 */
static int      s_appmem_pending_id = -1;   /* 待测量的 App id，<0 表示无 */
static uint32_t s_appmem_fire_ms    = 0;    /* 延时测量触发时刻 */
static int      s_appmem_p_int = 0;         /* 进入前 INT free */
static int      s_appmem_p_big = 0;         /* 进入前 INT 最大连续块 */
static int      s_appmem_p_ps  = 0;         /* 进入前 PSRAM free */
#endif /* UI_MEM_DEBUG */

/* ================= 系统信息屏 =================
 * 展示 CPU/内存/PSRAM/芯片/SDK/MAC/网络/温度/编译时间，每秒刷新。
 * 温度读取依赖 temperature_sensor 驱动组件；若该组件未加入工程
 * （main/CMakeLists 的 REQUIRES 含 temperature_sensor），头文件不在
 * 搜索路径，__has_include 为假，自动降级为“未启用”文本，不影响编译。 */
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_chip_info.h"
#include "esp_mac.h"
#include "esp_private/esp_clk.h"
#if __has_include("driver/temperature_sensor.h")
#include "driver/temperature_sensor.h"
#define SYSINFO_HAS_TEMP 1
#endif

static lv_obj_t *g_sysinfo_screen = NULL;
/* g_sysinfo_timer 已统一在文件顶部声明 */
#define SYSINFO_LABEL_COUNT 19
static lv_obj_t *g_sysinfo_labels[SYSINFO_LABEL_COUNT];
#ifdef SYSINFO_HAS_TEMP
static temperature_sensor_handle_t s_ts = NULL;
#endif

static const char *diag_reset_reason(void);   /* 定义在系统诊断页，下面共用 */

/* Flash 物理容量（KB）：优先读 Flash ID，失败再退回镜像头里的容量 */
static uint32_t sysinfo_flash_kb(void)
{
    uint32_t bytes = 0;
    if (esp_flash_get_physical_size(NULL, &bytes) != ESP_OK || bytes == 0) {
        bytes = 0;
        esp_flash_get_size(NULL, &bytes);
    }
    return bytes / 1024;
}

/* 分区大小（KB）：找不到分区时返回 0 */
static uint32_t sysinfo_partition_kb(esp_partition_type_t type,
                                     esp_partition_subtype_t subtype,
                                     const char *label)
{
    const esp_partition_t *p = esp_partition_find_first(type, subtype, label);
    return p ? (uint32_t)(p->size / 1024) : 0;
}

/* KB 转 0.1MB，避免浮点格式化 */
static uint32_t sysinfo_mb10(uint32_t kb)
{
    return (kb * 10U + 512U) / 1024U;
}

static const char *sysinfo_usb_mode(void)
{
    if (usb_ncm_is_active()) return "NCM 网络共享";
    if (usb_cdc_is_active()) return "CDC 调试串口";
    if (usb_msc_is_active()) return "模拟U盘";
    if (usb_uac_is_active()) return "USB 声卡";
    return "未启用";
}

static void sysinfo_timer_cb(lv_timer_t *t)
{
    (void)t;
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    int f  = (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    int b  = (int)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024);
    int pf = (int)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    int pt = (int)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024);
    esp_chip_info_t ci; esp_chip_info(&ci);

    uint32_t flash_kb = sysinfo_flash_kb();
    uint32_t app_kb   = sysinfo_partition_kb(ESP_PARTITION_TYPE_APP,
                                             ESP_PARTITION_SUBTYPE_APP_FACTORY, "factory");
    uint32_t data_kb  = sysinfo_partition_kb(ESP_PARTITION_TYPE_DATA,
                                             ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "storage");
    uint32_t up_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    unsigned up_min     = (unsigned)(up_s / 60);
    unsigned up_sec     = (unsigned)(up_s % 60);
    unsigned flash_mb10 = (unsigned)sysinfo_mb10(flash_kb);
    unsigned app_mb10   = (unsigned)sysinfo_mb10(app_kb);
    unsigned data_mb10  = (unsigned)sysinfo_mb10(data_kb);

    char wifi_buf[96];
    if (g_wifi_state == WIFI_STA_CONNECTED) {
        snprintf(wifi_buf, sizeof(wifi_buf), "已连接 %s", g_wifi_ip[0] ? g_wifi_ip : "(无IP)");
    } else if (g_wifi_state == WIFI_STA_CONNECTING) {
        snprintf(wifi_buf, sizeof(wifi_buf), "连接中 %s", g_wifi_ssid);
    } else if (g_wifi_state == WIFI_STA_FAILED) {
        snprintf(wifi_buf, sizeof(wifi_buf), "连接失败 %s", g_wifi_ssid);
    } else {
        snprintf(wifi_buf, sizeof(wifi_buf), "未连接");
    }

    char sd_buf[96];
    if (g_sdcard.mounted) {
        unsigned mhz10  = (unsigned)g_sdcard.freq_khz / 100;
        unsigned mbps10 = (unsigned)((uint32_t)g_sdcard.freq_khz * (uint32_t)g_sdcard.width / 800);
        snprintf(sd_buf, sizeof(sd_buf), "已挂载 %d线 %u.%uMHz 理论%u.%uMB/s",
                 g_sdcard.width, mhz10 / 10, mhz10 % 10, mbps10 / 10, mbps10 % 10);
    } else {
        snprintf(sd_buf, sizeof(sd_buf), "未挂载");
    }

    lv_label_set_text_fmt(g_sysinfo_labels[0],  "CPU 频率:    %d MHz", esp_clk_cpu_freq() / 1000000);
    lv_label_set_text_fmt(g_sysinfo_labels[1],  "芯片:        ESP32-S3 rev %d.%d  x%d",
                          ci.revision / 100, ci.revision % 100, ci.cores);
    lv_label_set_text_fmt(g_sysinfo_labels[2],  "SDK:         %s", esp_get_idf_version());
    lv_label_set_text_fmt(g_sysinfo_labels[3],  "编译:        %s %s", __DATE__, __TIME__);
    lv_label_set_text_fmt(g_sysinfo_labels[4],  "复位原因:    %s", diag_reset_reason());
    lv_label_set_text_fmt(g_sysinfo_labels[5],  "运行时间:    %u分%02u秒",
                          up_min, up_sec);
    lv_label_set_text_fmt(g_sysinfo_labels[6],  "任务数:      %u", (unsigned)uxTaskGetNumberOfTasks());
    lv_label_set_text_fmt(g_sysinfo_labels[7],  "内部 RAM:    空闲 %d KB", f);
    lv_label_set_text_fmt(g_sysinfo_labels[8],  "内部 RAM:    最大块 %d KB", b);
    lv_label_set_text_fmt(g_sysinfo_labels[9],  "PSRAM:       空闲 %d KB", pf);
    lv_label_set_text_fmt(g_sysinfo_labels[10], "PSRAM:       总量 %d KB", pt);
    lv_label_set_text_fmt(g_sysinfo_labels[11], "Flash 物理:   %u.%u MB (%u KB)",
                          flash_mb10 / 10, flash_mb10 % 10, (unsigned)flash_kb);
    lv_label_set_text_fmt(g_sysinfo_labels[12], "App 分区:     %u.%u MB (%u KB)",
                          app_mb10 / 10, app_mb10 % 10, (unsigned)app_kb);
    lv_label_set_text_fmt(g_sysinfo_labels[13], "数据分区:     %u.%u MB (%u KB)",
                          data_mb10 / 10, data_mb10 % 10, (unsigned)data_kb);
    lv_label_set_text_fmt(g_sysinfo_labels[14], "MAC:         %02X:%02X:%02X:%02X:%02X:%02X",
                          mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    lv_label_set_text_fmt(g_sysinfo_labels[15], "WiFi:        %s", wifi_buf);
    lv_label_set_text_fmt(g_sysinfo_labels[16], "USB 模式:    %s", sysinfo_usb_mode());
    lv_label_set_text_fmt(g_sysinfo_labels[17], "SD 卡:       %s", sd_buf);
#ifdef SYSINFO_HAS_TEMP
    if (s_ts) {
        float tp = 0;
        if (temperature_sensor_get_celsius(s_ts, &tp) == ESP_OK) {
            /* lv_label_set_text_fmt 底层 lv_snprintf 默认不支持 %f，
             * 故用标准库 snprintf 格式化（与天气温度同一做法），避免打印出 "f" */
            char tbuf[32];
            snprintf(tbuf, sizeof(tbuf), "芯片温度:    %.1f °C", (double)tp);
            lv_label_set_text(g_sysinfo_labels[18], tbuf);
        } else {
            lv_label_set_text(g_sysinfo_labels[18], "芯片温度:    读取失败");
        }
    } else {
        lv_label_set_text(g_sysinfo_labels[18], "芯片温度:    未启用");
    }
#else
    lv_label_set_text(g_sysinfo_labels[18], "芯片温度:    未启用(需 temperature_sensor)");
#endif
}

static void build_sysinfo_screen(lv_obj_t *scr)
{
    lv_obj_t *cont = lv_obj_create(scr);
    lv_obj_set_size(cont, LCD_W - 10, LCD_H - 86);
    lv_obj_align(cont, LV_ALIGN_TOP_MID, 0, 62);
    lv_obj_set_style_bg_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(cont, 0, 0);
    lv_obj_set_style_pad_all(cont, 6, 0);
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(cont, 8, 0);
    lv_obj_add_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(cont, LV_DIR_VER);

    for (int i = 0; i < SYSINFO_LABEL_COUNT; i++) {
        lv_obj_t *l = lv_label_create(cont);
        lv_obj_set_width(l, LCD_W - 22);
        lv_obj_set_style_text_font(l, &lv_font_cn_16, 0);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_label_set_text(l, "");
        g_sysinfo_labels[i] = l;
    }

#ifdef SYSINFO_HAS_TEMP
    temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&cfg, &s_ts) != ESP_OK) s_ts = NULL;
    if (s_ts) temperature_sensor_enable(s_ts);
#endif

    g_sysinfo_timer = lv_timer_create(sysinfo_timer_cb, 1000, NULL);
    sysinfo_timer_cb(g_sysinfo_timer);   /* 进界面立即刷一次 */
}



/* ================= 计时器（秒表 / 倒计时） ================= */
typedef enum { TM_STOP, TM_RUN, TM_PAUSE } tm_state_t;
static int        tm_mode = 0;        /* 0 秒表, 1 倒计时 */
static tm_state_t tm_state = TM_STOP;
static int64_t    tm_acc_us = 0;      /* 秒表:已计; 倒计时:剩余 */
static int64_t    tm_start_us = 0;
static int        tm_set_sec = 300;   /* 倒计时默认 5 分钟 */
static int        tm_lap = 0;
static lv_obj_t  *g_tm_disp = NULL;
static lv_obj_t  *g_tm_info = NULL;
static lv_obj_t  *g_tm_lap_box = NULL;   /* 计次列表滚动容器，固定高度，避免计次过多挤掉时间和按钮 */
static lv_obj_t  *g_tm_set_row = NULL;   /* 倒计时设定按钮行（分/秒 ±1/±10） */
static lv_obj_t  *g_tm_lap_btn = NULL;   /* 控制行的「计次」按钮，倒计时模式隐藏 */
static lv_obj_t  *g_tm_btnA_lbl = NULL;
static lv_obj_t  *g_tm_btnC_lbl = NULL;
static lv_obj_t  *g_tm_mode_btn[2] = { NULL, NULL };

static void tm_fmt(int64_t us, char *buf)
{
    if (us < 0) us = 0;
    int ms = (int)((us / 10000) % 100);
    int s  = (int)((us / 1000000) % 60);
    int m  = (int)(us / 60000000);
    snprintf(buf, 32, "%02d:%02d.%02d", m, s, ms);
}
static int64_t tm_current(void)
{
    if (tm_state != TM_RUN) return tm_acc_us;
    int64_t d = esp_timer_get_time() - tm_start_us;
    return (tm_mode == 0) ? (tm_acc_us + d) : (tm_acc_us - d);
}
static void tm_refresh(void)
{
    char buf[32];
    if (tm_mode == 1 && tm_state == TM_STOP) {
        /* 倒计时待机：显示设定值，不带百分秒，更清爽 */
        snprintf(buf, sizeof(buf), "%02d:%02d", (int)(tm_set_sec / 60), (int)(tm_set_sec % 60));
    } else {
        tm_fmt(tm_current(), buf);
    }
    lv_label_set_text(g_tm_disp, buf);
}
static void tm_adj_set(int delta)
{
    if (tm_state != TM_STOP) return;            /* 仅待机时可改设定，运行中禁止 */
    tm_set_sec += delta;
    if (tm_set_sec < 0) tm_set_sec = 0;
    if (tm_set_sec > 5999) tm_set_sec = 5999;   /* 最长 99:59 */
    tm_acc_us = (int64_t)tm_set_sec * 1000000;
    tm_refresh();
}
static void tm_apply_visibility(void)
{
    bool sw = (tm_mode == 0);
    if (sw) lv_obj_clear_flag(g_tm_lap_box, LV_OBJ_FLAG_HIDDEN);
    else    lv_obj_add_flag(g_tm_lap_box, LV_OBJ_FLAG_HIDDEN);
    if (sw) lv_obj_clear_flag(g_tm_lap_btn, LV_OBJ_FLAG_HIDDEN);
    else    lv_obj_add_flag(g_tm_lap_btn, LV_OBJ_FLAG_HIDDEN);
    bool cd_idle = (tm_mode == 1 && tm_state == TM_STOP);
    if (cd_idle) lv_obj_clear_flag(g_tm_set_row, LV_OBJ_FLAG_HIDDEN);
    else         lv_obj_add_flag(g_tm_set_row, LV_OBJ_FLAG_HIDDEN);
}
static void tm_set_cb(lv_event_t *e)
{
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    tm_adj_set(d);
}
static void tm_set_mode(int m)
{
    tm_mode = m; tm_state = TM_STOP; tm_lap = 0;
    tm_acc_us = (m == 1) ? (int64_t)tm_set_sec * 1000000 : 0;
    /* 激活的模式高亮（绿色），未激活置灰 */
    lv_obj_set_style_bg_color(g_tm_mode_btn[0], m == 0 ? lv_color_hex(0x2BB673) : lv_color_hex(0x2A2A33), 0);
    lv_obj_set_style_bg_color(g_tm_mode_btn[1], m == 1 ? lv_color_hex(0x2BB673) : lv_color_hex(0x2A2A33), 0);
    lv_label_set_text(g_tm_btnC_lbl, m == 0 ? "计次" : "+1:00");
    lv_label_set_text(g_tm_btnA_lbl, "开始");
    lv_obj_set_style_bg_color(lv_obj_get_parent(g_tm_btnA_lbl), lv_color_hex(0x2BB673), 0);
    lv_label_set_text(g_tm_info, m == 1 ? "设定 05:00" : "（计次记录显示在此）");
    tm_apply_visibility();
    tm_refresh();
}
static void tm_btnA_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *btn = lv_obj_get_parent(g_tm_btnA_lbl);
    if (tm_state == TM_RUN) {
        tm_acc_us = tm_current(); tm_state = TM_PAUSE;
        lv_label_set_text(g_tm_btnA_lbl, "继续");
        lv_obj_set_style_bg_color(btn, lv_color_hex(0xE08A2B), 0);   /* 暂停：橙 */
    } else {
        tm_start_us = esp_timer_get_time(); tm_state = TM_RUN;
        lv_label_set_text(g_tm_btnA_lbl, "暂停");
        lv_obj_set_style_bg_color(btn, lv_color_hex(0xE0457B), 0);   /* 运行中：粉 */
    }
    tm_apply_visibility();
}
static void tm_btnB_cb(lv_event_t *e)
{
    (void)e;
    tm_state = TM_STOP;
    tm_acc_us = (tm_mode == 1) ? (int64_t)tm_set_sec * 1000000 : 0;
    tm_lap = 0;
    lv_label_set_text(g_tm_btnA_lbl, "开始");
    lv_obj_set_style_bg_color(lv_obj_get_parent(g_tm_btnA_lbl), lv_color_hex(0x2BB673), 0);
    lv_label_set_text(g_tm_info, tm_mode == 1 ? "设定 05:00" : "");
    tm_apply_visibility();
    tm_refresh();
}
static void tm_btnC_cb(lv_event_t *e)
{
    (void)e;
    if (tm_mode != 0) return;                /* 仅秒表计次；倒计时用设定按钮 */
    if (tm_state != TM_RUN || tm_lap >= 8) return;
    tm_lap++;
    char t[16]; tm_fmt(tm_current(), t);
    const char *old = lv_label_get_text(g_tm_info);
    char nw[160];
    snprintf(nw, sizeof(nw), "%s\n#%d %s", old, tm_lap, t);
    lv_label_set_text(g_tm_info, nw);
    lv_obj_scroll_to_y(g_tm_lap_box, LV_COORD_MAX, LV_ANIM_OFF);   /* 始终显示最新计次 */
}
static void tm_mode_cb(lv_event_t *e)
{
    int m = (int)(intptr_t)lv_event_get_user_data(e);
    tm_set_mode(m);
}
static void ui_timer_update(void)
{
    if (tm_state != TM_RUN) return;
    int64_t cur = tm_current();
    if (tm_mode == 1 && cur <= 0) {
        tm_acc_us = 0; tm_state = TM_STOP;
        lv_label_set_text(g_tm_disp, "时间到！");
        lv_label_set_text(g_tm_btnA_lbl, "开始");
        lv_obj_set_style_bg_color(lv_obj_get_parent(g_tm_btnA_lbl), lv_color_hex(0x2BB673), 0);
        tm_apply_visibility();   /* 重新显示设定按钮 */
        return;
    }
    tm_refresh();
}
static void build_timer_screen(lv_obj_t *parent)
{
    lv_obj_t *cont = lv_obj_create(parent);
    lv_obj_set_size(cont, LCD_W, LCD_H - 66);
    lv_obj_align(cont, LV_ALIGN_TOP_LEFT, 0, 66);
    lv_obj_set_style_bg_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(cont, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(cont, 4, 0);
    lv_obj_set_style_pad_row(cont, 4, 0);
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(cont, LV_SCROLLBAR_MODE_OFF);

    /* 模式切换：两段式分段控件，激活态在 tm_set_mode 里高亮 */
    lv_obj_t *modes = lv_obj_create(cont);
    lv_obj_set_size(modes, LCD_W - 20, 28);
    lv_obj_set_style_bg_opa(modes, LV_OPA_TRANSP, 0); lv_obj_set_style_border_opa(modes, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(modes, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(modes, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(modes, 8, 0);
    lv_obj_clear_flag(modes, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scrollbar_mode(modes, LV_SCROLLBAR_MODE_OFF);
    static const char *mname[2] = { "秒表", "倒计时" };
    for (int i = 0; i < 2; i++) {
        g_tm_mode_btn[i] = lv_button_create(modes);
        lv_obj_set_size(g_tm_mode_btn[i], (LCD_W - 20 - 8) / 2, 30);
        lv_obj_set_style_bg_color(g_tm_mode_btn[i], lv_color_hex(0x2A2A33), 0);
        lv_obj_t *l = lv_label_create(g_tm_mode_btn[i]);
        lv_label_set_text(l, mname[i]);
        lv_obj_set_style_text_font(l, &lv_font_cn_16, 0); lv_obj_center(l);
        lv_obj_add_event_cb(g_tm_mode_btn[i], tm_mode_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }

    /* 大号时间显示，居中 */
    g_tm_disp = lv_label_create(cont);
    lv_obj_set_style_text_font(g_tm_disp, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(g_tm_disp, lv_color_white(), 0);
    lv_obj_set_width(g_tm_disp, LCD_W - 16);
    lv_obj_set_style_text_align(g_tm_disp, LV_TEXT_ALIGN_CENTER, 0);

    /* 倒计时设定按钮行：分/秒各 ±1、±10，可组合出任意 MM:SS；仅倒计时待机时显示 */
    lv_obj_t *set_row = lv_obj_create(cont);
    lv_obj_set_size(set_row, LCD_W - 20, 50);
    lv_obj_set_style_bg_opa(set_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(set_row, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(set_row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(set_row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(set_row, 2, 0);
    lv_obj_set_style_pad_column(set_row, 4, 0);
    lv_obj_set_style_pad_row(set_row, 4, 0);
    lv_obj_set_flex_grow(set_row, 1);
    lv_obj_add_flag(set_row, LV_OBJ_FLAG_HIDDEN);   /* 默认隐藏，由 tm_apply_visibility 控制 */
    lv_obj_clear_flag(set_row, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scrollbar_mode(set_row, LV_SCROLLBAR_MODE_OFF);

    static const struct { const char *t; int d; } steps[8] = {
        { "-10分", -600 }, { "-1分", -60 }, { "+1分", +60 }, { "+10分", +600 },
        { "-10秒", -10  }, { "-1秒", -1  }, { "+1秒", +1  }, { "+10秒", +10  },
    };
    for (int i = 0; i < 8; i++) {
        lv_obj_t *sb = lv_button_create(set_row);
        lv_obj_set_size(sb, (LCD_W - 20 - 2 * 2 - 3 * 4) / 4, 22);
        lv_obj_set_style_bg_color(sb, lv_color_hex(0x2A2A33), 0);
        lv_obj_t *sl = lv_label_create(sb); lv_label_set_text(sl, steps[i].t);
        lv_obj_set_style_text_font(sl, &lv_font_cn_16, 0); lv_obj_center(sl);
        lv_obj_add_event_cb(sb, tm_set_cb, LV_EVENT_CLICKED, (void *)(intptr_t)steps[i].d);
    }
    g_tm_set_row = set_row;

    /* 计次列表：占据中间较大的可滚动区域，按钮固定在最底部，避免滑动时误触。
       向下滑查看较早的计次，计次后自动定位到最新一条。 */
    lv_obj_t *lap_box = lv_obj_create(cont);
    lv_obj_set_size(lap_box, LCD_W - 20, 50);
    lv_obj_set_style_bg_color(lap_box, lv_color_hex(0x16161F), 0);
    lv_obj_set_style_radius(lap_box, 6, 0);
    lv_obj_set_style_border_opa(lap_box, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(lap_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(lap_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(lap_box, 4, 0);
    lv_obj_set_style_pad_row(lap_box, 2, 0);
    lv_obj_set_flex_grow(lap_box, 1);          /* 占据剩余空间，自身固定、不挤压上方控件 */
    lv_obj_set_scroll_dir(lap_box, LV_DIR_VER);   /* 仅竖直滚动，避免横向误触 */
    lv_obj_set_scrollbar_mode(lap_box, LV_SCROLLBAR_MODE_AUTO);

    g_tm_lap_box = lap_box;
    g_tm_info = lv_label_create(lap_box);
    lv_obj_set_style_text_font(g_tm_info, &lv_font_cn_16, 0);
    lv_obj_set_style_text_color(g_tm_info, lv_color_hex(0x9AA0B5), 0);
    lv_obj_set_width(g_tm_info, LCD_W - 28);
    lv_obj_set_style_text_align(g_tm_info, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_pad_left(g_tm_info, 2, 0);

    /* 控制按钮行：固定在最底部 */
    lv_obj_t *row = lv_obj_create(cont);
    lv_obj_set_size(row, LCD_W - 20, 36);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0); lv_obj_set_style_border_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *bA = lv_button_create(row); lv_obj_set_size(bA, (LCD_W - 20 - 16) / 3, 36);
    lv_obj_set_style_bg_color(bA, lv_color_hex(0x2BB673), 0);
    g_tm_btnA_lbl = lv_label_create(bA); lv_label_set_text(g_tm_btnA_lbl, "开始");
    lv_obj_set_style_text_font(g_tm_btnA_lbl, &lv_font_cn_16, 0); lv_obj_center(g_tm_btnA_lbl);
    lv_obj_add_event_cb(bA, tm_btnA_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *bB = lv_button_create(row); lv_obj_set_size(bB, (LCD_W - 20 - 16) / 3, 36);
    lv_obj_t *bB_l = lv_label_create(bB); lv_label_set_text(bB_l, "复位");
    lv_obj_set_style_text_font(bB_l, &lv_font_cn_16, 0); lv_obj_center(bB_l);
    lv_obj_add_event_cb(bB, tm_btnB_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *bC = lv_button_create(row); lv_obj_set_size(bC, (LCD_W - 20 - 16) / 3, 36);
    g_tm_btnC_lbl = lv_label_create(bC); lv_label_set_text(g_tm_btnC_lbl, "计次");
    lv_obj_set_style_text_font(g_tm_btnC_lbl, &lv_font_cn_16, 0); lv_obj_center(g_tm_btnC_lbl);
    lv_obj_add_event_cb(bC, tm_btnC_cb, LV_EVENT_CLICKED, NULL);
    g_tm_lap_btn = bC;

    tm_set_mode(0);
}

/* ---------------- 系统诊断页 ---------------- */

static void build_log_screen(lv_obj_t *parent)
{
    /* 系统诊断页：每行一个 label，颜色既可分组，也可按状态动态变化。
     * 不依赖 LVGL recolor 标记，避免中文/折行时颜色解析混乱。 */
    s_log_font = lv_font_montserrat_14;
    s_log_font.fallback = &lv_font_cn_16;

    static const uint32_t initial_colors[DIAG_LABEL_COUNT] = {
        0x9AA0B5, 0x9AA0B5, 0x5AB0FF, 0xC8CDD8, 0xC8CDD8,
        0xC8CDD8, 0x5AB0FF, 0x5AB0FF, 0xC8CDD8, 0x9AA0B5, 0xC8CDD8,
    };
    static const char *initial_text[DIAG_LABEL_COUNT] = {
        "运行时长 --分--秒   帧率 --",
        "复位原因 --   任务数 --",
        "内存状态",
        "内部RAM 空闲 --KB / 历史最低 --KB",
        "内部RAM 最大空闲块 --KB",
        "PSRAM 空闲 --KB / 最大空闲块 --KB",
        "Flash物理 --MB App --MB 数据 --MB",
        "网络状态",
        "WiFi 状态 --",
        "USB 模式 --",
        "SD卡状态 --",
    };

    for (int i = 0; i < DIAG_LABEL_COUNT; i++) {
        lv_obj_t *lab = lv_label_create(parent);
        lv_obj_set_width(lab, LCD_W - 20);
        lv_obj_align(lab, LV_ALIGN_TOP_LEFT, 10, 68 + i * 15);
        lv_obj_set_style_text_font(lab, &s_log_font, 0);
        lv_obj_set_style_text_color(lab, lv_color_hex(initial_colors[i]), 0);
        lv_obj_set_style_text_align(lab, LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_long_mode(lab, LV_LABEL_LONG_MODE_DOTS);
        lv_label_set_text(lab, initial_text[i]);
        lv_obj_clear_flag(lab, LV_OBJ_FLAG_CLICKABLE);
        g_diag_labels[i] = lab;
    }
    g_log_label = g_diag_labels[0];
}

static const char *diag_reset_reason(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "上电";
    case ESP_RST_EXT:       return "外部引脚";
    case ESP_RST_SW:        return "软件重启";
    case ESP_RST_PANIC:     return "异常崩溃";
    case ESP_RST_INT_WDT:   return "中断看门狗";
    case ESP_RST_TASK_WDT:  return "任务看门狗";
    case ESP_RST_WDT:       return "其他看门狗";
    case ESP_RST_DEEPSLEEP: return "深度睡眠唤醒";
    case ESP_RST_BROWNOUT:  return "欠压";
    case ESP_RST_SDIO:      return "SDIO";
    case ESP_RST_USB:       return "USB";
    case ESP_RST_JTAG:      return "JTAG";
    case ESP_RST_CPU_LOCKUP:return "CPU锁死";
    default:                return "未知";
    }
}

static bool diag_reset_is_abnormal(void)
{
    esp_reset_reason_t r = esp_reset_reason();
    return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT ||
           r == ESP_RST_WDT || r == ESP_RST_BROWNOUT || r == ESP_RST_CPU_LOCKUP;
}

static void ui_log_screen_refresh(void)
{
    if (g_active_app != APP_LOG || !g_log_label) return;
    static uint32_t s_last_ms = 0;
    uint32_t now = lv_tick_get();
    if (now - s_last_ms < 1000) return;
    s_last_ms = now;

    unsigned uptime_s = (unsigned)(now / 1000);
    unsigned int_kb   = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    unsigned int_min  = (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024);
    unsigned int_blk  = (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024);
    unsigned ps_kb    = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    unsigned ps_blk   = (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024);
    unsigned tasks    = (unsigned)uxTaskGetNumberOfTasks();

    /* Flash 信息：物理容量来自 Flash ID，不是写死的 CONFIG；
     * App/数据分区大小来自当前烧录的分区表。 */
    uint32_t flash_bytes = 0;
    if (esp_flash_get_physical_size(NULL, &flash_bytes) != ESP_OK || flash_bytes == 0) {
        flash_bytes = 0;
        esp_flash_get_size(NULL, &flash_bytes);
    }
    const esp_partition_t *app_part = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, "factory");
    const esp_partition_t *data_part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "storage");
    unsigned flash_mb10 = (unsigned)(((uint64_t)flash_bytes * 10 + 524288) / 1048576);
    unsigned app_mb10   = app_part  ? (unsigned)(((uint64_t)app_part->size  * 10 + 524288) / 1048576) : 0;
    unsigned data_mb10  = data_part ? (unsigned)(((uint64_t)data_part->size * 10 + 524288) / 1048576) : 0;

    char wifi_info[64];
    uint32_t wifi_color;
    if (g_wifi_state == WIFI_STA_CONNECTED) {
        snprintf(wifi_info, sizeof(wifi_info), "已连接 %s",
                 g_wifi_ip[0] ? g_wifi_ip : "(无IP)");
        wifi_color = 0x6EE7B7;
    } else if (g_wifi_state == WIFI_STA_CONNECTING) {
        snprintf(wifi_info, sizeof(wifi_info), "连接中 %s", g_wifi_ssid);
        wifi_color = 0xF0A742;
    } else if (g_wifi_state == WIFI_STA_FAILED) {
        snprintf(wifi_info, sizeof(wifi_info), "连接失败 %s", g_wifi_ssid);
        wifi_color = 0xFF6B6B;
    } else {
        snprintf(wifi_info, sizeof(wifi_info), "未连接");
        wifi_color = 0x9AA0B5;
    }

    const char *usb = "未启用";
    bool usb_active = false;
    if (usb_ncm_is_active()) {      usb = "NCM 网络"; usb_active = true; }
    else if (usb_cdc_is_active()) { usb = "CDC 调试"; usb_active = true; }
    else if (usb_msc_is_active()) { usb = "模拟U盘"; usb_active = true; }
    else if (usb_uac_is_active()) { usb = "USB 声卡"; usb_active = true; }

    char sd_info[64];
    uint32_t sd_color;
    if (g_sdcard.mounted) {
        /* 频率按 0.1MHz / 0.1MB/s 显示，避免浮点格式化开销。 */
        unsigned mhz10  = (unsigned)g_sdcard.freq_khz / 100;
        unsigned mbps10 = (unsigned)((uint32_t)g_sdcard.freq_khz * (uint32_t)g_sdcard.width / 800);
        snprintf(sd_info, sizeof(sd_info), "%d线 %u.%uMHz 理论带宽 %u.%uMB/s",
                 g_sdcard.width, mhz10 / 10, mhz10 % 10, mbps10 / 10, mbps10 % 10);
        sd_color = 0x6EE7B7;
    } else {
        snprintf(sd_info, sizeof(sd_info), "未挂载");
        sd_color = 0xF0A742;
    }

    uint32_t reset_color = diag_reset_is_abnormal() ? 0xFF6B6B : 0x9AA0B5;
    uint32_t mem_color = (int_min < 32 || int_blk < 12) ? 0xFF6B6B :
                         (int_min < 64 ? 0xF0A742 : 0x6EE7B7);
    uint32_t ps_color  = (ps_kb < 512 || ps_blk < 256) ? 0xF0A742 : 0x6EE7B7;

    lv_obj_set_style_text_color(g_diag_labels[0], lv_color_hex(0x9AA0B5), 0);
    lv_label_set_text_fmt(g_diag_labels[0], "运行时长 %u分%02u秒   帧率 %u",
                          uptime_s / 60, uptime_s % 60, (unsigned)s_fps_value);

    lv_obj_set_style_text_color(g_diag_labels[1], lv_color_hex(reset_color), 0);
    lv_label_set_text_fmt(g_diag_labels[1], "复位原因 %s   任务数 %u",
                          diag_reset_reason(), tasks);

    lv_obj_set_style_text_color(g_diag_labels[3], lv_color_hex(mem_color), 0);
    lv_label_set_text_fmt(g_diag_labels[3], "内部RAM 空闲%uKB / 历史最低%uKB",
                          int_kb, int_min);

    lv_obj_set_style_text_color(g_diag_labels[4], lv_color_hex(mem_color), 0);
    lv_label_set_text_fmt(g_diag_labels[4], "内部RAM 最大空闲块 %uKB", int_blk);

    lv_obj_set_style_text_color(g_diag_labels[5], lv_color_hex(ps_color), 0);
    lv_label_set_text_fmt(g_diag_labels[5], "PSRAM 空闲%uKB / 最大空闲块%uKB",
                          ps_kb, ps_blk);

    lv_obj_set_style_text_color(g_diag_labels[6], lv_color_hex(0x5AB0FF), 0);
    lv_label_set_text_fmt(g_diag_labels[6], "Flash物理%u.%uMB App%u.%uMB 数据%u.%uMB",
                          flash_mb10 / 10, flash_mb10 % 10,
                          app_mb10 / 10, app_mb10 % 10,
                          data_mb10 / 10, data_mb10 % 10);

    lv_obj_set_style_text_color(g_diag_labels[8], lv_color_hex(wifi_color), 0);
    lv_label_set_text_fmt(g_diag_labels[8], "WiFi 状态 %s", wifi_info);

    lv_obj_set_style_text_color(g_diag_labels[9], lv_color_hex(usb_active ? 0x5AB0FF : 0x9AA0B5), 0);
    lv_label_set_text_fmt(g_diag_labels[9], "USB 模式 %s", usb);

    lv_obj_set_style_text_color(g_diag_labels[10], lv_color_hex(sd_color), 0);
    lv_label_set_text_fmt(g_diag_labels[10], "SD卡状态 %s", sd_info);
}

#if UI_MEM_DEBUG
static const char *app_id_name(int id)
{
    switch (id) {
    case APP_WIFI:     return "WiFi";
    case APP_SETTINGS: return "设置";
    case APP_CLOCK:    return "时钟";
    case APP_MUSIC:    return "音乐";
    case APP_GAME:     return "游戏";
    case APP_WEATHER:  return "天气";
    case APP_NOVEL:    return "小说";
    case APP_PCMON:    return "电脑监控";
    case APP_ALARM:    return "闹钟";
    case APP_BLE:      return "蓝牙";
    case APP_FILES:    return "文件";
    case APP_SYSINFO:  return "系统";
    case APP_TIMER:    return "计时器";
    case APP_AI_CHAT:  return "AI聊天";
    case APP_LOG:      return "系统诊断";
    default:           return "?";
    }
}

static void ui_appmem_poll(void)
{
    if (s_appmem_pending_id < 0) return;
    if (lv_tick_get() < s_appmem_fire_ms) return;   /* 等渲染稳定 */
    int fi = (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    int bi = (int)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    int fp = (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGW("APPMEM", "进入[%s] 增量: INT free%+d (%d->%d) big%+d (%d->%d) | PSRAM free%+d (%d->%d)",
             app_id_name(s_appmem_pending_id),
             fi - s_appmem_p_int, s_appmem_p_int, fi,
             bi - s_appmem_p_big, s_appmem_p_big, bi,
             fp - s_appmem_p_ps,  s_appmem_p_ps,  fp);
    s_appmem_pending_id = -1;
}
#endif /* UI_MEM_DEBUG */

/* 供文件管理器调用：切到音乐屏并播放指定 WAV（延迟到主循环执行） */
void ui_open_music_and_play(const char *path)
{
    if (!path || !path[0]) return;
    snprintf(s_music_pending_path, sizeof(s_music_pending_path), "%s", path);
    s_music_pending = true;
    g_pending_app = APP_MUSIC;
}

/* 延迟跳转：点击 App 时只置位 g_pending_app，真正建屏/加载在这里执行，
 * 不在输入事件回调里重入 lv_timer_handler 同步建大量对象（否则卡死看门狗） */
static void ui_handle_pending_app(void)
{
    if (g_pending_app < 0) return;
    int id = g_pending_app;
    g_pending_app = -1;
#if UI_MEM_DEBUG
    /* 记录进入前快照(上一个 App 的稳定态)，用于算这个 App 的内存增量 */
    s_appmem_p_int = (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_appmem_p_big = (int)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    s_appmem_p_ps  = (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
#endif
    lv_obj_t *scr = NULL;
    switch (id) {
    case APP_WIFI:
        if (!g_wifi_screen) {
            g_wifi_screen = lv_obj_create(NULL);
            build_wifi_screen(g_wifi_screen);
        }
        scr = g_wifi_screen;
        break;
    case APP_SETTINGS:
        if (!g_settings_screen) {
            g_settings_screen = make_app_screen("设置");
            build_settings_screen(g_settings_screen);
        }
        scr = g_settings_screen;
        break;
    case APP_CLOCK:
        if (!g_clock_screen) {
            g_clock_screen = make_app_screen("时钟");
            build_clock_screen(g_clock_screen);
        }
        scr = g_clock_screen;
        break;
    case APP_MUSIC:
        if (!g_music_screen) { g_music_screen = make_app_screen("音乐"); build_music_screen(g_music_screen); }
        scr = g_music_screen;
        if (s_music_pending) {
            s_music_pending = false;
            music_scan();                       /* 重扫，保证列表包含刚点的文件 */
            int idx = -1;
            for (int i = 0; i < g_music_count; i++) {
                if (strcmp(g_music_files[i], s_music_pending_path) == 0) { idx = i; break; }
            }
            if (idx < 0 && g_music_count < MUSIC_MAX_FILES) {
                snprintf(g_music_files[g_music_count], sizeof(g_music_files[0]),
                         "%s", s_music_pending_path);
                idx = g_music_count++;
            }
            if (idx >= 0) music_play(idx);
        }
        break;
    case APP_GAME:
        /* 弹出选择菜单: 2048 / 贪吃蛇 二选一, 不直接切屏 */
        show_game_chooser();
        scr = NULL;
        break;
    case APP_WEATHER:
        if (!g_weather_screen) {
            g_weather_screen = make_app_screen("天气");
            build_weather_screen(g_weather_screen);
        }
        scr = g_weather_screen;
        /* 进入天气屏必定拉一次（force=true），保证看到的是最新数据——
         * 之前用「数据新鲜就不请求」会让界面一直显示上次的缓存，观感像没刷新。
         * 若上一次请求还在进行中，函数内部会跳过，不会重复排队。 */
        ui_weather_refresh_if_needed(true);
        s_wx_need_redraw = true;   /* 进界面强制重绘一次，确保数据/缓存都能渲染出来 */
        break;
    case APP_NOVEL:
        if (!g_novel_screen) {
            g_novel_screen = lv_obj_create(NULL);
            lv_obj_set_style_bg_color(g_novel_screen, lv_color_hex(0x101018), 0);
            lv_obj_set_style_bg_opa(g_novel_screen, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(g_novel_screen, 0, 0);
            lv_obj_set_style_border_opa(g_novel_screen, LV_OPA_TRANSP, 0);
            lv_obj_clear_flag(g_novel_screen, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_scrollbar_mode(g_novel_screen, LV_SCROLLBAR_MODE_OFF);
            build_novel_screen(g_novel_screen);
        }
        scr = g_novel_screen;
        novel_refresh_list();   /* 每次进都重扫 SD 卡小说文件夹 */
        break;
    case APP_PCMON:
        if (!g_pcmon_screen) {
            g_pcmon_screen = make_app_screen("电脑监控");
            build_pcmon_screen(g_pcmon_screen);
        }
        scr = g_pcmon_screen;
        break;
    case APP_ALARM:
        if (!g_alarm_screen) {
            g_alarm_screen = make_app_screen("闹钟");
            build_alarm_screen(g_alarm_screen);
        }
        scr = g_alarm_screen;
        break;
    case APP_BLE:
        if (!g_ble_screen) {
            g_ble_screen = lv_obj_create(NULL);
            build_ble_screen(g_ble_screen);
        }
        scr = g_ble_screen;
        break;
    case APP_FILES:
        if (!g_files_screen) {
            g_files_screen = make_app_screen("文件管理");
            build_file_manager_screen(g_files_screen);
        }
        scr = g_files_screen;
        break;
    case APP_SYSINFO:
        if (!g_sysinfo_screen) {
            g_sysinfo_screen = make_app_screen("系统");
            build_sysinfo_screen(g_sysinfo_screen);
        }
        scr = g_sysinfo_screen;
        break;
    case APP_TIMER:
        if (!g_timer_screen) { g_timer_screen = make_app_screen("计时器"); build_timer_screen(g_timer_screen); }
        scr = g_timer_screen;
        break;
    case APP_AI_CHAT:
        if (!g_ai_screen) {
            g_ai_screen = make_app_screen("AI聊天");
            build_ai_chat_screen(g_ai_screen);
        }
        s_ai_shown_ver = g_ai.version;   /* 进屏时对齐，避免补一屏旧回复 */
        scr = g_ai_screen;
        break;
    case APP_LOG:
        if (!g_log_screen) {
            g_log_screen = make_app_screen("系统诊断");
            build_log_screen(g_log_screen);
        }
        scr = g_log_screen;
        break;
    default:
        break;
    }
    if (scr) {
        if (id == APP_WIFI && g_wifi_on) {
            wifi_scan_trigger();
        }
        if (id == APP_BLE) {
            /* 蓝牙默认关：进蓝牙 App 时才初始化 NimBLE 并扫描 */
            if (!g_ble_on) apply_ble_switch(true);
            else           ble_scan_trigger();
        }
        if (id == APP_FILES) {
            file_mgr_on_open();   /* 请求挂载 SD 卡并列出根目录（真正干活在主循环） */
        }
        ui_open_screen_anim(scr, (app_id_t)id);   /* 带切换动画 */
        /* 只有停留在监控界面时才让 pc_mon 联网拉数据，其余界面一律停止 */
        pc_mon_set_active(scr == g_pcmon_screen);
    }
#if UI_MEM_DEBUG
    /* 进入后延迟 ~800ms(等切换动画/渲染/图片解码稳定)再算这个 App 的占用增量 */
    s_appmem_pending_id = id;
    s_appmem_fire_ms = lv_tick_get() + 800;
#endif
}

/* 触摸红点：按下时显示并跟随手指坐标，松开时隐藏。
 * 只在「按下状态发生变化」时才动 HIDDEN 标志——主循环每圈都执行
 * lv_obj_add_flag/clear_flag 会反复把显示标脏，导致 LVGL 认为需要立刻重绘，
 * lv_timer_handler() 便一直返回 0，主循环空转。 */
static void ui_refresh_touch_dot(void)
{
    static bool s_dot_shown = false;
    if (g_touch_pressed) {
        lv_obj_set_pos(g_red_dot, g_touch_x - 12, g_touch_y - 12);
        if (!s_dot_shown) {
            lv_obj_clear_flag(g_red_dot, LV_OBJ_FLAG_HIDDEN);
            s_dot_shown = true;
        }
    } else {
        if (s_dot_shown) {
            lv_obj_add_flag(g_red_dot, LV_OBJ_FLAG_HIDDEN);
            s_dot_shown = false;
        }
    }
}

/* 有新的扫描结果则刷新网络列表（原地更新固定行池，不新建对象） */
static void ui_refresh_wifi_list(void)
{
    if (!g_ap_updated) return;
    g_ap_updated = false;
    if (g_wifi_on) {
        /* 连接中/已连接时副标题由 wifi_status_update 占用，这里别覆盖 */
        if (g_wifi_state == WIFI_STA_IDLE || g_wifi_state == WIFI_STA_FAILED) {
            lv_label_set_text_fmt(g_subtitle, "找到 %d 个网络", g_ap_count);
        }
        int n = g_ap_count < WIFI_LIST_ROWS ? g_ap_count : WIFI_LIST_ROWS;
        for (int i = 0; i < WIFI_LIST_ROWS; i++) {
            wifi_row_t *r = &g_rows[i];
            if (i < n) {
                const char *s = g_ap_list[i].ssid[0] ? g_ap_list[i].ssid : "<hidden>";
                lv_label_set_text(r->name, s);
                int lvl = g_ap_list[i].rssi >= -50 ? 4
                        : g_ap_list[i].rssi >= -60 ? 3
                        : g_ap_list[i].rssi >= -70 ? 2
                        : g_ap_list[i].rssi >= -80 ? 1 : 0;
                /* 信号单块：按档位调色（强=绿，弱=灰） */
                lv_obj_set_style_bg_color(r->sig,
                    lvl >= 3 ? lv_color_hex(0x35D04A)
                             : lvl == 2 ? lv_color_hex(0xB7C23A)
                             : lv_color_hex(0x55556A), 0);
                if (g_ap_list[i].authmode != WIFI_AUTH_OPEN) {
                    lv_obj_clear_flag(r->lock, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(r->lock, LV_OBJ_FLAG_HIDDEN);
                }
                r->ap_idx = i;
                lv_obj_clear_flag(r->row, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(r->row, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
}

/* 有新的 BLE 扫描结果则刷新设备列表（原地更新固定行池） */
static void ui_refresh_ble_list(void)
{
    if (!g_ble_dev_updated) return;
    g_ble_dev_updated = false;
    if (!g_ble_on) return;

    if (g_ble_state == BLE_STATE_IDLE || g_ble_state == BLE_STATE_FAILED) {
        if (g_ble_subtitle) lv_label_set_text_fmt(g_ble_subtitle, "找到 %d 个设备", g_ble_dev_count);
    }
    int n = g_ble_dev_count < BLE_LIST_ROWS ? g_ble_dev_count : BLE_LIST_ROWS;
    for (int i = 0; i < BLE_LIST_ROWS; i++) {
        ble_row_t *r = &g_ble_rows[i];
        if (i < n) {
            char label[40];
            if (g_ble_dev_list[i].name[0]) {
                lv_label_set_text(r->name, g_ble_dev_list[i].name);
            } else {
                const uint8_t *a = g_ble_dev_list[i].addr;
                snprintf(label, sizeof(label), "%02X:%02X:%02X:%02X:%02X:%02X",
                         a[5], a[4], a[3], a[2], a[1], a[0]);
                lv_label_set_text(r->name, label);
            }
            int lvl = g_ble_dev_list[i].rssi >= -50 ? 4
                    : g_ble_dev_list[i].rssi >= -60 ? 3
                    : g_ble_dev_list[i].rssi >= -70 ? 2
                    : g_ble_dev_list[i].rssi >= -80 ? 1 : 0;
            lv_obj_set_style_bg_color(r->sig,
                lvl >= 3 ? lv_color_hex(0x35D04A)
                         : lvl == 2 ? lv_color_hex(0xB7C23A)
                         : lv_color_hex(0x55556A), 0);
            r->dev_idx = i;
            lv_obj_clear_flag(r->row, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(r->row, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* 刷新 BLE 详情页的状态文字与按钮 */
static void ui_ble_detail_refresh(void)
{
    if (!g_ble_detail || !g_ble_detail_status || !g_ble_detail_btn) return;
    if (lv_obj_has_flag(g_ble_detail, LV_OBJ_FLAG_HIDDEN)) return;
    if (g_ble_detail_idx < 0 || g_ble_detail_idx >= g_ble_dev_count) return;

    ble_device_t *d = &g_ble_dev_list[g_ble_detail_idx];
    bool is_current = (g_ble_conn_name[0] != '\0') &&
                      (d->name[0] && strncmp(g_ble_conn_name, d->name, 31) == 0);

    char status[64];
    const char *btn;

    if (g_ble_state == BLE_STATE_CONNECTED && is_current) {
        snprintf(status, sizeof(status), "已连接");
        btn = "断开";
    } else if (g_ble_state == BLE_STATE_CONNECTING && is_current) {
        snprintf(status, sizeof(status), "正在连接...");
        btn = "取消";
    } else if (g_ble_state == BLE_STATE_FAILED && is_current) {
        snprintf(status, sizeof(status), "连接失败");
        btn = "连接";
    } else if (!d->is_connectable) {
        snprintf(status, sizeof(status), "不可连接（仅广播）");
        btn = "连接";
    } else {
        snprintf(status, sizeof(status), "未连接");
        btn = "连接";
    }

    static char s_last_ble_status[64] = "";
    static char s_last_ble_btn[16] = "";
    if (strcmp(status, s_last_ble_status) != 0) {
        lv_label_set_text(g_ble_detail_status, status);
        strncpy(s_last_ble_status, status, sizeof(s_last_ble_status) - 1);
        s_last_ble_status[sizeof(s_last_ble_status) - 1] = '\0';
    }
    if (strcmp(btn, s_last_ble_btn) != 0) {
        lv_label_set_text(lv_obj_get_child(g_ble_detail_btn, 0), btn);
        strncpy(s_last_ble_btn, btn, sizeof(s_last_ble_btn) - 1);
        s_last_ble_btn[sizeof(s_last_ble_btn) - 1] = '\0';
    }
}

/* ---------------- 诊断用：LVGL 内存与刷新耗时 ----------------
 * 目的：定位 task_wdt 复位。打印 LV_MEM 使用率 / 碎片率 / 最大连续空闲块，
 * 以及单次 lv_timer_handler() 的耗时。确认问题后整段删除即可。
 * ---------------------------------------------------------- */
#if UI_MEM_DEBUG
static void ui_mem_dump(const char *tag)
{
    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    ESP_LOGW("LVMEM", "[%s] total=%u  used=%u%%  frag=%u%%  maxfree=%u",
             tag,
             (unsigned)mon.total_size,
             (unsigned)mon.used_pct,
             (unsigned)mon.frag_pct,
             (unsigned)mon.free_biggest_size);
}

/* 每 5 秒打一次，观察内存占用是否随使用时间持续上涨 */
static void ui_mem_dump_periodic(void)
{
    static uint32_t s_last_ms = 0;
    uint32_t now = lv_tick_get();
    if (s_last_ms && now - s_last_ms < 5000) return;  /* s_last_ms==0 时先打一次开机基线 */
    s_last_ms = now;
    ui_mem_dump("5s");
    /* 系统堆详细诊断：每个区域打 total/free/最大连续块/历史最低，用于判断优化空间。
     * - INT/DMA 其实是同一片内部 DRAM；DMA 的 big 决定能否分到大 DMA 缓冲(SD/WiFi);
     * - PSRAM 决定图片/文件缓冲等大块余量(LVGL 池也主要在这里)。 */
    ESP_LOGW("HEAP", "[5s] INT   total=%u free=%u big=%u min=%u",
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    ESP_LOGW("HEAP", "[5s] DMA   free=%u big=%u min=%u (total同INT)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA));
    ESP_LOGW("HEAP", "[5s] PSRAM total=%u free=%u big=%u min=%u",
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
}
#endif /* UI_MEM_DEBUG */

/* LVGL 主循环放在独立任务里运行，给足栈空间避免栈溢出 */
static void lvgl_task(void *arg)
{
    (void)arg;
    lvgl_ui_bootstrap();

    /* 主循环：LVGL 自带 tick（1ms 由 esp_timer 提供），无需手动计时 */
    while (1) {
        /* 状态栏 / 详情页状态刷新 */
        wifi_status_update();
        update_detail_ui();
        ui_ble_detail_refresh();
#if UI_MEM_DEBUG
        ui_appmem_poll();   /* App 切换后延迟测量内存增量 */
#endif

        /* 各屏数据周期性刷新：天气自动拉取、状态栏时钟 */
        ui_weather_periodic();
        ui_alarm_refresh();           /* 闹钟弹窗可能覆盖任意屏，不按活动屏门控 */
        ui_status_clocks_refresh();   /* 状态栏时钟（恢复） */
        ui_weather_screen_refresh();  /* 内部已按活动屏保护 */
        ui_ai_screen_refresh();       /* 内部已按活动屏保护，version 变化才重绘 */
        ui_voice_refresh();           /* 语音：录完触发 ASR，识别结果填入输入框 */
        ui_pcmon_screen_refresh();    /* 内部已按活动屏保护 */
        file_mgr_periodic();          /* 文件命令队列，可能屏外触发，不门控 */
        usb_msc_periodic();           /* USB 模拟U盘：执行延迟的 start/stop 切换 */
        usb_uac_periodic();           /* USB 声卡：执行延迟的 start/stop 切换 */
        usb_cdc_periodic();           /* USB CDC 调试口：执行延迟的 start/stop 切换 */
        usb_ncm_periodic();           /* USB 网络共享：执行延迟的 start/stop 切换 */

        /* 下面这些刷新只服务于各自专属屏，按当前活动 App 门控，避免每帧空跑 */
        if (g_active_app == APP_CLOCK) ui_clock_refresh();
        if (g_active_app == APP_WIFI)  ui_refresh_wifi_list();
        if (g_active_app == APP_BLE)   ui_refresh_ble_list();
        if (g_active_app == APP_GAME)  snake_update();
        if (g_active_app == APP_TIMER) ui_timer_update();

        /* 延迟任务：密码面板、App 跳转 */
        ui_handle_pending_password();
#if UI_MEM_DEBUG
        int opened_app = g_pending_app;           /* 诊断：本圈是否打开了 App */
#endif
        ui_handle_pending_app();
#if UI_MEM_DEBUG
        if (opened_app >= 0) ui_mem_dump("app");  /* 建屏后立刻打印，看单个 App 吃掉多少 */
#endif
        // ui_refresh_touch_dot();           /* 触摸红点不再使用（INT 中断后无需可视化调试） */
        ui_log_screen_refresh();              /* 系统诊断页：内部按 APP_LOG 门控 */
        screen_sleep_poll();                  /* 30 秒无触摸熄屏，触摸唤醒 */

#if UI_MEM_DEBUG
        /* 诊断：每 5 秒打印一次 LV_MEM 占用 */
        ui_mem_dump_periodic();
#endif

        /* 处理 LVGL 任务，返回建议休眠 ms */
#if UI_MEM_DEBUG
        uint32_t t0 = lv_tick_get();
#endif
        uint32_t t = lv_timer_handler();
#if UI_MEM_DEBUG
        uint32_t dt = lv_tick_get() - t0;
        if (dt > 200) ESP_LOGW("LVMEM", "lv_timer_handler took %u ms", (unsigned)dt);
#endif
        ui_fps_update();                    /* 诊断：帧率显示 */

        /* FREERTOS_HZ=100 时 pdMS_TO_TICKS() 会把 <10ms 的值取整成 0,
         * 而 vTaskDelay(0) 只是 taskYIELD() 并不阻塞，会让主循环全速空转
         * （实测静止时 5000fps，lvgl 任务 100% 占 CPU，空闲任务被饿死）。
         * 这里先把 t 夹到 [1,50]ms，再换算并确保至少阻塞 1 个 tick。
         *
         * 任务通知改造: 用 ulTaskNotifyTake 替代 vTaskDelay。
         * DMA 完成中断会 xTaskNotifyGive 唤醒主循环, 不用傻等 10ms。
         * 静止时没 DMA 完成, 超时(delay_ticks)后自然醒来处理时钟/定时器。 */
        if (t == 0 || t > 50) t = 1;
        TickType_t delay_ticks = pdMS_TO_TICKS(t);
        if (delay_ticks < 1) delay_ticks = 1;
        ulTaskNotifyTake(pdTRUE, delay_ticks);  /* 等 DMA 完成信号或超时 */
    }
}

/* 启动 LVGL 任务：main 任务默认栈太小（LVGL 渲染需要较大栈），另起大栈任务 */
static void lvgl_run(void)
{
    xTaskCreate(lvgl_task, "lvgl", 16384, NULL, 5, &g_lvgl_task);
}

#endif /* USE_LVGL */

/* 统一入口：根据编译开关选择 LVGL UI 或原始帧缓冲测试 */
void ui_app_start(void)
{
#if USE_LVGL
    lvgl_run();
#else
    lcd_test();
#endif
}
