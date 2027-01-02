/* Z6III C2.01 Chinese UI text resolver (Simplified & Traditional) + About + menu2.
 * Zero .data/.bss: all dynamic buffers live in FxZ63FeatureState. */
#include "z63_features.h"
#include "../common/port_cave_pool.h"
#include "fenestra_card_payload.h"
#include "fenestra_startup_ui.h"

#ifndef FX_PORT_VERSION_STR
#define FX_PORT_VERSION_STR "v0.4.0-alpha.3"
#endif
#ifndef FX_PORT_MODEL_LABEL_U16
#define FX_PORT_MODEL_LABEL_U16 u"机型: Z6III C2.01"
#endif
#ifndef FX_PORT_MODEL_DESC_U16
#define FX_PORT_MODEL_DESC_U16 u"当前 Z6III C2.01 Port 版本"
#endif

#ifdef FX_CORE_PORT_DYNAMIC_DRIVE
extern uint32_t fx_core_loader_version(void);
#endif

static uint32_t u16_len(const uint16_t *s) {
    uint32_t n = 0u;
    while (s && s[n]) ++n;
    return n;
}

static uint32_t append_u16(uint16_t *dst, uint32_t cap, uint32_t pos, const uint16_t *src) {
    while (src && *src && pos + 1u < cap) dst[pos++] = *src++;
    dst[pos] = 0u;
    return pos;
}

static uint32_t append_ascii(uint16_t *dst, uint32_t cap, uint32_t pos, const char *src) {
    while (src && *src && pos + 1u < cap) dst[pos++] = (uint16_t)(uint8_t)*src++;
    dst[pos] = 0u;
    return pos;
}

static uint32_t append_u32(uint16_t *dst, uint32_t cap, uint32_t pos, uint32_t val) {
    char d[12];
    uint32_t n = 0u;
    do { d[n++] = (char)('0' + (val % 10u)); val /= 10u; } while (val && n < sizeof(d));
    while (n && pos + 1u < cap) dst[pos++] = (uint16_t)(uint8_t)d[--n];
    dst[pos] = 0u;
    return pos;
}

static uint32_t append_hex32(uint16_t *dst, uint32_t cap, uint32_t pos, uint32_t val) {
    static const char hex[] = "0123456789ABCDEF";
    for (int sh = 28; sh >= 0 && pos + 1u < cap; sh -= 4)
        dst[pos++] = (uint16_t)hex[(val >> sh) & 0xfu];
    dst[pos] = 0u;
    return pos;
}

static uint32_t set_out(const uint16_t *s, const uint16_t **text, uint32_t *bytes) {
    *text = s;
    *bytes = u16_len(s) * 2u;
    return 1u;
}

static void format_loader_ver(uint16_t *buf, uint32_t cap, uint32_t pos) {
#ifdef FX_CORE_PORT_DYNAMIC_DRIVE
    uint32_t lv = fx_core_loader_version();
    if (!lv) { (void)append_u16(buf, cap, pos, u"未知"); return; }
    pos = append_ascii(buf, cap, pos, "v");
    pos = append_u32(buf, cap, pos, FX_LOADER_VERSION_MAJOR(lv));
    pos = append_ascii(buf, cap, pos, ".");
    pos = append_u32(buf, cap, pos, FX_LOADER_VERSION_MINOR(lv));
    pos = append_ascii(buf, cap, pos, ".");
    pos = append_u32(buf, cap, pos, FX_LOADER_VERSION_PATCH(lv));
    uint32_t pre = FX_LOADER_VERSION_PRE(lv);
    if (pre >= 1u && pre <= 63u) {
        pos = append_ascii(buf, cap, pos, "-alpha.");
        (void)append_u32(buf, cap, pos, pre);
    } else if (pre >= 64u && pre <= 127u) {
        pos = append_ascii(buf, cap, pos, "-beta.");
        (void)append_u32(buf, cap, pos, pre - 63u);
    } else if (pre >= 128u && pre <= 191u) {
        pos = append_ascii(buf, cap, pos, "-rc.");
        (void)append_u32(buf, cap, pos, pre - 127u);
    }
#else
    (void)append_u16(buf, cap, pos, u"未知");
#endif
}

static int resolve_base_label(FxPortState *s, uint32_t off, uint32_t li,
                              const uint16_t **text, uint32_t *bytes) {
#ifdef FX_Z502_ENGLISH_FALLBACK
    if (li == 2u) {
        if (off == 10u) return 0; /* fall back to core English enable label */
        static const uint16_t *const en[26] = {
            u"Fenestra", u"Apps", u"Settings", u"Volatile", u"Back", u"No loaded plugins",
            u"Virtual", u"Clear virtual NVM", u"Clearing", u"Cleared", 0, u"Plugins",
            u"Auto-load on boot", u"Normal", u"On", u"Off", u"Reset settings", 0, 0, 0,
            u"USB Debug", u"Previous", u"Next", u"Safe format", u"UI unavailable", u"Retry"
        };
        if (off < 26u && en[off]) return (int)set_out(en[off], text, bytes);
        return 0;
    }
#endif
    if (off == 10u) {
        FxStartupService *startup = fx_port_core_startup(s);
        uint32_t cmd = atomic_load(&startup->command);
        uint32_t act = atomic_load(&s->activation), mphase = atomic_load(&s->phase);
        FxEnableState st = fx_startup_enable_state(
            fx_startup_service_shutting_down(startup), atomic_load(&startup->phase),
            atomic_load(&startup->desired), atomic_load(&startup->abnormal_flag),
            cmd == FX_START_AUTO_ON || cmd == FX_START_AUTO_OFF || cmd == FX_START_RESET,
            atomic_load(&startup->config_error), act && mphase < 2u, act && mphase == 2u, act && mphase >= 3u);
        const uint16_t *p = 0;
        switch (st) {
        case FX_ENABLE_STOPPING:      p = li ? u"正在停止" : u"正在停止"; break;
        case FX_ENABLE_CHECKING_CARD: p = li ? u"準備中"   : u"准备中";   break;
        case FX_ENABLE_CARD_ERROR:    p = li ? u"卡錯誤"   : u"卡错误";   break;
        case FX_ENABLE_SAVING:        p = li ? u"儲存中"   : u"保存中";   break;
        case FX_ENABLE_SAVE_ERROR:    p = li ? u"錯誤"     : u"错误";     break;
        case FX_ENABLE_ERROR:         p = li ? u"錯誤"     : u"错误";     break;
        case FX_ENABLE_LOADING:       p = li ? u"載入中"   : u"加载中";   break;
        case FX_ENABLE_ON:            p = li ? u"執行中"   : u"运行中";   break;
        case FX_ENABLE_NEXT_OFF:      p = li ? u"已關閉"   : u"已关闭";   break;
        case FX_ENABLE_SAFE_MODE:     p = li ? u"安全模式" : u"安全模式"; break;
        case FX_ENABLE_NEXT_ON:       p = li ? u"已開啟"   : u"已开启";   break;
        default:                      p = li ? u"已關閉"   : u"已关闭";   break;
        }
        return (int)set_out(p, text, bytes);
    }
    static const uint16_t *const zh[26] = {
        u"扩展功能", u"扩展应用", u"虚拟设置", u"易失模式", u"返回", u"无已加载的插件",
        u"虚拟模式", u"清除虚拟设置", u"正在清除", u"已清除", 0, u"插件管理",
        u"启动自动加载", u"正常模式", u"开启", u"关闭", u"重置启动配置", 0, 0, 0,
        u"USB 调试", u"上一页", u"下一页", u"安全格式化", u"UI 菜单不可用", u"重试"
    };
    static const uint16_t *const tw[26] = {
        u"擴展功能", u"擴展應用", u"虛擬設定", u"易失模式", u"返回", u"無已載入的插件",
        u"虛擬模式", u"清除虛擬設定", u"正在清除", u"已清除", 0, u"模組管理",
        u"啟動自動載入", u"正常模式", u"開啟", u"關閉", u"重設啟動設定", 0, 0, 0,
        u"USB 偵錯", u"上一頁", u"下一頁", u"安全格式化", u"UI 資源不可用", u"重試"
    };
    const uint16_t *const *tab = li ? tw : zh;
    if (off < 26u && tab[off]) return (int)set_out(tab[off], text, bytes);
    return 0;
}

static void format_status(FxPortState *s, FxZ63FeatureState *fs, uint32_t li) {
    uint16_t *buf = fs->status_buf;
    if (atomic_load_explicit(&fs->gate.save_error, memory_order_acquire)) {
        uint32_t pos = append_u16(buf, 64u, 0u, li ? u"狀態: 儲存失敗 r" : u"状态: 保存失败 r");
        (void)append_hex32(buf, 64u, pos, atomic_load_explicit(&fs->gate.last_save_rc, memory_order_acquire));
        return;
    }
    if (!atomic_load_explicit(&fs->gate.master_on, memory_order_acquire)) {
        uint32_t bad = (uint32_t)fs->gate.failed_rollback_mask;
        if (!bad) { (void)append_u16(buf, 64u, 0u, li ? u"狀態: 已關閉 (預設模式)" : u"状态: 已关闭 (默认模式)"); return; }
        uint32_t pos = append_u16(buf, 64u, 0u, li ? u"狀態: 已關閉 (回滾失敗 0x" : u"状态: 已关闭 (回滚失败 0x");
        pos = append_hex32(buf, 64u, pos, bad);
        (void)append_u16(buf, 64u, pos, u")");
        return;
    }
    uint32_t count = atomic_load_explicit(&s->modules, memory_order_acquire);
    uint32_t ok_n = 0u, flt_n = 0u, first_err = 0u, fault_idx = UINT32_MAX, m2_n = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        FxPlatformOwner *o = s->owners ? s->owners[i] : 0;
        FxPortModuleWorker *w = s->workers ? s->workers[i] : 0;
        uint32_t ph = o ? atomic_load_explicit(&o->phase, memory_order_acquire) : 0u;
        uint32_t wph = w ? fx_port_worker_phase(w) : 0u;
        if (ph == FX_OWNER_FAULT || wph == FX_PORT_WORKER_FAULT) {
            ++flt_n;
            if (!first_err) {
                uint32_t werr = w ? fx_port_worker_error(w) : 0u;
                first_err = werr ? werr : (o ? atomic_load_explicit(&o->first_error, memory_order_acquire) : 0u);
                fault_idx = i;
            }
        } else if (wph == FX_PORT_WORKER_ACTIVE || wph == FX_PORT_WORKER_FINISHED ||
                   (!w && (ph == FX_OWNER_RUNNING || ph == FX_OWNER_FINISHED))) {
            ++ok_n;
        }
    }
    uint32_t pos = append_u16(buf, 64u, 0u, li ? u"狀態: " : u"状态: ");
    if (s->static_gates) {
        pos = append_u32(buf, 64u, pos, ok_n);
        pos = append_ascii(buf, 64u, pos, "/");
        pos = append_u32(buf, 64u, pos, count);
    } else {
        pos = append_u32(buf, 64u, pos, count);
    }
    pos = append_u16(buf, 64u, pos, li ? u" 個插件" : u" 个插件");
    if (!count) {
        int font_on = atomic_load_explicit(&fs->font.font_active, memory_order_acquire) != 0u;
        (void)append_u16(buf, 64u, pos,
                         font_on ? (li ? u" / 自訂字體" : u" / 自定义字体")
                                 : (li ? u" / 預設字體" : u" / 默认字体"));
        return;
    }
    for (uint32_t i = 0u; i < Z63_MENU2_SLOTS; ++i)
        if (fs->menu2.slots[i].in_use) ++m2_n;
    pos = append_ascii(buf, 64u, pos, " (A");
    pos = append_u32(buf, 64u, pos, ok_n);
    if (flt_n) {
        pos = append_ascii(buf, 64u, pos, " F");
        pos = append_u32(buf, 64u, pos, flt_n);
        if (fault_idx != UINT32_MAX) {
            pos = append_ascii(buf, 64u, pos, "-");
            pos = append_u32(buf, 64u, pos, fault_idx);
        }
        pos = append_ascii(buf, 64u, pos, " E");
        pos = append_u32(buf, 64u, pos, first_err);
    }
    pos = append_ascii(buf, 64u, pos, " M");
    pos = append_u32(buf, 64u, pos, m2_n);
#if defined(__aarch64__) && defined(FX_FREESTANDING) && defined(FX_Z502_ENGLISH_FALLBACK)
    FxPortCaveStat cs;
    fx_port_cave_stat(&cs);
    if (cs.ready) {
        pos = append_ascii(buf, 64u, pos, " C");
        pos = append_u32(buf, 64u, pos, cs.free_bytes >> 10);
        pos = append_ascii(buf, 64u, pos, "K");
    }
#endif
    (void)append_ascii(buf, 64u, pos, ")");
}

static void format_about_port(FxPortState *s, FxZ63FeatureState *fs) {
    uint32_t pos = append_ascii(fs->about_port_buf, 64u, 0u, "Port: ");
    pos = append_ascii(fs->about_port_buf, 64u, pos, FX_PORT_VERSION_STR);
#ifdef FX_CARD_PORT_INPUTS
    const FxLoadTiming *lt = fx_port_core_load_timing(s);
    if (lt && lt->cntfrq_hz) {
        uint64_t tot = lt->discover_ticks + lt->preflight_ticks +
                       lt->io_ticks + lt->start_ticks + lt->wait_ticks;
        pos = append_ascii(fs->about_port_buf, 64u, pos, " (");
        pos = append_u32(fs->about_port_buf, 64u, pos, (uint32_t)((tot * 1000u) / lt->cntfrq_hz));
        (void)append_ascii(fs->about_port_buf, 64u, pos,
                           lt->reserved == 2u ? "ms PKG2)" : (lt->reserved ? "ms PKG)" : "ms DIR)"));
    }
#else
    (void)s;
#endif
}

#ifdef Z502_IMENU_KEY_SITE
extern const uint32_t fx_z502_imenu_title;
const uint32_t fx_z502_imenu_title = Z63_TEXT_IMENU_ROW;
#endif

static int resolve_sys_label(FxPortState *s, FxZ63FeatureState *fs, uint32_t off, uint32_t li,
                             const uint16_t **text, uint32_t *bytes) {
    if (off == Z63_TEXT_IMENU_ROW - Z63_TEXT_BASE) return (int)set_out(u"LUT", text, bytes);
    if (off == Z63_TEXT_CATALOG_ENTRY - Z63_TEXT_BASE)
        return (int)set_out(li == 2u ? u"Plugin Switches" : (li ? u"插件開關" : u"插件开关"), text, bytes);
    if (off == Z63_TEXT_SUB_AUTOSTART - Z63_TEXT_BASE) {
        int on = fx_z63_catalog_autostart_on(fs, fs->menu2.sub_cat_idx);
        const uint16_t *p = li == 2u ? (on ? u"Auto-start: On" : u"Auto-start: Off")
                                     : (on ? (li ? u"開機自啟: 開啟" : u"开机自启: 开启")
                                           : (li ? u"開機自啟: 關閉" : u"开机自启: 关闭"));
        return (int)set_out(p, text, bytes);
    }
    if (off == Z63_TEXT_SUB_UNLOAD - Z63_TEXT_BASE) {
        uint32_t ci = fs->menu2.sub_cat_idx;
        uint32_t cnt = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
        uint8_t st = ci < cnt ? atomic_load_explicit(&fs->menu2.cat_state[ci], memory_order_acquire) : Z63_CAT_OFF;
        int live = (st == Z63_CAT_RUNNING || st == Z63_CAT_LOADING);
        const uint16_t *p = li == 2u ? (live ? u"Unload (0 B RAM)" : u"Unloaded (Back)")
                                     : (live ? (li ? u"關閉並釋放記憶體" : u"关闭并释放内存")
                                             : (li ? u"已關閉 (按返回)" : u"已关闭 (按返回)"));
        return (int)set_out(p, text, bytes);
    }
    if (off == Z63_TEXT_SUB_TITLE - Z63_TEXT_BASE) {
        uint32_t ci = fs->menu2.sub_cat_idx;
        uint32_t cnt = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
        if (ci < cnt) {
            uint32_t t_idx = (li == 2u) ? 1u : 0u;
            const uint16_t *t = fs->menu2.slots[ci].title[t_idx][0]
                ? fs->menu2.slots[ci].title[t_idx] : fs->menu2.slots[ci].title[0];
            return (int)set_out(t, text, bytes);
        }
        return (int)set_out(u"", text, bytes);
    }
#ifdef Z502_LUT_PAIR
    if (off == Z63_TEXT_LUT_PAIR - Z63_TEXT_BASE) return (int)set_out(fx_z502_lut_pair_label(), text, bytes);
    if (off == Z63_TEXT_LUT_POWER - Z63_TEXT_BASE) return (int)set_out(fx_z502_power_label(), text, bytes);
#endif
#ifdef FX_Z502_ENGLISH_FALLBACK
    if (off == Z63_TEXT_HOT_RELOAD - Z63_TEXT_BASE) {
        uint32_t h_st = 0u, h_res = 0u, h_up = 0u, h_fl = 0u, h_sk = 0u;
        z502_hot_status(&fs->hot, &h_st, &h_res, &h_up, &h_fl, &h_sk);
        uint16_t *buf = fs->hot_status_buf;
        uint32_t pos = append_u16(buf, 64u, 0u,
            li == 2u ? u"Hot-reload plugins" : (li ? u"熱更新插件" : u"热更新插件"));
        if (h_st != FX_Z502_HOT_IDLE || h_res == FX_Z502_HOT_RES_RUNNING) {
            (void)append_u16(buf, 64u, pos, li == 2u ? u": Working" : (li ? u": 更新中" : u": 更新中"));
        } else if (h_res == FX_Z502_HOT_RES_UPDATED) {
            pos = append_u16(buf, 64u, pos, li == 2u ? u": Updated " : (li ? u": 已更新 " : u": 已更新 "));
            (void)append_u32(buf, 64u, pos, h_up);
        } else if (h_res == FX_Z502_HOT_RES_NO_CHANGE) {
            (void)append_u16(buf, 64u, pos, li == 2u ? u": Unchanged" : (li ? u": 無變化" : u": 无变化"));
        } else if (h_res == FX_Z502_HOT_RES_BUSY_MENU) {
            (void)append_u16(buf, 64u, pos, li == 2u ? u": Exit submenu" : (li ? u": 請退出子選單" : u": 请退出子菜单"));
        } else if (h_res == FX_Z502_HOT_RES_BUSY_STATE) {
            (void)append_u16(buf, 64u, pos, li == 2u ? u": Busy" : (li ? u": 忙碌稍後" : u": 正使用稍后"));
        } else if (h_res == FX_Z502_HOT_RES_NEED_REBOOT) {
            (void)append_u16(buf, 64u, pos, li == 2u ? u": Reboot needed" : (li ? u": 需重啟" : u": 需重启"));
        } else if (h_res == FX_Z502_HOT_RES_FAILED) {
            pos = append_u16(buf, 64u, pos, li == 2u ? u": Failed " : (li ? u": 失敗 " : u": 失败 "));
            (void)append_u32(buf, 64u, pos, h_fl);
        }
        return (int)set_out(buf, text, bytes);
    }
#endif
#ifdef FX_Z502_ENGLISH_FALLBACK
    if (li == 2u) {
        if (off == 0u) {
            int on = atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) != 0u;
            return (int)set_out(on ? u"Master Switch: On" : u"Master Switch: Off", text, bytes);
        }
        if (off == 1u) {
            uint32_t count = atomic_load_explicit(&s->modules, memory_order_acquire);
            uint32_t pos = append_ascii(fs->status_buf, 64u, 0u, "Status: ");
            pos = append_u32(fs->status_buf, 64u, pos, count);
            (void)append_ascii(fs->status_buf, 64u, pos, count == 1u ? " plugin" : " plugins");
            return (int)set_out(fs->status_buf, text, bytes);
        }
        if (off == 10u) {
            int d_on = atomic_load_explicit(&fs->gate.dev_mode, memory_order_acquire) != 0u;
            return (int)set_out(d_on ? u"Developer Mode: On" : u"Developer Mode: Off", text, bytes);
        }
        if (off == 14u) {
            format_about_port(s, fs);
            return (int)set_out(fs->about_port_buf, text, bytes);
        }
        if (off == 18u) {
            uint32_t pos = append_ascii(fs->about_loader_buf, 64u, 0u, "Loader: ");
            format_loader_ver(fs->about_loader_buf, 64u, pos);
            return (int)set_out(fs->about_loader_buf, text, bytes);
        }
        static const uint16_t *const sys_en[31] = {
            0, 0, u"Photo", u"Video", u"Focus & AF", u"System",
            u"Photo", u"Video", u"Focus & AF", u"System", 0, u"Restore defaults",
            u"About Fenestra", u"Version, license and credits",
            0, u"Nikon Z50II C1.03 Port",
            u"Boot: Fenestra 1.0.0", u"Modular camera extension platform",
            0, u"NOR card-boot loader",
            u"Model: Nikon Z50II C1.03", u"For this body and firmware only",
            u"License: PolyForm NC 1.0.0", u"See LICENSE for full text",
            u"Credits: Fenestra contributors", u"Not affiliated with Nikon or RED",
            u"No loaded plugins", u"Previous", u"Next",
            u"Shooting Assist", u"Debug"
        };
        if (off < 31u && sys_en[off]) return (int)set_out(sys_en[off], text, bytes);
        return 0;
    }
#endif
    if (off == 0u) {
        int on = atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) != 0u;
        return (int)set_out(on ? (li ? u"擴展功能 總開關: 開啟" : u"扩展功能 总开关: 开启")
                               : (li ? u"擴展功能 總開關: 關閉" : u"扩展功能 总开关: 关闭"), text, bytes);
    }
    if (off == 1u) { format_status(s, fs, li); return (int)set_out(fs->status_buf, text, bytes); }
    if (off == 10u) {
        int m_on = atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) != 0u;
        int d_on = atomic_load_explicit(&fs->gate.dev_mode, memory_order_acquire) != 0u;
        if (!m_on) return (int)set_out(li ? u"開發者模式: 關閉 (需先開總開關)" : u"开发者模式: 关闭 (需先开总开关)", text, bytes);
        return (int)set_out(d_on ? (li ? u"開發者模式: 開啟" : u"开发者模式: 开启")
                                 : (li ? u"開發者模式: 關閉" : u"开发者模式: 关闭"), text, bytes);
    }
    static const uint16_t *const cat_tw[4] = {
        u"相片功能", u"短片功能", u"對焦與識別", u"系統設定"
    };
    if (li && off >= 2u && off <= 9u)
        return (int)set_out(cat_tw[(off - 2u) & 3u], text, bytes);
    if (li && off == 29u) return (int)set_out(u"拍攝輔助", text, bytes);
    if (li && off == 30u) return (int)set_out(u"偵錯功能", text, bytes);
    static const uint16_t *const sys_zh[31] = {
        0, 0, u"照片功能", u"视频功能", u"对焦与识别", u"系统设置",
        u"照片功能", u"视频功能", u"对焦与识别", u"系统设置", 0, u"恢复默认设置",
        u"关于 Fenestra", u"查看版本、许可证和版权说明",
        0, FX_PORT_MODEL_DESC_U16,
        u"Boot版本号: Fenestra 1.0.0", u"相机扩展平台，非内置功能",
        0, u"NOR 启动引导器版本",
        FX_PORT_MODEL_LABEL_U16, u"只适用于这个机型和固件版本",
        u"许可证: PolyForm NC 1.0.0", u"全文在项目的 LICENSE 文件",
        u"版权: Fenestra contributors", u"与 Nikon、RED 无关，未获其认可",
        u"无已加载的插件", u"上一页", u"下一页",
        u"拍摄辅助", u"调试功能"
    };
    if (off == 14u) {
        format_about_port(s, fs);
        return (int)set_out(fs->about_port_buf, text, bytes);
    }
    if (off == 18u) {
        uint32_t pos = append_u16(fs->about_loader_buf, 64u, 0u, u"Loader版本号: ");
        format_loader_ver(fs->about_loader_buf, 64u, pos);
        return (int)set_out(fs->about_loader_buf, text, bytes);
    }
    if (off < 31u && sys_zh[off]) return (int)set_out(sys_zh[off], text, bytes);
    return 0;
}

static const uint16_t *cat_state_label(uint8_t st, uint32_t li) {
    if (li == 2u) {
        if (st == Z63_CAT_LOADING) return u"Loading...";
        if (st == Z63_CAT_RUNNING) return u"Loaded";
        if (st == Z63_CAT_STOPPING) return u"Stopping...";
        if (st == Z63_CAT_FAILED) return u"Load failed";
        return u"Off";
    }
    if (st == Z63_CAT_LOADING) return li ? u"載入中..." : u"加载中...";
    if (st == Z63_CAT_RUNNING) return li ? u"已載入" : u"已加载";
    if (st == Z63_CAT_STOPPING) return u"停止中...";
    if (st == Z63_CAT_FAILED) return li ? u"載入失敗" : u"加载失败";
    return li ? u"關閉" : u"关闭";
}

static const uint16_t *cat_switch_label(const FxZ63FeatureState *fs, uint32_t idx, uint32_t sub,
                                        uint8_t cst, uint32_t li) {
    if (sub != 2u || cst != Z63_CAT_RUNNING) return cat_state_label(cst, li);
    int auto_on = fx_z63_catalog_autostart_on(fs, idx);
    if (li == 2u) return auto_on ? u"Auto" : u"Once";
    return auto_on ? (li ? u"自啟" : u"自启")
                   : (li ? u"僅本次" : u"本次");
}

static const uint16_t *toggle_state_label(uint32_t on, uint32_t li) {
    if (li == 2u) return on ? u"On" : u"Off";
    return on ? (li ? u"開啟" : u"开启") : (li ? u"關閉" : u"关闭");
}

static int resolve_m2_label(FxZ63FeatureState *fs, uint32_t off, uint32_t li,
                            const uint16_t **text, uint32_t *bytes) {
    uint32_t idx = (off - 64u) / Z63_TEXT_M2_STRIDE;
    uint32_t sub = (off - 64u) % Z63_TEXT_M2_STRIDE;
    if (idx >= Z63_MENU2_SLOTS) return 0;
    idx = fx_z63_menu2_resolve_idx(fs, idx);
    uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    FxZ63Menu2Slot *sl = &fs->menu2.slots[idx];
    if (!sl->in_use)
        return (int)set_out((sub == 0u) ? toggle_state_label(0u, li) : u" ", text, bytes);
    /* title[0]/help[0] hold Chinese (zh); title[1]/help[1] hold English (en).
     * li: 0 = Simplified Chinese, 1 = Traditional Chinese, 2 = English fallback. */
    uint32_t t_idx = (li == 2u) ? 1u : 0u;
    if (idx < cat_n && (sub == 0u || sub == 2u)) {
        uint8_t cst = atomic_load_explicit(&fs->menu2.cat_state[idx], memory_order_acquire);
        if (sub == 0u && cst == Z63_CAT_RUNNING) {
            uint32_t li_slot = fx_z63_catalog_live_slot(fs, idx);
            if (li_slot < Z63_MENU2_SLOTS) {
                FxZ63Menu2Slot *lsl = &fs->menu2.slots[li_slot];
                const uint16_t *lt = lsl->title[t_idx][0] ? lsl->title[t_idx] : lsl->title[0];
                uint32_t pos = append_u16(sl->text_buf, 64u, 0u, lt);
                if (lsl->control == FX_Z63_MENU2_CONTROL_TOGGLE) {
                    pos = append_u16(sl->text_buf, 64u, pos, u": ");
                    (void)append_u16(sl->text_buf, 64u, pos, toggle_state_label(lsl->value, li));
                } else if (lsl->option_count > 0u && lsl->value < lsl->option_count) {
                    pos = append_u16(sl->text_buf, 64u, pos, u": ");
                    (void)append_u16(sl->text_buf, 64u, pos, lsl->options[lsl->value]);
                }
                return (int)set_out(sl->text_buf, text, bytes);
            }
        }
        const uint16_t *t = sl->title[t_idx][0] ? sl->title[t_idx] : sl->title[0];
        uint32_t pos = append_u16(sl->text_buf, 64u, 0u, t);
        pos = append_u16(sl->text_buf, 64u, pos, u": ");
        (void)append_u16(sl->text_buf, 64u, pos, cat_switch_label(fs, idx, sub, cst, li));
        return (int)set_out(sl->text_buf, text, bytes);
    }
    if (sub == 0u) {
        const uint16_t *t = sl->title[t_idx][0] ? sl->title[t_idx] : sl->title[0];
        uint32_t pos = append_u16(sl->text_buf, 64u, 0u, t);
        if (sl->control == FX_Z63_MENU2_CONTROL_TOGGLE) {
            pos = append_u16(sl->text_buf, 64u, pos, u": ");
            (void)append_u16(sl->text_buf, 64u, pos, toggle_state_label(sl->value, li));
        } else if ((sl->control == FX_Z63_MENU2_CONTROL_CHOICE ||
                    sl->control == FX_Z63_MENU2_CONTROL_STATUS ||
                    sl->control == FX_Z63_MENU2_CONTROL_SUBPAGE ||
                    sl->control == FX_Z63_MENU2_CONTROL_LIST) &&
                   sl->option_count > 0u && sl->value < sl->option_count) {
            pos = append_u16(sl->text_buf, 64u, pos, u": ");
            (void)append_u16(sl->text_buf, 64u, pos, sl->options[sl->value]);
        }
        return (int)set_out(sl->text_buf, text, bytes);
    }
    if (sub == 1u) return (int)set_out(sl->help[t_idx][0] ? sl->help[t_idx] : sl->help[0], text, bytes);
    if (sub >= 2u && sub < 6u) return (int)set_out(sl->options[sub - 2u], text, bytes);
    return (int)set_out(u"", text, bytes);
}

int fx_z63_lookup_text_lang(FxPortState *s, int32_t language, int32_t id,
                            const uint16_t **text, uint32_t *bytes) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 0;
#ifdef FX_Z502_ENGLISH_FALLBACK
    int font_on = atomic_load_explicit(&fs->font.font_active, memory_order_acquire) != 0u;
    uint32_t li = (language == 9) ? 1u : ((language == 8 || font_on) ? 0u : 2u);
#else
    uint32_t li = (language == 9) ? 1u : 0u;
#endif
    if (id >= (int32_t)FX_PORT_TEXT_BASE && id < (int32_t)(FX_PORT_TEXT_BASE + 26u))
        return resolve_base_label(s, (uint32_t)id - FX_PORT_TEXT_BASE, li, text, bytes);
    if (id < (int32_t)Z63_TEXT_BASE || id >= (int32_t)(Z63_TEXT_BASE + Z63_FEATURE_TEXT_SLOTS))
        return 0;
    uint32_t off = (uint32_t)id - Z63_TEXT_BASE;
    if (off < 64u) return resolve_sys_label(s, fs, off, li, text, bytes);
    if (off < 448u) return resolve_m2_label(fs, off, li, text, bytes);
    uint32_t item = off - 448u;
    uint32_t sidx = fs->menu2.list_slot_idx;
    if (sidx < Z63_MENU2_SLOTS) {
        FxZ63Menu2Slot *sl = &fs->menu2.slots[sidx];
        uint32_t in_use = sl->in_use;
        atomic_thread_fence(memory_order_acquire);
        uint32_t total = sl->list_total;
        uint16_t (*labels)[FX_Z63_MENU2_LIST_LABEL_UTF16] = sl->list_labels;
        if (in_use && labels && item < total)
            return (int)set_out(labels[item], text, bytes);
        if (!in_use && s->static_gates && item == 0u)
            return (int)set_out(li == 2u ? u"* Off (0 B RAM, Back)"
                                         : (li ? u"* 已關閉 (已釋放記憶體)" : u"* 已关闭 (已释放内存)"),
                                text, bytes);
    }
    return (int)set_out(u"", text, bytes);
}
